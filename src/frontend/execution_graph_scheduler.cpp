#include "frontend/execution_graph_scheduler.hpp"

#include "common/joined.hpp"
#include "frontend/archetype_reachability.hpp"
#include "frontend/delivery_cycles.hpp"
#include "frontend/native_result_ordering.hpp"
#include "frontend/tree_walks.hpp"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <format>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace cactus {

namespace {

bool declaration_precedes(const HandlerNode& left, const HandlerNode& right) {
    const auto& lhs = left.declaration_order;
    const auto& rhs = right.declaration_order;
    if (lhs.module_index != rhs.module_index) {
        return lhs.module_index < rhs.module_index;
    }
    if (lhs.declaration_index != rhs.declaration_index) {
        return lhs.declaration_index < rhs.declaration_index;
    }
    if (lhs.handler_index != rhs.handler_index) {
        return lhs.handler_index < rhs.handler_index;
    }
    return left.identity.canonical_id() < right.identity.canonical_id();
}

// For each module, every module it imports directly or transitively.
std::unordered_map<std::string, std::unordered_set<std::string>> import_closure(const std::vector<ModuleImport>& imports) {
    std::unordered_map<std::string, std::vector<std::string>> direct;
    for (const auto& entry : imports) {
        direct[entry.module].push_back(entry.imported);
    }
    std::unordered_map<std::string, std::unordered_set<std::string>> closure;
    for (const auto& [module, unused] : direct) {
        auto& reached = closure[module];
        std::vector<std::string> pending{module};
        while (!pending.empty()) {
            const auto current = pending.back();
            pending.pop_back();
            const auto found = direct.find(current);
            if (found == direct.end()) {
                continue;
            }
            for (const auto& imported : found->second) {
                if (reached.insert(imported).second) {
                    pending.push_back(imported);
                }
            }
        }
    }
    return closure;
}

// The fields of `trait` that `producer` makes and `consumer` observes, if any.
bool observes_projected(const HandlerNode& producer, const HandlerNode& consumer, const SymbolId& trait) {
    return producer.contract.projects.contains(trait) && consumer.contract.observes_membership(trait);
}

std::optional<FieldAccess> produced_overlap(const HandlerNode& producer,
                                            const HandlerNode& consumer,
                                            const SymbolId& trait) {
    const bool projected = producer.contract.projects.contains(trait);
    if (consumer.contract.reads.contains(trait)) {
        const FieldAccess& produced = projected ? all_fields() : field_access(producer.contract.write_fields, trait);
        if (auto overlap = overlapping_fields(produced, field_access(consumer.contract.read_fields, trait))) {
            return overlap;
        }
    }
    if (observes_projected(producer, consumer, trait)) {
        return all_fields();
    }
    return std::nullopt;
}

// The fields one handler's output of `trait` and the other's use of it conflict on, ignoring co-projections.
std::optional<FieldAccess> observed_overlap(const HandlerNode& producer,
                                            const HandlerNode& consumer,
                                            const SymbolId& trait) {
    auto overlap = produced_overlap(producer, consumer, trait);
    if (!overlap.has_value() || overlap->all) {
        return overlap;
    }
    std::erase_if(overlap->fields, [&](const std::string& field) {
        return writes_commute(write_kind(producer.contract, trait, field), write_kind(consumer.contract, trait, field));
    });
    if (!overlap->fields.empty()) {
        return overlap;
    }
    // Commuting writes don't order a membership observer: its rows still depend on the projection.
    return observes_projected(producer, consumer, trait) ? std::optional<FieldAccess>(all_fields()) : std::nullopt;
}

bool same_named_recipient(const InferredHandlerCommand& left, const InferredHandlerCommand& right) {
    if (left.entities.empty() || right.entities.empty()) {
        return false;
    }
    const auto& recipient = left.entities.front();
    const auto same       = [&](const EntityTarget& entity) { return entity == recipient; };
    return recipient.kind == EntityTargetKind::Named && recipient.symbol.has_value() &&
           std::ranges::all_of(left.entities, same) && std::ranges::all_of(right.entities, same);
}

// The cascade of a `destroy` and the cycle check of an attachment follow parent links.
bool reads_links(const ParentLinks& links, const InferredHandlerCommand& command) {
    return command.kind == HandlerCommandKind::Destroy ||
           (command.kind == HandlerCommandKind::Add && command.target == links.trait);
}

bool changes_link(const ParentLinks& links, const InferredHandlerCommand& command) {
    if (command.kind == HandlerCommandKind::Spawn) {
        return links.attaches(command);
    }
    return (command.kind == HandlerCommandKind::Add || command.kind == HandlerCommandKind::Remove) &&
           command.target == links.trait;
}

bool links_conflict(const ParentLinks& links, const InferredHandlerCommand& left, const InferredHandlerCommand& right) {
    const auto either = [&](HandlerCommandKind kind) { return left.kind == kind || right.kind == kind; };
    const bool meet   = (reads_links(links, left) && changes_link(links, right)) ||
                        (reads_links(links, right) && changes_link(links, left));
    if (!meet) {
        return false;
    }
    if (!either(HandlerCommandKind::Destroy)) {
        // No other handler can name a new entity, so no cycle check reaches it.
        return !either(HandlerCommandKind::Spawn);
    }
    return !same_named_recipient(left, right);
}

bool own_commands_conflict(const InferredHandlerCommand& left, const InferredHandlerCommand& right, bool disjoint) {
    if (left.kind == HandlerCommandKind::Destroy || right.kind == HandlerCommandKind::Destroy ||
        left.kind == HandlerCommandKind::Spawn || right.kind == HandlerCommandKind::Spawn || !left.target.has_value() ||
        left.target != right.target || (disjoint && own_row_command(left) && own_row_command(right))) {
        return false;
    }
    if (left.kind == HandlerCommandKind::Remove || right.kind == HandlerCommandKind::Remove) {
        return left.kind != right.kind;
    }
    if (left.kind != right.kind) {
        return true;
    }
    return overlapping_fields(left.patched.value_or(all_fields()), right.patched.value_or(all_fields())).has_value();
}

// Only such handlers can lose a conflict to disjoint domains.
bool touches_own_row(const HandlerContract& contract) {
    return !contract.own_row_traits.empty() || std::ranges::any_of(contract.commands, own_row_command);
}

// The entities one target class can be: those with every required and no excluded trait.
struct TraitDomain {
    const HandlerContract* handler = nullptr;
    std::span<const SymbolId> required;
    std::span<const SymbolId> excluded;
};

TraitDomain row_domain(const HandlerContract& contract) {
    return {.handler = &contract, .required = contract.selection, .excluded = contract.exclusion};
}

// A projection by either handler can move an entity past an exclusion between their runs.
bool excludes_for_both_runs(const TraitDomain& domain, const TraitDomain& other, const SymbolId& trait) {
    return std::ranges::contains(domain.excluded, trait) && !domain.handler->projects.contains(trait) &&
           !other.handler->projects.contains(trait);
}

// One domain requires a trait the other excludes, or another variant of one state.
bool domains_exclude(const TraitDomain& left, const TraitDomain& right) {
    const auto excludes = [](const TraitDomain& required, const TraitDomain& excluding) {
        return std::ranges::any_of(required.required, [&](const SymbolId& trait) {
            const auto state = state_of_variant_trait(trait);
            return excludes_for_both_runs(excluding, required, trait) ||
                   (state.has_value() && std::ranges::contains(excluding.excluded, state_slot_trait(*state)));
        });
    };
    const auto other_variant = std::ranges::any_of(left.required, [&](const SymbolId& trait) {
        return std::ranges::any_of(right.required,
                                   [&](const SymbolId& other) { return other != trait && same_state(trait, other); });
    });
    return excludes(left, right) || excludes(right, left) || other_variant;
}

bool matches_both(const ReachableTraitSet& set, const TraitDomain& left, const TraitDomain& right) {
    const auto matches = [&](const TraitDomain& domain, const TraitDomain& other) {
        return set.may_match(domain.required, {}) && std::ranges::none_of(set.traits, [&](const SymbolId& trait) {
                   return excludes_for_both_runs(domain, other, trait);
               });
    };
    return matches(left, right) && matches(right, left);
}

// Some reachable entity can match the domain, so its rule can run.
bool live_domain(const ReachabilityFacts& facts, const HandlerContract& domain) {
    return std::ranges::any_of(facts.trait_sets, [&](const ReachableTraitSet& set) {
        return set.may_match(domain.selection, domain.exclusion);
    });
}

// Every entity `inner` matches, `outer` matches too.
bool nested_domains(const TraitDomain& outer, const TraitDomain& inner) {
    const auto within = [](std::span<const SymbolId> part, std::span<const SymbolId> whole) {
        return std::ranges::all_of(part, [&](const SymbolId& trait) { return std::ranges::contains(whole, trait); });
    };
    return within(outer.required, inner.required) && within(outer.excluded, inner.excluded);
}

// Whether one entity can be in both domains. Without facts more modules follow, and the final link decides.
bool domains_meet(const ReachabilityFacts* facts, const TraitDomain& left, const TraitDomain& right) {
    if (domains_exclude(left, right)) {
        return false;
    }
    if (nested_domains(left, right) || nested_domains(right, left)) {
        return true;
    }
    return facts != nullptr &&
           (!facts->derived || std::ranges::any_of(facts->trait_sets, [&](const ReachableTraitSet& set) {
               return matches_both(set, left, right);
           }));
}

bool unary_pair(const HandlerContract& left, const HandlerContract& right) {
    return left.domain_kind == HandlerDomainKind::Unary && right.domain_kind == HandlerDomainKind::Unary;
}

// No entity can match both handlers' domains; `where:` is not consulted. `live`: both
// domains match some reachable entity, since a rule that never runs proves nothing.
bool domains_disjoint(const ReachabilityFacts* facts,
                      const HandlerContract& left,
                      const HandlerContract& right,
                      bool live) {
    if (!unary_pair(left, right) || domains_meet(facts, row_domain(left), row_domain(right))) {
        return false;
    }
    return facts == nullptr || live || domains_exclude(row_domain(left), row_domain(right));
}

// The domain a projection target ranges over; nullopt when it may be any entity.
std::optional<TraitDomain> target_domain(const HandlerContract& contract, const EntityTarget& target) {
    if (target.kind == EntityTargetKind::Self) {
        return row_domain(contract);
    }
    if (target.kind != EntityTargetKind::PairBinding || target.binding_index >= contract.pair_bindings.size()) {
        return std::nullopt;
    }
    const auto& binding = contract.pair_bindings[target.binding_index];
    return TraitDomain{.handler = &contract, .required = binding.required_traits, .excluded = binding.excluded_traits};
}

// A pair of projection targets that one entity can be; a side with no domain may be any entity.
struct MeetingTargets {
    std::optional<TraitDomain> left;
    std::optional<TraitDomain> right;
};

const std::vector<EntityTarget>& projection_targets(const HandlerContract& contract, const SymbolId& trait) {
    static const std::vector<EntityTarget> kAnyEntity{EntityTarget{}};
    const auto found = std::ranges::find(contract.projections, trait, &InferredProjection::trait);
    return found == contract.projections.end() ? kAnyEntity : found->entities;
}

std::vector<MeetingTargets> meeting_targets(const ReachabilityFacts* facts,
                                            const HandlerContract& left,
                                            const HandlerContract& right,
                                            const SymbolId& trait) {
    std::vector<MeetingTargets> meeting;
    for (const auto& first : projection_targets(left, trait)) {
        for (const auto& second : projection_targets(right, trait)) {
            if (first.kind == EntityTargetKind::Named && second.kind == EntityTargetKind::Named && first != second) {
                continue;
            }
            const MeetingTargets targets{.left = target_domain(left, first), .right = target_domain(right, second)};
            if (!targets.left.has_value() || !targets.right.has_value() ||
                domains_meet(facts, *targets.left, *targets.right)) {
                meeting.push_back(targets);
            }
        }
    }
    return meeting;
}

// The fields both handlers project to an entity they may share.
std::optional<FieldAccess> co_projected_overlap(const ReachabilityFacts* facts,
                                                const HandlerNode& left,
                                                const HandlerNode& right,
                                                const SymbolId& trait) {
    if (!left.contract.projects.contains(trait) || !right.contract.projects.contains(trait)) {
        return std::nullopt;
    }
    auto shared = overlapping_fields(left.contract.projected_fields(trait), right.contract.projected_fields(trait));
    return shared.has_value() && !meeting_targets(facts, left.contract, right.contract, trait).empty() ? shared
                                                                                                       : std::nullopt;
}

std::optional<FieldAccess> conflicting_overlap(const ReachabilityFacts* facts,
                                               const HandlerNode& producer,
                                               const HandlerNode& consumer,
                                               const SymbolId& trait) {
    auto overlap = observed_overlap(producer, consumer, trait);
    if (const auto shared = co_projected_overlap(facts, producer, consumer, trait)) {
        overlap = overlap.value_or(FieldAccess{});
        merge_field_access(*overlap, *shared);
    }
    return overlap;
}

bool writes_any(const ReachabilityFacts* facts,
                const HandlerNode& producer,
                const HandlerNode& consumer,
                const std::unordered_set<SymbolId>& produced) {
    return std::ranges::any_of(produced, [&](const SymbolId& trait) {
        return conflicting_overlap(facts, producer, consumer, trait).has_value();
    });
}

// The sets of the linked program and what its commands check.
struct CommitContext {
    const CommitChecks* checks;
    const ReachabilityFacts* facts;
};

// A command with the handler that issues it, which decides what its target can be.
struct IssuedCommand {
    const HandlerContract* handler;
    const InferredHandlerCommand* command;
};

// The end trait an `add` of rows by `row` checks and `other` can give. An end that carries the trait
// at the start of a commit keeps it, unless some handler of the program can take it away.
std::optional<SymbolId> given_end(const CommitChecks& checks,
                                  const InferredHandlerCommand& row,
                                  const InferredHandlerCommand& other) {
    const auto adds = [](const InferredHandlerCommand& command) {
        return command.kind == HandlerCommandKind::Add && command.target.has_value();
    };
    const auto ends = adds(row) && adds(other) ? checks.row_ends.find(*row.target) : checks.row_ends.end();
    if (ends == checks.row_ends.end()) {
        return std::nullopt;
    }
    const auto contested = [&](const SymbolId& trait, bool sure) {
        return *other.target == trait && (!sure || checks.lost_ends.contains(trait));
    };
    if (contested(ends->second.from, row.sure_ends.from)) {
        return ends->second.from;
    }
    return contested(ends->second.to, row.sure_ends.to) ? std::optional(ends->second.to) : std::nullopt;
}

// Whether a `destroy` can delete an entity that carries `container`, itself or below its target.
bool destroy_reaches(const CommitContext& context, const IssuedCommand& destroy, const SymbolId& container) {
    if (context.facts == nullptr || !context.facts->derived) {
        return true;
    }
    const auto carried = [&](const std::vector<ReachableTraitSet>& sets) {
        return std::ranges::any_of(sets, [&](const ReachableTraitSet& set) { return set.may_carry(container); });
    };
    const auto& links = context.checks->links;
    if (links.has_value() && std::ranges::any_of(context.facts->trait_sets, [&](const ReachableTraitSet& set) {
            return set.may_carry(container) && set.may_carry(links->trait);
        })) {
        return true;
    }
    const auto target_carries = [&](const EntityTarget& target) {
        if (target.symbol.has_value()) {
            return std::ranges::any_of(context.facts->origins, [&](const OriginReachability& origin) {
                return origin.node.archetype == *target.symbol && carried(origin.trait_sets);
            });
        }
        const auto domain = target_domain(*destroy.handler, target);
        if (!domain.has_value()) {
            return carried(context.facts->trait_sets);
        }
        return std::ranges::any_of(context.facts->trait_sets, [&](const ReachableTraitSet& set) {
            return set.may_carry(container) && set.may_match(domain->required, domain->excluded);
        });
    };
    const auto& targets = destroy.command->entities;
    return targets.empty() ? carried(context.facts->trait_sets) : std::ranges::any_of(targets, target_carries);
}

// The container trait that the range check of `ranged` reads and `other` can take away.
std::optional<SymbolId> lost_container(const CommitContext& context,
                                       const IssuedCommand& ranged,
                                       const IssuedCommand& other) {
    for (const auto& container : context.checks->containers_of(*ranged.command)) {
        const bool lost = other.command->kind == HandlerCommandKind::Destroy
                              ? destroy_reaches(context, other, container)
                              : command_takes(*other.command, container);
        if (lost) {
            return container;
        }
    }
    return std::nullopt;
}

// The trait or relation two commands do not commute on. The checks of a command lie outside its handler's
// own selection, so disjoint domains separate only the commands' own targets.
std::optional<SymbolId> contested_trait(const CommitContext& context,
                                        const IssuedCommand& left,
                                        const IssuedCommand& right,
                                        bool disjoint) {
    const auto& first  = *left.command;
    const auto& second = *right.command;
    const auto& checks = *context.checks;
    if (checks.links.has_value() && links_conflict(*checks.links, first, second)) {
        return checks.links->trait;
    }
    const bool adds_rows = first.kind == HandlerCommandKind::Add && second.kind == HandlerCommandKind::Add &&
                           first.target.has_value() && first.target->kind == SymbolKind::Relation;
    if ((adds_rows && first.target == second.target) || own_commands_conflict(first, second, disjoint)) {
        return first.target;
    }
    if (auto end = given_end(checks, first, second)) {
        return end;
    }
    if (auto end = given_end(checks, second, first)) {
        return end;
    }
    if (auto container = lost_container(context, left, right)) {
        return container;
    }
    return lost_container(context, right, left);
}

std::vector<std::string> command_conflicts(const CommitContext& context,
                                           const HandlerContract& left,
                                           const HandlerContract& right,
                                           bool disjoint) {
    std::vector<std::string> conflicts;
    const auto left_commands  = context.checks->issued(left);
    const auto right_commands = context.checks->issued(right);
    for (const auto* first : left_commands) {
        for (const auto* second : right_commands) {
            const auto contested = contested_trait(context,
                                                   IssuedCommand{.handler = &left, .command = first},
                                                   IssuedCommand{.handler = &right, .command = second},
                                                   disjoint);
            if (!contested.has_value()) {
                continue;
            }
            const auto named = [&](const InferredHandlerCommand& command) {
                const auto kind = std::string(handler_command_kind_name(command.kind));
                return command.target.has_value() && command.kind != HandlerCommandKind::Spawn &&
                               *command.target != *contested
                           ? kind + " " + make_canonical_id(*command.target)
                           : kind;
            };
            auto text = "commands " + make_canonical_id(*contested) + ": " + named(*first) + " / " + named(*second);
            if (!std::ranges::contains(conflicts, text)) {
                conflicts.push_back(std::move(text));
            }
        }
    }
    return conflicts;
}

// The single traits each handler can give to an entity, by `add` or by a
// spawned template tree.
using SingleGives = std::vector<std::vector<SymbolId>>;

// The single traits one native function call can give; every one when the function is not known.
std::vector<SymbolId> native_single_gives(const SymbolId& function, const SingleTraitFacts& singles) {
    const auto* creation = native_creation(make_canonical_id(function));
    return creation != nullptr && creation->pub_templates ? singles.pub_template_traits : singles.traits;
}

SingleGives single_gives_by_handler(const std::vector<HandlerNode>& handlers,
                                    const TemplateTraitLookup& templates,
                                    const SingleTraitFacts& singles) {
    SingleGives gives(handlers.size());
    if (singles.traits.empty()) {
        return gives;
    }
    for (std::size_t index = 0; index < handlers.size(); ++index) {
        auto& given    = gives[index];
        const auto add = [&](const SymbolId& trait) {
            if (std::ranges::contains(singles.traits, trait) && !std::ranges::contains(given, trait)) {
                given.push_back(trait);
            }
        };
        const auto& contract = handlers[index].contract;
        for (const auto& command : contract.commands) {
            if (command.kind == HandlerCommandKind::Add && command.target.has_value()) {
                add(*command.target);
            }
            if (command.kind != HandlerCommandKind::Spawn) {
                continue;
            }
            // A spawn whose template is not known may give any single trait.
            const auto tree = command.target.has_value() ? templates.find(*command.target) : templates.end();
            std::ranges::for_each(tree == templates.end() ? singles.traits : tree->second, add);
        }
        for (const auto& function : contract.native_spawns) {
            std::ranges::for_each(native_single_gives(function, singles), add);
        }
    }
    return gives;
}

bool creates_entities(const HandlerContract& contract) {
    return !contract.native_spawns.empty() ||
           std::ranges::contains(contract.commands, HandlerCommandKind::Spawn, &InferredHandlerCommand::kind);
}

// Whether two executions of one handler can give different results in
// different orders.
bool executions_conflict(const CommitContext& context, const HandlerContract& contract) {
    if (creates_entities(contract)) {
        return true;
    }
    const auto names_field = [&](const SymbolId& trait) {
        const auto& fields = contract.projected_fields(trait);
        return fields.all || !fields.fields.empty();
    };
    if (!contract.effect_acts.empty() || std::ranges::any_of(contract.projects, names_field)) {
        return true;
    }
    for (const auto& trait : contract.writes) {
        const auto& access = field_access(contract.write_fields, trait);
        const auto ordered = [&](const std::string& field) {
            const auto kind = write_kind(contract, trait, field);
            return !writes_commute(kind, kind);
        };
        if (access.all || std::ranges::any_of(access.fields, ordered)) {
            return true;
        }
    }
    return std::ranges::any_of(contract.commands, [&](const InferredHandlerCommand& command) {
        return std::ranges::any_of(contract.commands, [&](const InferredHandlerCommand& other) {
            return contested_trait(context,
                                   IssuedCommand{.handler = &contract, .command = &command},
                                   IssuedCommand{.handler = &contract, .command = &other},
                                   false)
                .has_value();
        });
    });
}

// The trait a transform propagation rule derives, which every other writer of
// that trait in the same trigger must precede.
std::optional<SymbolId> derived_trait(const HandlerNode& handler) {
    const auto& rule       = handler.identity.rule;
    const bool propagation = rule.local_name == "TransformPropagation" &&
                             (rule.module.name == "std.transform.flat" || rule.module.name == "std.transform.volume");
    if (!propagation) {
        return std::nullopt;
    }
    return make_symbol_id(SymbolKind::Trait, rule.module.name, "WorldTransform");
}

bool feeds_derivation(const std::unordered_set<SymbolId>& produced, const HandlerNode& derivation) {
    const auto trait = derived_trait(derivation);
    return trait.has_value() && produced.contains(*trait);
}

// Orients conflicts between a handler and the members of a `pub group` from a
// module it imports. The whole group decides, so every member edge points the
// same way and the group's own chain can't form a cycle with the handler.
class PublicGroupOrder {
public:
    PublicGroupOrder(const ExecutionGraph& graph,
                     const std::vector<std::unordered_set<SymbolId>>& produced,
                     const ReachabilityFacts* facts)
        : graph_(&graph)
        , produced_(&produced)
        , facts_(facts)
        , imports_(import_closure(graph.module_imports)) {
        group_modules_.reserve(graph.handlers.size());
        for (const auto& handler : graph.handlers) {
            group_modules_.push_back(public_group_module(handler));
        }
    }

