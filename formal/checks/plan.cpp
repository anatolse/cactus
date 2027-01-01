// Run from formal/.
#define CACTUS_TEST_SOURCE_DIR ".."
#include "frontend/commit_checks.hpp"
#include "frontend/delivery_cycles.hpp"
#include "frontend/execution_graph_scheduler.hpp"
#include "frontend/keep_inputs.hpp"
#include "frontend/native_result_ordering.hpp"
#include "frontend/single_traits.hpp"
#include "frontend/tree_walks.hpp"

#include "../../tests/linked_program.hpp"
#include "program_facts.hpp"

#include <iostream>
#include <map>
#include <ranges>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
using namespace cactus;
using namespace program_facts;

struct Group {
    std::vector<SymbolId> required;
    std::vector<std::pair<SymbolId, SymbolId>> orders;
    std::map<std::string, std::set<std::string>> unsupported;
};

using Groups = std::map<std::string, Group>;

// The linked handlers of one trigger, by rule.
using Members = std::map<std::string, const HandlerNode*>;

std::string pair_text(const std::pair<SymbolId, SymbolId>& pair) {
    return "[" + quoted(pair.first) + "," + quoted(pair.second) + "]";
}

template <typename Rule>
std::vector<ResolvedHandlerTrigger> triggers_of(const Rule& rule) {
    if constexpr (std::is_same_v<Rule, RuleNode>) {
        if (is_drawing_rule(rule)) {
            return {drawing_rule_trigger()};
        }
    }
    std::vector<ResolvedHandlerTrigger> triggers;
    for (const auto& handler : rule.handlers) {
        triggers.push_back(handler.resolved_trigger.value());
    }
    return triggers;
}

template <typename Rule>
void require(Groups& groups, const Rule& rule) {
    const auto& id       = rule.resolved_rule_id.value();
    const auto& ordering = rule.resolved_ordering;
    std::set<std::string> reasons;
    if constexpr (std::is_same_v<Rule, RuleNode>) {
        if (rule.keep.has_value()) {
            reasons.insert("keep rule");
        }
        if (is_drawing_rule(rule)) {
            reasons.insert("drawing rule");
        }
    } else {
        reasons.insert("external handler");
    }
    if (ordering.group.has_value() || !ordering.after_groups.empty() || !ordering.before_groups.empty()) {
        reasons.insert("rule group");
    }
    if (std::ranges::any_of(rule.handlers, [](const auto& handler) { return !handler.after_handlers.empty(); })) {
        reasons.insert("handler-level after:");
    }
    for (const auto& trigger : triggers_of(rule)) {
        auto& group = groups[trigger.debug_string()];
        group.required.push_back(id);
        group.unsupported[make_canonical_id(id)] = reasons;
    }
}

// Runs after every handler is known: a named rule without this trigger gives no ordering.
template <typename Rule>
void order(Groups& groups, const Rule& rule) {
    const auto& id = rule.resolved_rule_id.value();
    for (const auto& trigger : triggers_of(rule)) {
        auto& group = groups.at(trigger.debug_string());
        for (const auto& earlier : rule.resolved_after_rule_ids) {
            if (std::ranges::contains(group.required, earlier)) {
                group.orders.emplace_back(earlier, id);
            }
        }
        for (const auto& later : rule.resolved_ordering.before_rules) {
            if (std::ranges::contains(group.required, later)) {
                group.orders.emplace_back(id, later);
            }
        }
    }
}

bool deferred_sum(const ResolvedField& field) {
    return field.clamp.has_value() || field.type.kind == TypeKind::Float || field.type.kind == TypeKind::Vec2 ||
           field.type.kind == TypeKind::Vec3;
}

struct Access {
    std::map<std::string, std::string> kinds;
    std::set<std::string> deferred;
    std::set<std::string> unsupported;
};

// What the commands need to know about the traits and templates of the program.
struct CommandFacts {
    CommitChecks checks;
    TemplateTraitLookup templates;
    std::vector<SymbolId> single;

    explicit CommandFacts(const DecoratedProgram& program)
        : checks(find_commit_checks(program))
        , templates(template_trait_lookup(program.persistence))
        , single(single_trait_ids(program)) {}

    [[nodiscard]] bool unknown_template(const InferredHandlerCommand& command) const {
        return command.kind == HandlerCommandKind::Spawn &&
               (!command.target.has_value() || !templates.contains(*command.target));
    }

    // Why the model has no law for the command; empty if it has one.
    [[nodiscard]] std::string outside_model(const InferredHandlerCommand& command) const {
        if (command.kind == HandlerCommandKind::Destroy) {
            return {};
        }
        if (unknown_template(command)) {
            return "an unknown template";
        }
        const auto& target = command.target.value();
        if (target.kind == SymbolKind::Relation) {
            return "relation rows";
        }
        if (!checks.containers_of(command).empty()) {
            return "a range check";
        }
        const auto gives = [&](const SymbolId& trait) { return std::ranges::contains(single, trait); };
        const bool adds  = command.kind == HandlerCommandKind::Add && gives(target);
        const bool makes =
            command.kind == HandlerCommandKind::Spawn && std::ranges::any_of(templates.at(target), gives);
        return adds || makes ? "a single trait" : "";
    }

