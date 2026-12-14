#include "frontend/field_folds.hpp"

#include "common/joined.hpp"

#include <algorithm>
#include <map>
#include <numeric>
#include <optional>
#include <ranges>
#include <span>
#include <utility>

namespace cactus {

namespace {

using FieldKey = std::pair<std::string, std::string>;

std::string spelling(const TraitFieldRef& ref) {
    return field_spelling(ref.trait, ref.field);
}

// The entities a pass touches: those with every `required` trait and no `excluded` one.
struct Domain {
    std::span<const SymbolId> required;
    std::span<const SymbolId> excluded;
};

// A phase handler with what it reads and the `var` fields it writes. A delta or full pass writes
// only its target domain, and a delta pass reads only its row domains; otherwise both are unknown.
struct PhaseHandler {
    const HandlerNode* node = nullptr;
    KeepInputs inputs;
    std::vector<TraitFieldRef> writes;
    std::optional<Domain> target;
    std::vector<Domain> rows;
    bool candidate = false;  // delta or full, outside parallel levels
};

// Some reachable entity may lie in both domains. A domain no reachable entity matches proves nothing.
bool may_share(const ReachabilityFacts& facts, const Domain& left, const Domain& right) {
    const auto matches = [&](const Domain& domain) {
        return std::ranges::any_of(facts.trait_sets, [&](const ReachableTraitSet& set) {
            return facts.may_match(set, domain.required, domain.excluded);
        });
    };
    if (!facts.derived || !matches(left) || !matches(right)) {
        return true;
    }
    return std::ranges::any_of(facts.trait_sets, [&](const ReachableTraitSet& set) {
        return facts.may_match(set, left.required, left.excluded) && facts.may_match(set, right.required, right.excluded);
    });
}

// Writes of `writer` may land on an entity `member` writes.
bool targets_may_share(const ReachabilityFacts& facts, const PhaseHandler& writer, const PhaseHandler& member) {
    return !writer.target.has_value() || !member.target.has_value() ||
           may_share(facts, *writer.target, *member.target);
}

// Reads of `reader` may see an entity `member` writes.
bool reads_may_share(const ReachabilityFacts& facts, const PhaseHandler& reader, const PhaseHandler& member) {
    return reader.rows.empty() || !member.target.has_value() ||
           std::ranges::any_of(reader.rows, [&](const Domain& row) { return may_share(facts, row, *member.target); });
}

bool lists(const std::vector<TraitFieldRef>& fields, const FieldKey& key) {
    return std::ranges::any_of(fields, [&](const TraitFieldRef& ref) { return keep_field_key(ref) == key; });
}

std::string rule_name(const PhaseHandler& handler) {
    return handler.node->identity.rule.local_name;
}

// Which handlers of one phase run before which, through its schedule edges.
class PhaseOrder {
public:
    PhaseOrder(const std::vector<PhaseHandler>& handlers, const ExecutionGraph& graph) : reach_(handlers.size()) {
        std::unordered_map<HandlerIdentity, std::size_t, HandlerIdentityHash> index;
        for (std::size_t at = 0; at < handlers.size(); ++at) {
            index.emplace(handlers[at].node->identity, at);
        }
        std::vector<std::vector<std::size_t>> next(handlers.size());
        for (const auto& edge : graph.schedule_edges) {
            const auto before = index.find(edge.before);
            const auto after  = index.find(edge.after);
            if (before != index.end() && after != index.end()) {
                next[before->second].push_back(after->second);
            }
        }
        for (std::size_t from = 0; from < handlers.size(); ++from) {
            auto& seen = reach_[from];
            seen.assign(handlers.size(), false);
            std::vector<std::size_t> stack = next[from];
            while (!stack.empty()) {
                const auto at = stack.back();
                stack.pop_back();
                if (seen[at]) {
                    continue;
                }
                seen[at] = true;
                std::ranges::copy(next[at], std::back_inserter(stack));
            }
        }
    }

    [[nodiscard]] bool before(std::size_t first, std::size_t second) const { return reach_[first][second]; }

private:
    std::vector<std::vector<bool>> reach_;
};

class UnionFind {
public:
    explicit UnionFind(std::size_t size) : parent_(size) { std::ranges::iota(parent_, std::size_t{0}); }