    struct Decision {
        bool left_first = false;
        ScheduleEdgeOrientation orientation = ScheduleEdgeOrientation::ImporterBeforePublicGroup;
    };

    [[nodiscard]] std::optional<Decision> decide(std::size_t left, std::size_t right) const {
        if (imports_group_of(left, right)) {
            return decide_for_importer(left, right, true);
        }
        if (imports_group_of(right, left)) {
            return decide_for_importer(right, left, false);
        }
        return std::nullopt;
    }

private:
    [[nodiscard]] const std::string* public_group_module(const HandlerNode& handler) const {
        if (!handler.group.has_value()) {
            return nullptr;
        }
        const auto declared = std::ranges::find(graph_->group_declarations, *handler.group, &GroupDeclaration::group);
        return declared != graph_->group_declarations.end() && declared->is_pub ? &handler.group->module.name : nullptr;
    }

    [[nodiscard]] bool imports_group_of(std::size_t importer, std::size_t member) const {
        const auto* module = group_modules_[member];
        if (module == nullptr || group_modules_[importer] != nullptr) {
            return false;
        }
        const auto found = imports_.find(graph_->handlers[importer].identity.rule.module.name);
        return found != imports_.end() && found->second.contains(*module);
    }

    // A two-way or effect-only conflict with the group runs the importer first;
    // a one-way conflict runs the writer first.
    [[nodiscard]] Decision decide_for_importer(std::size_t importer, std::size_t member, bool importer_is_left) const {
        const auto& handler    = graph_->handlers[importer];
        const auto& group      = graph_->handlers[member].group;
        bool importer_writes   = false;
        bool group_writes      = false;
        for (std::size_t index = 0; index < graph_->handlers.size(); ++index) {
            const auto& other = graph_->handlers[index];
            if (other.group != group || other.identity.trigger != handler.identity.trigger) {
                continue;
            }
            importer_writes = importer_writes || writes_any(facts_, handler, other, (*produced_)[importer]);
            group_writes    = group_writes || writes_any(facts_, other, handler, (*produced_)[index]);
        }
        if (importer_writes == group_writes) {
            return Decision{.left_first = importer_is_left};
        }
        return Decision{.left_first  = importer_writes == importer_is_left,
                        .orientation = ScheduleEdgeOrientation::WriterBeforeReader};
    }