    [[nodiscard]] std::string kind(const InferredHandlerCommand& command) const {
        const bool link = checks.links.has_value() && command.target == checks.links->trait;
        if (link && command.kind == HandlerCommandKind::Add) {
            return "attach";
        }
        if (link && command.kind == HandlerCommandKind::Remove) {
            return "detach";
        }
        if (command.kind == HandlerCommandKind::Spawn && checks.links.has_value() && checks.links->attaches(command)) {
            return "spawn attached";
        }
        return std::string(handler_command_kind_name(command.kind));
    }
};

std::set<std::string> assigned_fields(const DecoratedProgram& program, const InferredHandlerCommand& command) {
    if (!command.patched.has_value() || command.target.value().kind != SymbolKind::Trait) {
        return {};
    }
    return covered_fields(*find_program_trait(program, make_canonical_id(*command.target)), *command.patched);
}

// The entity, if every command of the entry acts on one named entity.
std::string only_entity(const InferredHandlerCommand& command) {
    if (command.entities.size() != 1 || command.entities.front().kind != EntityTargetKind::Named) {
        return "null";
    }
    return quoted(command.entities.front().symbol.value());
}

std::string entry_json(const DecoratedProgram& program,
                       const CommandFacts& facts,
                       const InferredHandlerCommand& command) {
    return "{\"kind\":" + quoted(facts.kind(command)) +
           ",\"target\":" + (command.target.has_value() ? quoted(*command.target) : quoted(std::string())) +
           ",\"fields\":" + names(assigned_fields(program, command)) + ",\"only\":" + only_entity(command) +
           ",\"outside\":" + quoted(facts.outside_model(command)) + "}";
}

// The handlers of `on added` that a new entity can start. An override can choose another variant of a state.
std::set<std::string> template_traits(const ExecutionGraph& graph, const std::vector<SymbolId>& carried) {
    std::set<std::string> traits;
    for (const auto& trait : carried) {
        traits.insert(make_canonical_id(trait));
        for (const auto& handler : graph.handlers) {
            const auto& trigger = handler.identity.trigger;
            if (trigger.is_lifecycle() && same_state(trigger.symbol, trait)) {
                traits.insert(make_canonical_id(trigger.symbol));
            }
        }
    }
    return traits;
}

Access access_of(const DecoratedProgram& program, const CommandFacts& facts, const HandlerContract& contract) {
    Access access;
    if (std::ranges::any_of(contract.commands, [&](const auto& command) { return facts.unknown_template(command); })) {
        access.unsupported.insert("an unknown template");
    }
    const auto unless_empty = [&](const auto& part, const char* reason) {
        if (!part.empty()) {
            access.unsupported.insert(reason);
        }
    };
    unless_empty(contract.effects, "effects");
    unless_empty(contract.effect_acts, "effects");
    unless_empty(contract.projects, "projections");
    unless_empty(contract.native_spawns, "native spawns");
    unless_empty(contract.storage_writes, "storage writes");
    unless_empty(contract.lost_markers, "lost links");
    const auto add = [&](const std::unordered_set<SymbolId>& traits, const auto& fields, const auto& kind) {
        for (const auto& trait : traits) {
            const auto name    = make_canonical_id(trait);
            const auto* record = find_program_trait(program, name);
            if (trait.kind != SymbolKind::Trait) {
                access.unsupported.insert("relation access");
            } else if (record == nullptr || record->canonical_id != name) {
                access.unsupported.insert("unknown fields of " + name);
            } else {
                const auto& touched = field_access(fields, trait);
                for (const auto& field : record->fields) {
                    if (touched.covers(field.name)) {
                        const auto key    = name + "." + field.name;
                        access.kinds[key] = kind(trait, field.name);
                        if (deferred_sum(field)) {
                            access.deferred.insert(key);
                        }
                    }
                }
                const auto known = [&](const std::string& field) {
                    return find_field(record->fields, field) != nullptr;
                };
                if (!touched.all && !std::ranges::all_of(touched.fields, known)) {
                    access.unsupported.insert("unknown fields of " + name);
                }
            }
        }
    };
    add(contract.reads, contract.read_fields, [](const auto&, const auto&) { return std::string("read"); });
    add(contract.writes, contract.write_fields, [&](const auto& trait, const auto& field) {
        return write_kind_name(write_kind(contract, trait, field));
    });
    return access;
}