    std::size_t root(std::size_t at) {
        while (parent_[at] != at) {
            parent_[at] = parent_[parent_[at]];
            at          = parent_[at];
        }
        return at;
    }

    void join(std::size_t left, std::size_t right) { parent_[root(left)] = root(right); }

private:
    std::vector<std::size_t> parent_;
};

struct FoldCandidate {
    std::vector<std::size_t> members;
    std::vector<std::pair<FieldKey, TraitFieldRef>> fields;  // sorted by key, unique

    void add(const TraitFieldRef& write) {
        auto key      = keep_field_key(write);
        const auto at = std::ranges::lower_bound(fields, key, {}, &std::pair<FieldKey, TraitFieldRef>::first);
        if (at == fields.end() || key < at->first) {
            fields.emplace(at, std::move(key), write);
        }
    }

    [[nodiscard]] bool contains(const FieldKey& key) const {
        return std::ranges::binary_search(fields, key, {}, &std::pair<FieldKey, TraitFieldRef>::first);
    }
};

// A member that reads a fold field it does not write sees a value between two steps. A delta or
// full member's read of a field it writes is its own join step.
std::optional<std::string> member_read_cut(const std::vector<PhaseHandler>& handlers, const FoldCandidate& fold) {
    for (const auto member : fold.members) {
        const auto& handler = handlers[member];
        for (const auto& read : handler.inputs.fields) {
            if (fold.contains(keep_field_key(read)) && !lists(handler.writes, keep_field_key(read))) {
                return "`" + rule_name(handler) + "` reads `" + spelling(read) + "`, which the fold writes";
            }
        }
    }
    return std::nullopt;
}

class OutsiderCheck {
public:
    OutsiderCheck(const std::vector<PhaseHandler>& handlers,
                  const PhaseOrder& order,
                  const FoldCandidate& fold,
                  const ReachabilityFacts& facts)
        : handlers_(handlers), order_(&order), fold_(&fold), facts_(&facts) {}

    // The first condition handler `other`, outside the fold, breaks.
    [[nodiscard]] std::optional<std::string> cut(std::size_t other) const {
        const auto& handler = handlers_[other];
        const bool before   = before_all(other);
        const bool between  = !before && !after_all(other);
        if (const auto write = std::ranges::find_if(handler.writes, [&](const TraitFieldRef& ref) {
                return between && in_fold(ref) && writes_on_fold(other, ref);
            });
            write != handler.writes.end()) {
            return "`" + rule_name(handler) + "` writes `" + spelling(*write) + "` between the fold's writers";
        }
        if (const auto read = std::ranges::find_if(handler.inputs.fields,
                                                   [&](const TraitFieldRef& ref) { return read_between(ref, other); });
            read != handler.inputs.fields.end()) {
            return "`" + rule_name(handler) + "` reads `" + spelling(*read) + "` between two of its writers";
        }
        return before ? std::nullopt : input_cut(other);
    }

private:
    [[nodiscard]] bool in_fold(const TraitFieldRef& ref) const { return fold_->contains(keep_field_key(ref)); }

    // `other`'s write of `field` may land on an entity a member writes it on.
    [[nodiscard]] bool writes_on_fold(std::size_t other, const TraitFieldRef& field) const {
        return std::ranges::any_of(fold_->members, [&](std::size_t member) {
            return lists(handlers_[member].writes, keep_field_key(field)) &&
                   targets_may_share(*facts_, handlers_[other], handlers_[member]);
        });
    }

    [[nodiscard]] bool before_all(std::size_t other) const {
        return std::ranges::all_of(fold_->members, [&](std::size_t member) { return order_->before(other, member); });
    }

    [[nodiscard]] bool after_all(std::size_t other) const {
        return std::ranges::all_of(fold_->members, [&](std::size_t member) { return order_->before(member, other); });
    }

    // `other` reads a fold field after one of its writers and before another.
    [[nodiscard]] bool read_between(const TraitFieldRef& read, std::size_t other) const {
        if (!in_fold(read)) {
            return false;
        }
        const auto writer = [&](std::size_t member) {
            return lists(handlers_[member].writes, keep_field_key(read)) &&
                   reads_may_share(*facts_, handlers_[other], handlers_[member]);
        };
        const auto after_one = std::ranges::any_of(
            fold_->members, [&](std::size_t member) { return writer(member) && order_->before(member, other); });
        const auto before_one = std::ranges::any_of(
            fold_->members, [&](std::size_t member) { return writer(member) && order_->before(other, member); });
        return after_one && before_one;
    }