    const ExecutionGraph* graph_;
    const std::vector<std::unordered_set<SymbolId>>* produced_;
    const ReachabilityFacts* facts_;
    std::unordered_map<std::string, std::unordered_set<std::string>> imports_;
    std::vector<const std::string*> group_modules_;
};

// How `handler` touches the field, or the whole trait when `field` is unset.
std::string access_text(const HandlerNode& handler, const SymbolId& trait, const std::optional<std::string>& field) {
    const auto& contract = handler.contract;
    // A projection can also create the entry, which gives every field it does not name its default.
    const bool reads =
        field.has_value() && contract.reads.contains(trait) && field_access(contract.read_fields, trait).covers(*field);
    if (contract.projects.contains(trait) && (!reads || contract.projected_fields(trait).covers(*field))) {
        return "project";
    }
    if (!field.has_value()) {
        return contract.writes.contains(trait) ? "write" : "read";
    }
    const bool writes = contract.writes.contains(trait) && field_access(contract.write_fields, trait).covers(*field);
    return writes ? write_kind_name(write_kind(contract, trait, *field)) : "read";
}

// The data, command and effect reasons two handlers' runs do not commute.
struct PairConflict {
    std::vector<FieldProvenance> fields;  // sorted by trait canonical id
    bool left_writes_right = false;
    bool right_writes_left = false;
    std::vector<std::string> effects;   // sorted
    std::vector<std::string> commands;  // sorted