// One line for each handler of the source or of the linked program. One without a contract stays visible.
std::string handler_json(const DecoratedProgram& program,
                         const CommandFacts& facts,
                         const std::string& trigger,
                         const std::string& rule,
                         const HandlerNode* handler,
                         std::set<std::string> unsupported) {
    std::string text = "{\"rule\":" + quoted(rule) + ",\"trigger\":" + quoted(trigger);
    if (handler == nullptr) {
        return text + ",\"contract\":null,\"unsupported\":" + names(unsupported) + "}";
    }
    const auto& contract = handler->contract;
    const auto access    = access_of(program, facts, contract);
    unsupported.insert(access.unsupported.begin(), access.unsupported.end());
    if (tree_walk_of(program.execution_graph, handler->identity) != nullptr) {
        unsupported.insert("a tree walk");
    }
    const auto field = [](const auto& item) { return "[" + quoted(item.first) + "," + quoted(item.second) + "]"; };
    std::set<std::string> emits;
    std::ranges::transform(contract.emits, std::inserter(emits, emits.end()), [](const SymbolId& event) {
        return make_canonical_id(event);
    });
    return text + ",\"unsupported\":" + names(unsupported) +
           ",\"contract\":{\"fields\":" + json_list(access.kinds, field) + ",\"deferred\":" + names(access.deferred) +
           ",\"entries\":" +
           json_list(contract.commands, [&](const auto& command) { return entry_json(program, facts, command); }) +
           ",\"emits\":" + names(emits) + "}}";
}

std::string group_json(const DecoratedProgram& program,
                       const std::string& trigger,
                       const Group& group,
                       const Members& handlers) {
    const auto& graph  = program.execution_graph;
    const auto members = handlers | std::views::values;
    std::vector<std::pair<SymbolId, SymbolId>> disjoint;
    for (auto left = members.begin(); left != members.end(); ++left) {
        for (auto right = std::next(left); right != members.end(); ++right) {
            if (proven_disjoint_domains(program.reachability, (*left)->contract, (*right)->contract)) {
                disjoint.emplace_back((*left)->identity.rule, (*right)->identity.rule);
            }
        }
    }
    std::vector<SymbolId> planned;
    for (const auto& handler : graph.stable_topological_order) {
        if (handler.trigger.debug_string() == trigger) {
            planned.push_back(handler.rule);
        }
    }
    std::vector<std::pair<SymbolId, SymbolId>> edges;
    for (const auto& edge : graph.schedule_edges) {
        if (edge.before.trigger.debug_string() == trigger && edge.after.trigger.debug_string() == trigger) {
            edges.emplace_back(edge.before.rule, edge.after.rule);
        }
    }
    return "{\"trigger\":" + quoted(trigger) + ",\n \"required\":" + names(group.required) +
           ",\n \"orders\":" + json_list(group.orders, pair_text) +
           ",\n \"disjoint\":" + json_list(disjoint, pair_text) + ",\n \"order\":" + names(planned) +
           ",\n \"edges\":" + json_list(edges, pair_text) + "}";
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "Pass a build directory, a program and its module directories\n";
        return 1;
    }
    cactus_test::ProgramPipeline pipeline(argv[1]);
    const auto linked = pipeline.link(argv[2], std::vector<std::filesystem::path>(argv + 3, argv + argc));
    if (linked.has_errors() || !linked.program.has_value()) {
        std::cerr << linked.describe();
        return 1;
    }
    Groups groups;
    each_rule(*linked.ast, [&](const auto& rule) { require(groups, rule); });
    each_rule(*linked.ast, [&](const auto& rule) { order(groups, rule); });
    // A planned trigger that the source never names must still reach the check.
    for (const auto& handler : linked.program->execution_graph.stable_topological_order) {
        groups.try_emplace(handler.trigger.debug_string());
    }
    const auto& program = *linked.program;
    const CommandFacts facts(program);
    std::map<std::string, Members> members;
    for (const auto& handler : program.execution_graph.handlers) {
        const auto trigger = handler.identity.trigger.debug_string();
        const auto rule    = make_canonical_id(handler.identity.rule);
        members[trigger].emplace(rule, &handler);
        groups[trigger].unsupported.try_emplace(rule);
    }
    std::vector<std::string> handlers;
    for (const auto& [trigger, group] : groups) {
        const auto& linked_here = members[trigger];
        for (const auto& [rule, reasons] : group.unsupported) {
            const auto found = linked_here.find(rule);
            const auto* node = found == linked_here.end() ? nullptr : found->second;
            handlers.push_back("\n" + handler_json(program, facts, trigger, rule, node, reasons));
        }
    }
    const auto text = [](const std::string& item) { return item; };
    std::cout << "{\"handlers\":" << json_list(handlers, text) << ",\n\"templates\":"
              << json_list(facts.templates,
                           [&](const auto& item) {
                               return "[" + quoted(item.first) + "," +
                                      names(template_traits(program.execution_graph, item.second)) + "]";
                           })
              << ",\n\"native\":"
              << json_list(native_consumers(), [](const auto& item) { return quoted(std::string(item.event)); })
              << ",\n\"groups\":"
              << json_list(groups,
                           [&](const auto& item) {
                               return "\n" + group_json(program, item.first, item.second, members[item.first]);
                           })
              << "}\n";
}