    // `other` writes an input of a later member after the fold computed what changed.
    [[nodiscard]] std::optional<std::string> input_cut(std::size_t other) const {
        const auto& handler = handlers_[other];
        for (const auto member : fold_->members) {
            if (!order_->before(other, member)) {
                continue;
            }
            const auto& reader = handlers_[member];
            const auto input   = std::ranges::find_if(handler.writes, [&](const TraitFieldRef& write) {
                return lists(reader.inputs.fields, keep_field_key(write)) && !lists(reader.writes, keep_field_key(write));
            });
            if (input != handler.writes.end() && reads_may_share(*facts_, reader, handler)) {
                return "`" + rule_name(handler) + "` writes `" + spelling(*input) + "`, which `" + rule_name(reader) +
                       "` reads, after the fold starts";
            }
        }
        return std::nullopt;
    }

    std::span<const PhaseHandler> handlers_;
    const PhaseOrder* order_;
    const FoldCandidate* fold_;
    const ReachabilityFacts* facts_;
};

// The first condition that keeps the candidate from running as one fold, if any.
std::optional<std::string> fold_cut(const std::vector<PhaseHandler>& handlers,
                                    const PhaseOrder& order,
                                    const FoldCandidate& fold,
                                    const ReachabilityFacts& facts) {
    if (auto cut = member_read_cut(handlers, fold)) {
        return cut;
    }
    const OutsiderCheck outsiders(handlers, order, fold, facts);
    for (std::size_t other = 0; other < handlers.size(); ++other) {
        if (std::ranges::contains(fold.members, other)) {
            continue;
        }
        if (auto cut = outsiders.cut(other)) {
            return cut;
        }
    }
    return std::nullopt;
}

// A delta or full pass whose rows each write one entity the fold can name: its row, or its written binding.
bool names_target(const RuleNode& rule, const HandlerEvaluation& level) {
    if (level.level == HandlerLevel::EveryActivation || rule.rows.has_value() || rule.cells.has_value() ||
        rule.reduce.has_value() || rule.repeat.has_value()) {
        return false;
    }
    return !rule.pairs.has_value() || level.written_binding.has_value();
}

void add_domains(PhaseHandler& handler, const HandlerContract& contract, const HandlerEvaluation& level) {
    std::vector<Domain> rows;
    if (contract.domain_kind == HandlerDomainKind::Unary) {
        rows.push_back(Domain{.required = contract.selection, .excluded = contract.exclusion});
    }
    for (const auto& binding : contract.pair_bindings) {
        rows.push_back(Domain{.required = binding.required_traits, .excluded = binding.excluded_traits});
    }
    const auto target = contract.domain_kind == HandlerDomainKind::Unary ? std::optional<std::size_t>{0}
                                                                          : level.written_binding;
    if (target.has_value() && *target < rows.size()) {
        handler.target = rows[*target];
    }
    if (level.level == HandlerLevel::Delta) {
        handler.rows = std::move(rows);
    }
}

// The handlers `phase` activates, in the stable topological order.
std::vector<PhaseHandler> phase_handlers(const DecoratedProgram& program,
                                         const ResolvedHandlerTrigger& phase,
                                         const TraitLookup& find_trait,
                                         const HandlerLookups& lookups,
                                         const std::unordered_map<SymbolId, const RuleNode*>& rules) {
    std::unordered_map<HandlerIdentity, const HandlerNode*, HandlerIdentityHash> nodes;
    for (const auto& handler : program.execution_graph.handlers) {
        if (handler.identity.trigger == phase) {
            nodes.emplace(handler.identity, &handler);
        }
    }
    std::vector<PhaseHandler> found;
    for (const auto& identity : program.execution_graph.stable_topological_order) {
        const auto node = nodes.find(identity);
        if (node == nodes.end()) {
            continue;
        }
        const auto& handler = *node->second;
        const auto rule     = rules.find(identity.rule);
        const auto level =
            classify_phase_handler(handler, rule == rules.end() ? nullptr : rule->second, lookups);
        const bool parallel =
            program.parallel_handlers.has_value() && program.parallel_handlers->level_of(identity) != nullptr;
        auto& added = found.emplace_back(PhaseHandler{
            .node      = &handler,
            .inputs    = keep_inputs(handler.contract, find_trait, lookups.find_relation),
            .writes    = written_fields(handler.contract, find_trait),
            .candidate = level.has_value() && !parallel && names_target(*rule->second, *level)});
        if (level.has_value()) {
            add_domains(added, handler.contract, *level);
        }
    }
    return found;
}

// Candidates that write one field on entities they may share, transitively; each group of two or more.
std::vector<FoldCandidate> fold_candidates(const std::vector<PhaseHandler>& handlers, const ReachabilityFacts& facts) {
    std::map<FieldKey, std::vector<std::size_t>> writers;
    UnionFind components(handlers.size());
    for (std::size_t at = 0; at < handlers.size(); ++at) {
        if (!handlers[at].candidate) {
            continue;
        }
        for (const auto& write : handlers[at].writes) {
            auto& earlier = writers[keep_field_key(write)];
            for (const auto other : earlier) {
                if (targets_may_share(facts, handlers[at], handlers[other])) {
                    components.join(at, other);
                }
            }
            earlier.push_back(at);
        }
    }
    std::map<std::size_t, FoldCandidate> by_root;
    for (std::size_t at = 0; at < handlers.size(); ++at) {
        if (!handlers[at].candidate || handlers[at].writes.empty()) {
            continue;
        }
        auto& fold = by_root[components.root(at)];
        fold.members.push_back(at);
        for (const auto& write : handlers[at].writes) {
            fold.add(write);
        }
    }
    std::vector<FoldCandidate> found;
    for (auto& [root, fold] : by_root) {
        if (fold.members.size() > 1) {
            found.push_back(std::move(fold));
        }
    }
    return found;
}

void add_phase_folds(FieldFolds& result, const std::vector<PhaseHandler>& handlers, const DecoratedProgram& program) {
    const auto candidates = fold_candidates(handlers, program.reachability);
    if (candidates.empty()) {
        return;
    }
    const PhaseOrder order(handlers, program.execution_graph);
    for (const auto& candidate : candidates) {
        FieldFold fold;
        std::ranges::copy(candidate.fields | std::views::values, std::back_inserter(fold.fields));
        for (const auto member : candidate.members) {
            fold.members.push_back(handlers[member].node->identity);
            auto& written = fold.member_fields.emplace_back();
            for (std::size_t field = 0; field < fold.fields.size(); ++field) {
                if (lists(handlers[member].writes, keep_field_key(fold.fields[field]))) {
                    written.push_back(field);
                }
            }
        }
        if (const auto cut = fold_cut(handlers, order, candidate, program.reachability)) {
            for (const auto& member : fold.members) {
                result.left_out.emplace(member, *cut);
            }
            continue;
        }
        for (const auto& member : fold.members) {
            result.fold_of.emplace(member, result.folds.size());
        }
        result.folds.push_back(std::move(fold));
    }
}

}  // namespace

const FieldFold* FieldFolds::find(const HandlerIdentity& handler) const {
    const auto found = fold_of.find(handler);
    return found == fold_of.end() ? nullptr : &folds[found->second];
}

FieldFolds field_folds(const DecoratedProgram& program, const TraitLookup& find_trait, const HandlerLookups& lookups) {
    FieldFolds result;
    const auto rules = rules_by_id(program.ast);
    std::vector<ResolvedHandlerTrigger> phases;
    for (const auto& handler : program.execution_graph.handlers) {
        const auto& trigger = handler.identity.trigger;
        if (trigger.kind == HandlerTriggerKind::Phase && !std::ranges::contains(phases, trigger)) {
            phases.push_back(trigger);
        }
    }
    for (const auto& phase : phases) {
        add_phase_folds(result, phase_handlers(program, phase, find_trait, lookups, rules), program);
    }
    return result;
}

std::string fold_fields_spelling(const FieldFold& fold) {
    std::vector<std::string> names;
    std::ranges::transform(fold.fields, std::back_inserter(names), spelling);
    return joined(names, ", ");
}

}  // namespace cactus