    [[nodiscard]] bool empty() const {
        return fields.empty() && effects.empty() && commands.empty();
    }
};

// With `disjoint` domains, a trait both handlers touch only through their own rows doesn't conflict.
PairConflict pair_conflict(const CommitContext& context,
                           const HandlerNode& left,
                           const HandlerNode& right,
                           const std::unordered_set<SymbolId>& left_produced,
                           const std::unordered_set<SymbolId>& right_produced,
                           const std::vector<SymbolId>& left_gives,
                           const std::vector<SymbolId>& right_gives,
                           bool disjoint = false) {
    PairConflict conflict;
    const auto add_overlaps = [&](const HandlerNode& producer,
                                  const HandlerNode& consumer,
                                  const std::unordered_set<SymbolId>& produced) {
        bool found_any = false;
        for (const auto& trait : produced) {
            if (disjoint && producer.contract.own_row_traits.contains(trait) &&
                consumer.contract.own_row_traits.contains(trait)) {
                continue;
            }
            const auto overlap = conflicting_overlap(context.facts, producer, consumer, trait);
            if (!overlap.has_value()) {
                continue;
            }
            found_any           = true;
            const auto existing = std::ranges::find(conflict.fields, trait, &FieldProvenance::trait);
            if (existing == conflict.fields.end()) {
                conflict.fields.push_back(FieldProvenance{.trait = trait, .access = *overlap});
            } else {
                merge_field_access(existing->access, *overlap);
            }
        }
        return found_any;
    };
    conflict.left_writes_right = add_overlaps(left, right, left_produced);
    conflict.right_writes_left = add_overlaps(right, left, right_produced);
    std::ranges::sort(conflict.fields, {}, [](const FieldProvenance& entry) { return make_canonical_id(entry.trait); });
    for (const auto& effect : left.contract.effects) {
        const bool acts = left.contract.effect_acts.contains(effect) || right.contract.effect_acts.contains(effect);
        if (acts && right.contract.effects.contains(effect)) {
            conflict.effects.push_back(effect);
        }
    }
    std::ranges::sort(conflict.effects);
    conflict.commands = command_conflicts(context, left.contract, right.contract, disjoint);
    for (const auto& trait : left_gives) {
        if (std::ranges::contains(right_gives, trait)) {
            conflict.commands.push_back("single trait " + make_canonical_id(trait) + ": both give it");
        }
    }
    std::ranges::sort(conflict.commands);
    return conflict;
}

}  // namespace

bool proven_disjoint_domains(const ReachabilityFacts& facts, const HandlerContract& left, const HandlerContract& right) {
    return domains_disjoint(&facts, left, right, live_domain(facts, left) && live_domain(facts, right));
}

std::vector<std::string> conflict_reasons(const HandlerNode& first,
                                          const HandlerNode& second,
                                          const std::vector<FieldProvenance>& fields,
                                          const std::vector<std::string>& channels,
                                          const std::vector<std::string>& effects) {
    std::vector<std::string> reasons;
    for (const auto& provenance : fields) {
        const auto side = [&](const std::optional<std::string>& field) {
            std::ostringstream text;
            text << " (" << first.identity.rule.local_name << ": " << access_text(first, provenance.trait, field) << ", "
                 << second.identity.rule.local_name << ": " << access_text(second, provenance.trait, field) << ")";
            return std::move(text).str();
        };
        const auto trait = make_canonical_id(provenance.trait);
        if (provenance.access.all) {
            reasons.push_back(std::format("{} all fields{}", trait, side(std::nullopt)));
            continue;
        }
        for (const auto& field : provenance.access.fields) {
            reasons.push_back(std::format("{}.{}{}", trait, field, side(field)));
        }
    }
    reasons.insert(reasons.end(), channels.begin(), channels.end());
    for (const auto& effect : effects) {
        reasons.push_back("effect " + effect);
    }
    return reasons;
}

namespace {

// The program's handlers, indexed as in the graph, followed by the runtime's
// own event consumers, which act on their effect in arrival order.
class ConflictNodes {
public:
    ConflictNodes(const ExecutionGraph& graph,
                  const std::vector<std::unordered_set<SymbolId>>& produced,
                  const SingleGives& gives)
        : produced_(&produced),
          gives_(&gives) {
        for (const auto& handler : graph.handlers) {
            nodes_.push_back(&handler);
        }
        for (const auto& consumer : native_consumers()) {
            add_native_consumer(graph, consumer);
        }
    }

    [[nodiscard]] std::size_t size() const {
        return nodes_.size();
    }
    [[nodiscard]] const HandlerNode& node(std::size_t index) const {
        return *nodes_[index];
    }
    // Native consumers produce no traits.
    [[nodiscard]] const std::unordered_set<SymbolId>& produced(std::size_t index) const {
        static const std::unordered_set<SymbolId> none;
        return index < produced_->size() ? (*produced_)[index] : none;
    }
    [[nodiscard]] const std::vector<SymbolId>& gives(std::size_t index) const {
        static const std::vector<SymbolId> none;
        return index < gives_->size() ? (*gives_)[index] : none;
    }
    // (producer, native consumer) for every emit of a runtime-consumed event.
    [[nodiscard]] const std::vector<std::pair<std::size_t, std::size_t>>& native_flows() const {
        return native_flows_;
    }

private:
    void add_native_consumer(const ExecutionGraph& graph, const NativeConsumer& consumer) {
        std::optional<std::size_t> index;
        for (std::size_t producer = 0; producer < graph.handlers.size(); ++producer) {
            const auto& emits = graph.handlers[producer].contract.emits;
            const auto event  = std::ranges::find_if(
                emits, [&](const SymbolId& emitted) { return make_canonical_id(emitted) == consumer.event; });
            if (event == emits.end()) {
                continue;
            }
            if (!index.has_value()) {
                index = nodes_.size();
                nodes_.push_back(&native_.emplace_back(native_node(*event, consumer)));
            }
            native_flows_.emplace_back(producer, *index);
        }
    }

    static HandlerNode native_node(const SymbolId& event, const NativeConsumer& consumer) {
        HandlerNode node{
            .identity = HandlerIdentity{.rule    = make_symbol_id(SymbolKind::Rule, event.module.name, "Runtime"),
                                        .trigger = ResolvedHandlerTrigger{.kind = HandlerTriggerKind::Event, .symbol = event}},
            .implementation = HandlerImplementationKind::External};
        node.contract.effects.emplace(consumer.effect);
        node.contract.effect_acts.emplace(consumer.effect);
        return node;
    }

    std::vector<const HandlerNode*> nodes_;
    const std::vector<std::unordered_set<SymbolId>>* produced_;
    const SingleGives* gives_;
    std::deque<HandlerNode> native_;
    std::vector<std::pair<std::size_t, std::size_t>> native_flows_;
};

// Why two runs do not commute, filled lazily per handler pair; empty when they commute.
class RunConflicts {
public:
    RunConflicts(const ConflictNodes& nodes, const CommitContext& context)
        : nodes_(&nodes)
        , context_(context) {}

    const std::string& reason(std::size_t left, std::size_t right) {
        const auto key   = std::pair(std::min(left, right), std::max(left, right));
        const auto found = cache_.find(key);
        if (found != cache_.end()) {
            return found->second;
        }
        return cache_.emplace(key, compute(key.first, key.second)).first->second;
    }

private:
    [[nodiscard]] std::string compute(std::size_t left, std::size_t right) const {
        const auto& first  = nodes_->node(left);
        const auto& second = nodes_->node(right);
        if (left == right && !executions_conflict(context_, first.contract) && nodes_->gives(left).empty()) {
            return {};
        }
        const auto conflict = pair_conflict(context_,
                                            first,
                                            second,
                                            nodes_->produced(left),
                                            nodes_->produced(right),
                                            nodes_->gives(left),
                                            nodes_->gives(right));
        auto reasons        = conflict_reasons(first, second, conflict.fields, conflict.commands, conflict.effects);
        if (reasons.empty() && left == right) {
            reasons.emplace_back(creates_entities(first.contract) ? "its runs create entities in their order"
                                                                  : "its runs do not commute");
        }
        return joined(reasons, ", ");
    }

    const ConflictNodes* nodes_;
    CommitContext context_;
    std::map<std::pair<std::size_t, std::size_t>, std::string> cache_;
};

// A run's place relative to the producer that reaches it: commit rounds after
// the producer's, then the cascade generation within that round.
struct Position {
    std::uint32_t round = 0;
    std::uint32_t depth = 0;

    friend auto operator<=>(const Position&, const Position&) = default;
};

// A handler run reached from a producer, with the shortest delivery path to it.
// A delayed run has no position.
struct ReachedRun {
    std::size_t handler = 0;
    Position position;
    bool delayed = false;
    std::vector<std::string> path;
};

// Which runs each handler's occurrences reach, and the occurrence races
// between two co-eligible handlers.
class OccurrenceReach {
public:
    OccurrenceReach(const ExecutionGraph& graph, const ConflictNodes& nodes, RunConflicts& conflicts)
        : nodes_(&nodes),
          conflicts_(&conflicts) {
        std::unordered_map<HandlerIdentity, std::size_t, HandlerIdentityHash> index;
        for (std::size_t handler = 0; handler < graph.handlers.size(); ++handler) {
            index.emplace(graph.handlers[handler].identity, handler);
        }
        edges_.resize(nodes.size());
        const auto add = [&](std::size_t from, std::size_t to, bool lifecycle, bool delayed) {
            auto label    = nodes.node(to).identity.trigger.debug_string();
            auto& targets = edges_[from];
            const Edge edge{.to = to, .lifecycle = lifecycle, .delayed = delayed, .label = std::move(label)};
            if (!std::ranges::contains(targets, edge)) {
                targets.push_back(edge);
            }
        };
        for (const auto& flow : graph.event_flows) {
            add(index.at(flow.producer), index.at(flow.consumer), false, flow.delayed);
        }
        for (const auto& flow : graph.lifecycle_flows) {
            add(index.at(flow.producer), index.at(flow.consumer), true, flow.delayed);
        }
        for (const auto& [producer, consumer] : nodes.native_flows()) {
            add(producer, consumer, false, false);
        }
        for (auto& targets : edges_) {
            std::ranges::sort(targets, {}, [&](const Edge& edge) {
                return std::pair(edge.label, nodes.node(edge.to).identity.canonical_id());
            });
        }
        std::vector<bool> immediate_cause(nodes.size());
        for (const auto& targets : edges_) {
            for (const auto& edge : targets) {
                immediate_cause[edge.to] = immediate_cause[edge.to] || (edge.lifecycle && !edge.delayed);
            }
        }
        for (auto& targets : edges_) {
            for (auto& edge : targets) {
                edge.merges = edge.lifecycle && edge.delayed && immediate_cause[edge.to];
            }
        }
        reach_.resize(nodes.size());
        rank_.resize(nodes.size());
    }

    // The shortest race between runs reached from `left` and from `right`, if any.
    [[nodiscard]] std::optional<std::string> race(std::size_t left, std::size_t right) {
        if (nodes_->node(right).identity.canonical_id() < nodes_->node(left).identity.canonical_id()) {
            std::swap(left, right);
        }
        const auto& first  = reach(left);
        const auto& second = reach(right);
        std::optional<std::pair<std::size_t, std::string>> best;
        for (const auto& one : first) {
            for (const auto& other : second) {
                const bool together = one.delayed == other.delayed && (one.delayed || one.position == other.position);
                if (!together) {
                    continue;
                }
                const auto& reason = conflicts_->reason(one.handler, other.handler);
                if (reason.empty()) {
                    continue;
                }
                auto candidate = std::pair(one.path.size() + other.path.size(),
                                           describe(left, one) + "; " + describe(right, other) + ": " + reason);
                if (!best.has_value() || candidate < *best) {
                    best = std::move(candidate);
                }
            }
        }
        if (!best.has_value()) {
            return std::nullopt;
        }
        return std::move(best->second);
    }

private:
    struct Edge {
        std::size_t to = 0;
        bool lifecycle = false;
        bool delayed   = false;
        std::string label;
        bool merges = false;  // delayed, but another handler can deliver the same change at once

        friend bool operator==(const Edge&, const Edge&) = default;
    };

    [[nodiscard]] std::string describe(std::size_t producer, const ReachedRun& run) const {
        return nodes_->node(producer).identity.canonical_id() + " via " + joined(run.path, " -> ") + " reaches " +
               nodes_->node(run.handler).identity.canonical_id();
    }

    // The longest path of immediate edges that ends at the handler; they form a DAG.
    std::uint32_t rank(std::size_t handler) {  // NOLINT(misc-no-recursion) -- bounded by the longest path
        if (rank_[handler].has_value()) {
            return *rank_[handler];
        }
        std::uint32_t longest = 0;
        for (std::size_t source = 0; source < edges_.size(); ++source) {
            if (std::ranges::any_of(edges_[source],
                                    [&](const Edge& edge) { return edge.to == handler && !edge.delayed; })) {
                longest = std::max(longest, rank(source) + 1);
            }
        }
        rank_[handler] = longest;
        return longest;
    }

    // Breadth-first, so each run keeps its shortest path. An immediate run lies at the end of a chain of
    // immediate edges, so no reachable position is past its handler's rank, and the search ends.
    const std::vector<ReachedRun>& reach(std::size_t producer) {
        auto& cached = reach_[producer];
        if (cached.has_value()) {
            return *cached;
        }
        std::vector<ReachedRun> runs;
        std::set<std::tuple<std::size_t, bool, Position>> seen;
        std::deque<ReachedRun> pending{ReachedRun{.handler = producer}};
        while (!pending.empty()) {
            const auto current = std::move(pending.front());
            pending.pop_front();
            const auto follow = [&](const Edge& edge, bool merged) {
                const bool delayed = edge.delayed && !merged;
                ReachedRun next{.handler = edge.to, .delayed = current.delayed || delayed, .path = current.path};
                if (!next.delayed) {
                    next.position = edge.lifecycle ? Position{.round = current.position.round + 1, .depth = 0}
                                                   : Position{.round = current.position.round,
                                                              .depth = current.position.depth + 1};
                }
                next.path.push_back(edge.label + (merged ? " (merged)" : delayed ? " (delayed)" : ""));
                const bool possible = next.delayed || next.position.round + next.position.depth <= rank(edge.to);
                if (!possible || !seen.emplace(next.handler, next.delayed, next.position).second) {
                    return;
                }
                runs.push_back(next);
                pending.push_back(std::move(next));
            };
            for (const auto& edge : edges_[current.handler]) {
                follow(edge, false);
                if (edge.merges && !current.delayed) {
                    follow(edge, true);
                }
            }
        }
        cached = std::move(runs);
        return *cached;
    }

    const ConflictNodes* nodes_;
    RunConflicts* conflicts_;
    std::vector<std::vector<Edge>> edges_;
    std::vector<std::optional<std::vector<ReachedRun>>> reach_;
    std::vector<std::optional<std::uint32_t>> rank_;
};

// A conflict no meaningful rule orients; `first` has the smaller canonical id.
struct UnorientableConflict {
    const HandlerNode* first  = nullptr;
    const HandlerNode* second = nullptr;
    std::vector<FieldProvenance> fields;
    std::vector<std::string> effects;
    std::vector<std::string> channels;
    std::string joining;  // the one archetype that joins otherwise disjoint domains, if that is all
    bool in_walk = false;  // both rules belong to one tree walk, where either order is possible
};

// How `from`'s module names `handler` in an `after:` entry.
std::string handler_reference(const HandlerNode& handler, const HandlerNode& from) {
    const auto& rule    = handler.identity.rule;
    const auto& trigger = handler.identity.trigger;
    const auto& module  = from.identity.rule.module;
    const auto name     = rule.module == module ? rule.local_name : make_canonical_id(rule);
    // std.core is in scope everywhere; any other module's symbol is spelled in full.
    const bool local    = trigger.symbol.module == module || trigger.symbol.module.name == "std.core";
    const auto symbol   = local ? trigger.symbol.local_name : make_canonical_id(trigger.symbol);
    const auto event    = trigger.is_lifecycle() ? std::string(handler_trigger_kind_name(trigger.kind)) + " " + symbol
                                                 : symbol;
    return name + "/on " + event;
}

std::string unorientable_message(const UnorientableConflict& conflict) {
    const auto& first  = *conflict.first;
    const auto& second = *conflict.second;
    const auto listed  = joined(conflict_reasons(first, second, conflict.fields, conflict.channels, conflict.effects), ", ");
    const auto between = "unorientable conflict between '" + first.identity.canonical_id() + "' and '" +
                         second.identity.canonical_id() + "' on " + listed + conflict.joining;
    const bool first_observes  = !conflict.in_walk && first.contract.observes_projection_of(second.contract);
    const bool second_observes = !conflict.in_walk && second.contract.observes_projection_of(first.contract);
    if (first_observes && second_observes) {
        return between + "; each observes what the other projects, so no order satisfies both";
    }
    const auto run_after = [](const HandlerNode& earlier, const HandlerNode& later) {
        return "'after: " + handler_reference(earlier, later) + "' to the " + handler_reference(later, earlier) +
               " handler";
    };
    const auto prefix = between + "; nothing orders them: add ";
    if (first_observes) {
        return prefix + run_after(second, first);
    }
    if (second_observes) {
        return prefix + run_after(first, second);
    }
    return prefix + run_after(second, first) + ", or " + run_after(first, second);
}

// Names the trait set, and where it comes from, when it alone joins two otherwise disjoint domains.
std::string joining_archetype(const ReachabilityFacts& facts, const TraitDomain& left, const TraitDomain& right) {
    if (!facts.derived || nested_domains(left, right) || nested_domains(right, left)) {
        return {};
    }
    // What either handler projects is absent at first, so the entity is named without it.
    const auto projected = [&](const SymbolId& trait) {
        return left.handler->projects.contains(trait) || right.handler->projects.contains(trait);
    };
    const ReachableTraitSet* joint = nullptr;
    for (const auto& set : facts.trait_sets) {
        if (!matches_both(set, left, right) || std::ranges::any_of(set.traits, projected)) {
            continue;
        }
        if (joint != nullptr) {
            return {};
        }
        joint = &set;
    }
    if (joint == nullptr) {
        return {};
    }
    const auto& set = *joint;
    std::vector<std::string> traits;
    std::ranges::transform(set.traits, std::back_inserter(traits), [](const SymbolId& trait) { return make_canonical_id(trait); });
    std::vector<std::string> origins;
    for (const auto& origin : facts.origins) {
        if (std::ranges::contains(origin.trait_sets, set)) {
            origins.push_back(canonical_node_string(origin.node));
        }
    }
    auto text = "; the two domains meet only in entities with " + joined(traits, ", ");
    return origins.empty() ? text : text + " (" + joined(origins, ", ") + ")";
}

// The one pair of target domains through which two handlers conflict, when they only conflict on co-projected traits.
std::optional<std::pair<TraitDomain, TraitDomain>> joined_projections(const ReachabilityFacts* facts,
                                                                      const HandlerNode& left,
                                                                      const HandlerNode& right,
                                                                      const std::vector<SymbolId>& traits) {
    std::vector<MeetingTargets> meeting;
    for (const auto& trait : traits) {
        if (observed_overlap(left, right, trait).has_value() || observed_overlap(right, left, trait).has_value()) {
            return std::nullopt;
        }
        std::ranges::copy(meeting_targets(facts, left.contract, right.contract, trait), std::back_inserter(meeting));
    }
    if (meeting.size() != 1 || !meeting.front().left.has_value() || !meeting.front().right.has_value()) {
        return std::nullopt;
    }
    return std::pair(*meeting.front().left, *meeting.front().right);
}

// Round d = the longest chain of same-phase keep reads below a rule; loops are rejected elsewhere.
void record_keep_rounds(ExecutionGraph& graph) {
    const auto count = graph.handlers.size();
    std::unordered_map<TableRef, std::size_t> keeper;
    for (std::size_t index = 0; index < count; ++index) {
        const auto& handler = graph.handlers[index];
        if (handler.kept.has_value() && handler.identity.trigger.kind == HandlerTriggerKind::Phase) {
            keeper.emplace(*handler.kept, index);
        }
    }
    std::vector<std::vector<std::size_t>> readers(count);
    std::vector<std::size_t> waiting(count, 0);
    for (const auto& [table, index] : keeper) {
        const auto& handler = graph.handlers[index];
        for (const auto& read : tables_read_by(handler.contract)) {
            const auto input = keeper.find(read);
            if (input == keeper.end() || input->second == index ||
                graph.handlers[input->second].identity.trigger != handler.identity.trigger) {
                continue;
            }
            readers[input->second].push_back(index);
            ++waiting[index];
        }
    }
    std::vector<std::uint32_t> depth(count, 0);
    std::vector<std::size_t> ready;
    for (const auto& [table, index] : keeper) {
        if (waiting[index] == 0) {
            ready.push_back(index);
        }
    }
    std::map<std::pair<std::string, std::uint32_t>, KeepRound> rounds;
    while (!ready.empty()) {
        const auto index = ready.back();
        ready.pop_back();
        const auto& handler = graph.handlers[index];
        if (depth[index] > 0) {
            auto& round = rounds[{make_canonical_id(handler.identity.trigger.symbol), depth[index]}];
            round.phase = handler.identity.trigger.symbol;
            round.depth = depth[index];
            round.handlers.push_back(handler.identity);
        }
        for (const auto reader : readers[index]) {
            depth[reader] = std::max(depth[reader], depth[index] + 1);
            if (--waiting[reader] == 0) {
                ready.push_back(reader);
            }
        }
    }
    graph.keep_rounds.clear();
    for (auto& [key, round] : rounds) {
        std::ranges::sort(round.handlers, {}, &HandlerIdentity::canonical_id);
        graph.keep_rounds.push_back(std::move(round));
    }
}

}  // namespace

// The single consolidated home for what used to be two independently-duplicated
// ~250-line scheduling algorithms; see design.md D1-D5.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
bool compute_handler_schedule(ExecutionGraph& graph,
                              const TemplateTraitLookup& templates,
                              const SingleTraitFacts& singles,
                              const CommitChecks& checks,
                              const ReachabilityFacts* reachability,
                              ErrorReporter& errors) {
    std::unordered_map<HandlerIdentity, const HandlerNode*, HandlerIdentityHash> nodes;
    for (const auto& handler : graph.handlers) {
        nodes.emplace(handler.identity, &handler);
    }

    // ── Phase-barrier and event-flow construction ───────────────────────────
    // Phase completion is a barrier relation, not an ordinary handler-order
    // edge. A downstream phase activation can begin only after each direct
    // upstream phase has completed its entire activation batch (including all
    // periodic repetitions), so attach every direct phase dependency to every
    // handler selected by the downstream phase.
    for (const auto& phase : graph.phases) {
        for (const auto& upstream : phase.completion_dependencies) {
            for (const auto& handler : graph.handlers) {
                if (handler.identity.trigger.kind == HandlerTriggerKind::Phase &&
                    handler.identity.trigger.symbol == phase.phase) {
                    graph.phase_barriers.push_back(
                        PhaseBarrierEdge{.upstream_phase = upstream, .downstream_handler = handler.identity});
                }
            }
        }
    }
    // Event delivery is deliberately separate from schedule dependencies:
    // producer/consumer feedback is legal because every cycle is delayed
    // (classify_delivery_cycles). Sort each producer's canonical event IDs so
    // graph artifacts never inherit unordered_set iteration order.
    for (const auto& producer : graph.handlers) {
        std::vector<SymbolId> emitted(producer.contract.emits.begin(), producer.contract.emits.end());
        std::ranges::sort(emitted, [](const SymbolId& left, const SymbolId& right) {
            return make_canonical_id(left) < make_canonical_id(right);
        });
        for (const auto& event : emitted) {
            for (const auto& consumer : graph.handlers) {
                if (consumer.identity.trigger.kind == HandlerTriggerKind::Event &&
                    consumer.identity.trigger.symbol == event) {
                    graph.event_flows.push_back(
                        EventFlowEdge{.producer = producer.identity, .event = event, .consumer = consumer.identity});
                }
            }
        }
    }

    record_keep_rounds(graph);
    classify_delivery_cycles(graph, templates);

    // ── Conflict-edge detection ──────────────────────────────────────────────
    // Contracts create serialization requirements only between handlers that
    // are co-eligible for the same canonical trigger. Detect the conflict
    // independently from its direction so provenance survives whichever
    // ordering rule wins. explicit_adjacency/explicitly_precedes reflect the
    // caller's already-inserted explicit edges (from AST after: clauses or
    // cross-module linking) and decide orientation below.
    std::unordered_map<HandlerIdentity, std::vector<HandlerIdentity>, HandlerIdentityHash> explicit_adjacency;
    for (const auto& edge : graph.schedule_edges) {
        const bool is_explicit = edge.kind == ScheduleEdgeKind::ExplicitHandler ||
                                 edge.kind == ScheduleEdgeKind::ExplicitRule ||
                                 edge.kind == ScheduleEdgeKind::ExplicitGroup;
        if (is_explicit && nodes.contains(edge.before) && nodes.contains(edge.after)) {
            explicit_adjacency[edge.before].push_back(edge.after);
        }
    }
    const auto explicitly_precedes = [&](const HandlerIdentity& before, const HandlerIdentity& after) {
        std::vector<HandlerIdentity> pending{before};
        std::unordered_set<HandlerIdentity, HandlerIdentityHash> visited;
        while (!pending.empty()) {
            auto current = pending.back();
            pending.pop_back();
            if (!visited.insert(current).second) {
                continue;
            }
            if (current == after) {
                return true;
            }
            if (const auto found = explicit_adjacency.find(current); found != explicit_adjacency.end()) {
                pending.insert(pending.end(), found->second.begin(), found->second.end());
            }
        }
        return false;
    };

    const auto produced_by_handler = precompute_produced_by_handler(graph.handlers);
    const auto gives_by_handler    = single_gives_by_handler(graph.handlers, templates, singles);
    std::vector<bool> own_row(graph.handlers.size());
    std::vector<bool> live(graph.handlers.size());
    for (std::size_t index = 0; index < graph.handlers.size(); ++index) {
        const auto& contract = graph.handlers[index].contract;
        own_row[index]       = touches_own_row(contract);
        live[index] = own_row[index] && reachability != nullptr && reachability->derived &&
                      live_domain(*reachability, contract);
    }

    const PublicGroupOrder public_group_order(graph, produced_by_handler, reachability);
    const ConflictNodes conflict_nodes(graph, produced_by_handler, gives_by_handler);
    const CommitContext commit{.checks = &checks, .facts = reachability};
    RunConflicts run_conflicts(conflict_nodes, commit);
    OccurrenceReach occurrence_reach(graph, conflict_nodes, run_conflicts);
    std::vector<UnorientableConflict> unorientable;

    const auto cycles = find_projection_cycles(graph, errors);
    std::vector<const ProjectionCycle*> cycle_of(graph.handlers.size());
    for (const auto& cycle : cycles) {
        for (const auto member : cycle.members) {
            cycle_of[member] = &cycle;
        }
    }
    const auto order_in_walk = [&](std::size_t left_index, std::size_t right_index) {
        const auto& left  = graph.handlers[left_index];
        const auto& right = graph.handlers[right_index];
        std::vector<FieldProvenance> fields;
        for (const auto& trait : produced_by_handler[left_index]) {
            if (auto shared = co_projected_overlap(reachability, left, right, trait)) {
                fields.push_back(FieldProvenance{.trait = trait, .access = std::move(*shared)});
            }
        }
        if (fields.empty() || explicitly_precedes(left.identity, right.identity) ||
            explicitly_precedes(right.identity, left.identity)) {
            return;
        }
        std::ranges::sort(fields, {}, [](const FieldProvenance& entry) { return make_canonical_id(entry.trait); });
        const bool left_smaller = left.identity.canonical_id() < right.identity.canonical_id();
        unorientable.push_back(UnorientableConflict{.first   = left_smaller ? &left : &right,
                                                    .second  = left_smaller ? &right : &left,
                                                    .fields  = std::move(fields),
                                                    .in_walk = true});
    };

    struct Orientation {
        bool left_first = false;
        ScheduleEdgeOrientation reason;
    };
    // Co-projected traits don't count: an observer that also projects still runs after the other projector.
    const auto feeds_beyond_projection = [&](std::size_t writer, std::size_t reader) {
        const auto& source = graph.handlers[writer];
        const auto& target = graph.handlers[reader];
        return std::ranges::any_of(produced_by_handler[writer], [&](const SymbolId& trait) {
            return !target.contract.projects.contains(trait) &&
                   conflicting_overlap(reachability, source, target, trait).has_value();
        });
    };
    const auto orient = [&](std::size_t left_index,
                            std::size_t right_index,
                            bool left_writes_right,
                            bool right_writes_left) -> std::optional<Orientation> {
        const auto& left  = graph.handlers[left_index];
        const auto& right = graph.handlers[right_index];
        if (feeds_derivation(produced_by_handler[left_index], right)) {
            return Orientation{.left_first = true, .reason = ScheduleEdgeOrientation::DerivationAfterWriters};
        }
        if (feeds_derivation(produced_by_handler[right_index], left)) {
            return Orientation{.left_first = false, .reason = ScheduleEdgeOrientation::DerivationAfterWriters};
        }
        if (explicitly_precedes(left.identity, right.identity)) {
            return Orientation{.left_first = true, .reason = ScheduleEdgeOrientation::Explicit};
        }
        if (explicitly_precedes(right.identity, left.identity)) {
            return Orientation{.left_first = false, .reason = ScheduleEdgeOrientation::Explicit};
        }
        const bool left_projects_first  = right.contract.observes_projection_of(left.contract);
        const bool right_projects_first = left.contract.observes_projection_of(right.contract);
        if (left_projects_first != right_projects_first &&
            !feeds_beyond_projection(left_projects_first ? right_index : left_index,
                                     left_projects_first ? left_index : right_index)) {
            return Orientation{.left_first = left_projects_first, .reason = ScheduleEdgeOrientation::WriterBeforeReader};
        }
        if (const auto decision = public_group_order.decide(left_index, right_index)) {
            return Orientation{.left_first = decision->left_first, .reason = decision->orientation};
        }
        if (left_writes_right != right_writes_left) {
            return Orientation{.left_first = left_writes_right, .reason = ScheduleEdgeOrientation::WriterBeforeReader};
        }
        return std::nullopt;
    };

    for (std::size_t left_index = 0; left_index < graph.handlers.size(); ++left_index) {
        const auto& left = graph.handlers[left_index];
        for (std::size_t right_index = left_index + 1; right_index < graph.handlers.size(); ++right_index) {
            const auto& right = graph.handlers[right_index];
            if (left.identity.trigger != right.identity.trigger) {
                continue;
            }
            if (cycle_of[left_index] != nullptr && cycle_of[left_index] == cycle_of[right_index]) {
                if (cycle_of[left_index]->valid) {
                    order_in_walk(left_index, right_index);
                }
                continue;
            }

            const auto pair = [&](bool disjoint) {
                return pair_conflict(commit,
                                     left,
                                     right,
                                     produced_by_handler[left_index],
                                     produced_by_handler[right_index],
                                     gives_by_handler[left_index],
                                     gives_by_handler[right_index],
                                     disjoint);
            };
            const bool may_split = own_row[left_index] && own_row[right_index];
            const bool disjoint  = may_split && domains_disjoint(reachability,
                                                                left.contract,
                                                                right.contract,
                                                                live[left_index] && live[right_index]);
            auto conflict        = pair(disjoint);
            auto field_provenance = std::move(conflict.fields);
            std::vector<SymbolId> trait_provenance;
            trait_provenance.reserve(field_provenance.size());
            std::ranges::transform(field_provenance, std::back_inserter(trait_provenance), &FieldProvenance::trait);
            auto effect_provenance  = std::move(conflict.effects);
            auto channel_provenance = std::move(conflict.commands);
            if (auto race = occurrence_reach.race(left_index, right_index)) {
                channel_provenance.push_back(std::move(*race));
            }
            std::ranges::sort(channel_provenance);
            if (trait_provenance.empty() && effect_provenance.empty() && channel_provenance.empty()) {
                continue;
            }

            const auto oriented =
                orient(left_index, right_index, conflict.left_writes_right, conflict.right_writes_left);
            if (!oriented.has_value()) {
                const bool left_smaller = left.identity.canonical_id() < right.identity.canonical_id();
                std::optional<std::pair<TraitDomain, TraitDomain>> joined;
                if (reachability != nullptr && effect_provenance.empty() && channel_provenance.empty()) {
                    const bool only_rows =
                        may_split && !disjoint && unary_pair(left.contract, right.contract) && pair(true).empty();
                    joined = only_rows ? std::optional(std::pair(row_domain(left.contract), row_domain(right.contract)))
                                       : joined_projections(reachability, left, right, trait_provenance);
                }
                unorientable.push_back(UnorientableConflict{
                    .first    = left_smaller ? &left : &right,
                    .second   = left_smaller ? &right : &left,
                    .fields   = std::move(field_provenance),
                    .effects  = std::move(effect_provenance),
                    .channels = std::move(channel_provenance),
                    .joining =
                        joined.has_value() ? joining_archetype(*reachability, joined->first, joined->second) : ""});
                continue;
            }
            const auto* before     = oriented->left_first ? &left : &right;
            const auto* after      = oriented->left_first ? &right : &left;
            const auto orientation = oriented->reason;
            const auto add_data_edge = [&](const HandlerNode& from,
                                           const HandlerNode& to,
                                           ScheduleEdgeOrientation reason) {
                graph.schedule_edges.push_back(ScheduleEdge{.before           = from.identity,
                                                            .after            = to.identity,
                                                            .kind             = ScheduleEdgeKind::DataConflict,
                                                            .orientation      = reason,
                                                            .trait_provenance = trait_provenance,
                                                            .field_provenance = field_provenance});
            };
            // Only the importer rule settles a mutual pair; any other order that runs an observer
            // ahead of its projector keeps both edges as a cycle.
            const bool settled_by_group = orientation == ScheduleEdgeOrientation::ImporterBeforePublicGroup &&
                                          after->contract.observes_projection_of(before->contract);
            if (before->contract.observes_projection_of(after->contract) && !settled_by_group) {
                add_data_edge(*after, *before, ScheduleEdgeOrientation::WriterBeforeReader);
            }
            if (!trait_provenance.empty()) {
                add_data_edge(*before, *after, orientation);
            }
            if (!effect_provenance.empty()) {
                graph.schedule_edges.push_back(ScheduleEdge{.before            = before->identity,
                                                            .after             = after->identity,
                                                            .kind              = ScheduleEdgeKind::EffectConflict,
                                                            .orientation       = orientation,
                                                            .effect_provenance = std::move(effect_provenance)});
            }
            if (!channel_provenance.empty()) {
                graph.schedule_edges.push_back(ScheduleEdge{.before             = before->identity,
                                                            .after              = after->identity,
                                                            .kind               = ScheduleEdgeKind::ChannelConflict,
                                                            .orientation        = orientation,
                                                            .channel_provenance = std::move(channel_provenance)});
            }
        }
    }

    std::ranges::sort(unorientable, [](const UnorientableConflict& a, const UnorientableConflict& b) {
        return std::pair(a.first->identity.canonical_id(), a.second->identity.canonical_id()) <
               std::pair(b.first->identity.canonical_id(), b.second->identity.canonical_id());
    });
    for (const auto& conflict : unorientable) {
        errors.error(conflict.second->location, unorientable_message(conflict));
    }

    order_walks_as_one_step(graph, cycles, errors);

    // ── Handler-cycle DFS ─────────────────────────────────────────────────────
    // Each distinct cycle (by its canonical path string) is reported only
    // once, regardless of how many graph traversals reach it.
    enum class Color : std::uint8_t { White, Gray, Black };
    std::unordered_map<HandlerIdentity, Color, HandlerIdentityHash> color;
    std::unordered_map<HandlerIdentity, std::vector<HandlerIdentity>, HandlerIdentityHash> adjacency;
    for (const auto& [identity, unused] : nodes) {
        color[identity] = Color::White;
    }
    for (const auto& edge : graph.schedule_edges) {
        if (nodes.contains(edge.before) && nodes.contains(edge.after)) {
            adjacency[edge.before].push_back(edge.after);
        }
    }
    std::vector<HandlerIdentity> path;
    std::unordered_set<std::string> reported_cycles;
    std::function<void(const HandlerIdentity&)> dfs = [&](const HandlerIdentity& node) {
        color[node] = Color::Gray;
        path.push_back(node);
        for (const auto& neighbor : adjacency[node]) {
            if (color[neighbor] == Color::Gray) {
                const auto cycle_start = std::ranges::find(path, neighbor);
                std::ostringstream cycle;
                for (auto it = cycle_start; it != path.end(); ++it) {
                    if (it != cycle_start) {
                        cycle << " -> ";
                    }
                    cycle << it->canonical_id();
                }
                cycle << " -> " << neighbor.canonical_id();
                if (reported_cycles.insert(cycle.str()).second) {
                    errors.error({}, "handler cycle: " + cycle.str());
                }
            } else if (color[neighbor] == Color::White) {
                dfs(neighbor);
            }
        }
        path.pop_back();
        color[node] = Color::Black;
    };
    for (const auto& handler : graph.handlers) {
        if (color[handler.identity] == Color::White) {
            dfs(handler.identity);
        }
    }

    // ── Per-activation topological leveling ──────────────────────────────────
    // Finalize each activation-local scheduling DAG independently. A wave of
    // currently-ready handlers is one parallelizable dependency level; stable
    // declaration order within the wave is the sequential backend's tie-break.
    // Multiple provenance edges between the same pair represent one scheduling
    // dependency and therefore contribute only one indegree.
    std::vector<ResolvedHandlerTrigger> activations;
    for (const auto& handler : graph.handlers) {
        if (std::ranges::find(activations, handler.identity.trigger) == activations.end()) {
            activations.push_back(handler.identity.trigger);
        }
    }
    std::ranges::sort(activations, [&](const auto& left, const auto& right) {
        const auto lhs =
            std::ranges::find_if(graph.handlers, [&](const auto& node) { return node.identity.trigger == left; });
        const auto rhs =
            std::ranges::find_if(graph.handlers, [&](const auto& node) { return node.identity.trigger == right; });
        return lhs != graph.handlers.end() && rhs != graph.handlers.end()
                   ? declaration_precedes(*lhs, *rhs)
                   : make_canonical_id(left.symbol) < make_canonical_id(right.symbol);
    });
    for (const auto& activation : activations) {
        std::vector<const HandlerNode*> activation_nodes;
        for (const auto& handler : graph.handlers) {
            if (handler.identity.trigger == activation) {
                activation_nodes.push_back(&handler);
            }
        }
        std::ranges::sort(activation_nodes,
                          [](const auto* left, const auto* right) { return declaration_precedes(*left, *right); });
        std::unordered_map<HandlerIdentity, std::uint64_t, HandlerIdentityHash> indegree;
        std::unordered_map<HandlerIdentity, std::vector<HandlerIdentity>, HandlerIdentityHash> local_adjacency;
        for (const auto* node : activation_nodes) {
            indegree[node->identity] = 0;
        }
        std::unordered_set<std::string> dependency_pairs;
        for (const auto& edge : graph.schedule_edges) {
            if (!indegree.contains(edge.before) || !indegree.contains(edge.after)) {
                continue;
            }
            const auto pair = edge.before.canonical_id() + "\n" + edge.after.canonical_id();
            if (dependency_pairs.insert(pair).second) {
                local_adjacency[edge.before].push_back(edge.after);
                ++indegree[edge.after];
            }
        }
        std::unordered_set<HandlerIdentity, HandlerIdentityHash> emitted;
        std::uint64_t level_index = 0;
        while (emitted.size() < activation_nodes.size()) {
            std::vector<HandlerIdentity> ready;
            for (const auto* node : activation_nodes) {
                if (!emitted.contains(node->identity) && indegree[node->identity] == 0) {
                    ready.push_back(node->identity);
                }
            }
            if (ready.empty()) {
                // The DFS above already emitted canonical cycle diagnostics.
                break;
            }
            graph.dependency_levels.push_back(
                DependencyLevel{.activation = activation, .index = level_index++, .handlers = ready});
            graph.stable_topological_order.insert(graph.stable_topological_order.end(), ready.begin(), ready.end());
            for (const auto& identity : ready) {
                emitted.insert(identity);
                for (const auto& dependent : local_adjacency[identity]) {
                    if (indegree[dependent] > 0) {
                        --indegree[dependent];
                    }
                }
            }
        }
    }

    record_tree_walks(graph, cycles);
    return !errors.has_errors();
}

namespace {

using HandlerOrder = std::pair<HandlerIdentity, HandlerIdentity>;  // (before, after)

// A rule-level group reference orders one handler against every member.
std::vector<HandlerOrder> group_reference_orders(const ExecutionGraph& graph) {
    std::vector<HandlerOrder> orders;
    for (const auto& ordering : graph.group_orderings) {
        const bool before = ordering.direction == GroupOrderingDirection::Before;
        for (const auto& member : graph.handlers) {
            if (member.group != ordering.group || member.identity == ordering.handler) {
                continue;
            }
            orders.emplace_back(before ? ordering.handler : member.identity,
                                before ? member.identity : ordering.handler);
        }
    }
    return orders;
}

// A group's after: orders every member after every member of each listed group.
std::vector<HandlerOrder> group_after_orders(const ExecutionGraph& graph) {
    const auto members_of = [&](const SymbolId& group) {
        return graph.handlers | std::views::filter([&group](const HandlerNode& node) { return node.group == group; });
    };
    std::vector<HandlerOrder> orders;
    for (const auto& declaration : graph.group_declarations) {
        for (const auto& earlier : declaration.after_groups) {
            for (const auto& later : members_of(declaration.group)) {
                for (const auto& first : members_of(earlier)) {
                    orders.emplace_back(first.identity, later.identity);
                }
            }
        }
    }
    return orders;
}

}  // namespace

void expand_group_orderings(ExecutionGraph& graph) {
    auto orders = group_reference_orders(graph);
    std::ranges::move(group_after_orders(graph), std::back_inserter(orders));
    std::vector<ScheduleEdge> expanded;
    for (const auto& [before, after] : orders) {
        const auto duplicate = std::ranges::any_of(expanded, [&](const ScheduleEdge& existing) {
            return existing.before == before && existing.after == after;
        });
        if (!duplicate) {
            expanded.push_back(ScheduleEdge{.before      = before,
                                            .after       = after,
                                            .kind        = ScheduleEdgeKind::ExplicitGroup,
                                            .orientation = ScheduleEdgeOrientation::Explicit});
        }
    }
    graph.schedule_edges.insert(graph.schedule_edges.end(), expanded.begin(), expanded.end());
}

void validate_lifecycle_trigger_traits(const ExecutionGraph& graph, ErrorReporter& errors) {
    std::unordered_set<SymbolId> projected;
    for (const auto& handler : graph.handlers) {
        projected.insert(handler.contract.projects.begin(), handler.contract.projects.end());
    }
    for (const auto& handler : graph.handlers) {
        const auto& trigger = handler.identity.trigger;
        if (trigger.is_lifecycle() && projected.contains(trigger.symbol)) {
            errors.error(handler.location,
                         "lifecycle triggers require a durable trait; '" + make_canonical_id(trigger.symbol) +
                             "' is projected");
        }
    }
}

bool phase_activates(const ExecutionGraph& graph, const PhasePlan& phase) {
    return phase.every_seconds.has_value() || phase.phase.local_name == "render" ||
           std::ranges::any_of(graph.handlers, [&](const HandlerNode& handler) {
               const auto& trigger = handler.identity.trigger;
               return trigger.kind == HandlerTriggerKind::Phase && trigger.symbol == phase.phase;
           });
}

std::vector<const PhasePlan*> phase_activation_order(const ExecutionGraph& graph) {
    std::vector<const PhasePlan*> remaining;
    remaining.reserve(graph.phases.size());
    for (const auto& phase : graph.phases) {
        remaining.push_back(&phase);
    }
    std::ranges::sort(remaining, [](const auto* left, const auto* right) {
        if (left->declaration_order.declaration_index != right->declaration_order.declaration_index) {
            return left->declaration_order.declaration_index < right->declaration_order.declaration_index;
        }
        return make_canonical_id(left->phase) < make_canonical_id(right->phase);
    });

    std::vector<const PhasePlan*> ordered;
    std::unordered_set<SymbolId> completed;
    while (!remaining.empty()) {
        const auto ready = std::ranges::find_if(remaining, [&](const auto* phase) {
            const bool completion_ready = std::ranges::all_of(
                phase->completion_dependencies, [&](const auto& dependency) { return completed.contains(dependency); });
            const bool source_ready = std::ranges::all_of(phase->source_dependencies, [&](const auto& dependency) {
                return dependency.kind != HandlerTriggerKind::Phase || completed.contains(dependency.symbol);
            });
            return completion_ready && source_ready;
        });
        if (ready == remaining.end()) {
            throw std::runtime_error("the phase activation graph has a cycle");
        }
        ordered.push_back(*ready);
        completed.insert((*ready)->phase);
        remaining.erase(ready);
    }
    return ordered;
}

}  // namespace cactus
