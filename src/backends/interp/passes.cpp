#include "backends/interp/evaluator.hpp"

#include "common/numeric.hpp"

#include <algorithm>
#include <map>
#include <numeric>
#include <ranges>
#include <set>
#include <stdexcept>

namespace cactus::interp {

namespace {

std::vector<const ExprNode*> all_predicates(const auto& clause) {
    std::vector<const ExprNode*> predicates;
    if (clause.has_value()) {
        for (const auto& predicate : clause->predicates) {
            predicates.push_back(predicate.get());
        }
    }
    return predicates;
}

// The `where:` predicates that filter rows; with `reduce per X:`, those that filter groups are left out.
std::vector<const ExprNode*> where_predicates(const RuleNode& rule, bool groups) {
    std::vector<const ExprNode*> predicates;
    if (!rule.where_clause.has_value()) {
        return predicates;
    }
    const auto* grouped = rule.reduce.has_value() ? &rule.reduce->group_predicates : nullptr;
    for (std::size_t index = 0; index < rule.where_clause->predicates.size(); ++index) {
        const bool group = grouped != nullptr && std::ranges::contains(*grouped, index);
        if (group == groups) {
            predicates.push_back(rule.where_clause->predicates[index].get());
        }
    }
    return predicates;
}

float float_of(const Value& value) {
    return value.is<int>() ? static_cast<float>(value.as<int>()) : value.as<float>();
}

// R2c: the total sort-key order of `dsl-rule-order-by`, as -1, 0 or 1.
int key_order(const Value& lhs, const Value& rhs, bool descending) {
    if (lhs.is<float>() || rhs.is<float>()) {
        return num::key_order(float_of(lhs), float_of(rhs), descending);
    }
    if (lhs.is<int>()) {
        return num::key_order(lhs.as<int>(), rhs.as<int>(), descending);
    }
    if (lhs.is<bool>()) {
        return num::key_order(static_cast<int>(lhs.as<bool>()), static_cast<int>(rhs.as<bool>()), descending);
    }
    if (lhs.is<Duration>()) {
        return num::key_order(lhs.as<Duration>().units, rhs.as<Duration>().units, descending);
    }
    if (lhs.is<EnumValue>()) {
        return num::key_order(lhs.as<EnumValue>().index, rhs.as<EnumValue>().index, descending);
    }
    throw std::runtime_error("a sort key of a type with no order");
}

void bind(Frame& frame, const PairBindingNode& binding, std::uint64_t entity) {
    frame.bindings.insert_or_assign(binding.name, entity);
    for (const auto& entry : binding.traits) {
        if (entry.alias.has_value()) {
            frame.bindings.insert_or_assign(*entry.alias, entity);
        }
    }
}

void bind(Frame& frame, const PairBindingNode& binding, const BindingValue& value) {
    if (value.row.has_value()) {
        frame.locals.insert_or_assign(binding.name, *value.row);
        return;
    }
    bind(frame, binding, value.entity);
}

std::uint64_t endpoint_of(const Frame& frame, const std::string& row_name, bool from) {
    const auto& row = *frame.locals.at(row_name).as<std::shared_ptr<const StructValue>>();
    return struct_field(row, from ? "from" : "to")->as<EntityValue>().issue;
}

std::uint64_t recipient_of(const Occurrence* occurrence) {
    return occurrence == nullptr || occurrence->is_lifecycle() ? 0 : occurrence->recipient;
}

template <typename Sum>
Value sum_of(const std::vector<Value>& inputs, const auto& as) {
    Sum sum;
    for (const auto& input : inputs) {
        sum.add(as(input));
    }
    return Value{sum.value()};
}

template <typename T>
Value product_of(const std::vector<Value>& inputs, const auto& as) {
    runtime::reduce::Product<T> product;
    for (const auto& input : inputs) {
        product.add(as(input));
    }
    return Value{product.value()};
}

template <typename T>
Value extreme_of(const std::vector<Value>& inputs, bool least, const auto& as) {
    T acc = as(inputs.front());
    for (const auto& input : inputs | std::views::drop(1)) {
        acc = least ? runtime::reduce::min(acc, as(input)) : runtime::reduce::max(acc, as(input));
    }
    return Value{acc};
}

bool improves(const Value& key, const Value& best, bool seen) {
    if (key.is<float>() || key.is<int>() != best.is<int>()) {
        return runtime::reduce::improves(float_of(key), seen ? float_of(best) : 0.0F, seen);
    }
    if (key.is<Duration>()) {
        return runtime::reduce::improves(key.as<Duration>(), seen ? best.as<Duration>() : Duration{}, seen);
    }
    return runtime::reduce::improves(key.as<int>(), seen ? best.as<int>() : 0, seen);
}

}  // namespace

// ── R2: a pass ──────────────────────────────────────────────────────────────

void Machine::run_pass(const HandlerEntry& handler, const Occurrence* occurrence) {
    if (handler.step.has_value()) {
        run_step(*handler.step);
        return;
    }
    if (!named_requirements_hold(handler)) {
        return;
    }
    producer_         = &handler;
    const auto& rule  = *handler.rule;
    const auto passes = rule.repeat.has_value() ? rule.repeat->passes : 1;
    for (int pass = 0; pass < passes; ++pass) {
        run_once(handler, occurrence);
    }
    producer_ = nullptr;
}

void Machine::run_walk(const std::vector<const HandlerEntry*>& rules, const Occurrence* occurrence) {
    std::map<std::size_t, std::set<std::uint64_t>> levels;
    for (const auto entity : world_.live_entities()) {
        std::size_t depth = 0;
        for (auto above = parent_of(entity); above.has_value(); above = parent_of(*above)) {
            ++depth;
        }
        levels[depth].insert(entity);
    }
    const auto run_level = [&](const std::set<std::uint64_t>& targets) {
        level_ = &targets;
        for (const auto* rule : rules) {
            const auto& contract = rule->graph->contract;
            level_binding_       = contract.pair_bindings.at(contract.tree_access.value().target.value()).name;
            run_pass(*rule, occurrence);
        }
    };
    if (rules.front()->walk->parents_first) {
        std::ranges::for_each(levels | std::views::values, run_level);
    } else {
        std::ranges::for_each(levels | std::views::reverse | std::views::values, run_level);
    }
    level_ = nullptr;
    level_binding_.clear();
}

// Destroy and remove wait for the commit, so a requirement that holds here holds for the whole pass.
bool Machine::named_requirements_hold(const HandlerEntry& handler) const {
    return std::ranges::all_of(handler.graph->contract.named_requirements, [&](const NamedRequirement& requirement) {
        const auto entity = named_entity(requirement.entity);
        const auto* trait = index_.trait(requirement.trait);
        return world_.is_live(entity) && trait != nullptr && world_.has(entity, trait->index);
    });
}

void Machine::run_once(const HandlerEntry& handler, const Occurrence* occurrence) {
    derived_.clear();
    const auto& rule = *handler.rule;
    Frame gate{.handler = &handler, .occurrence = occurrence};
    if (!holds(gate, all_predicates(rule.when_clause))) {
        return;
    }
    const bool reduced = rule.reduce.has_value();
    const auto where   = where_predicates(rule, false);
    auto rows          = candidates(handler, occurrence, !reduced);
    if (rule.keep.has_value()) {
        keep_run(handler, occurrence, std::move(rows));
        return;
    }
    if (!reduced && !rule.limit.has_value()) {
        sort_rows(rows, rule.order_by);
        for (auto& row : rows) {
            if (holds(row, where)) {
                run_body(row, handler.body->body);
            }
        }
        return;
    }
    std::vector<Frame> kept;
    for (auto& row : rows) {
        if (holds(row, where)) {
            kept.push_back(std::move(row));
        }
    }
    if (reduced) {
        kept = fold(handler, occurrence, kept);
    }
    sort_rows(kept, rule.order_by);
    if (rule.limit.has_value()) {
        kept = select(std::move(kept), *rule.limit, rule);
    }
    for (auto& row : kept) {
        run_body(row, handler.body->body);
    }
}

bool Machine::holds(Frame& frame, const std::vector<const ExprNode*>& predicates) {
    return std::ranges::all_of(predicates, [&](const ExprNode* predicate) { return evaluate(frame, *predicate).as<bool>(); });
}

// ── R2 step 2: candidates ───────────────────────────────────────────────────

std::vector<Frame> Machine::candidates(const HandlerEntry& handler, const Occurrence* occurrence, bool targeted) {
    const auto& rule = *handler.rule;
    std::vector<Frame> rows;
    if (rule.rows.has_value()) {
        if (targeted && recipient_of(occurrence) != 0) {
            return rows;
        }
        const auto& relation = *index_.relation(rule.rows->relation);
        for (const auto& row : rows_of(relation)) {
            Frame frame{.handler = &handler, .occurrence = occurrence};
            frame.locals.insert_or_assign(rule.rows->alias, row_value(relation, row));
            rows.push_back(std::move(frame));
        }
        return rows;
    }
    if (!rule.pairs.has_value()) {
        for (const auto entity : unary_rows(rule, occurrence, targeted)) {
            rows.push_back(Frame{.handler = &handler, .row = entity, .occurrence = occurrence});
            if (occurrence != nullptr && occurrence->is_lifecycle() && handler.body->alias.has_value()) {
                rows.back().trait_params.emplace(
                    *handler.body->alias,
                    TraitArgument{.entity   = entity,
                                  .trait    = index_.trait(occurrence->symbol)->index,
                                  .snapshot = occurrence->snapshot.has_value() ? &*occurrence->snapshot : nullptr});
            }
        }
        return rows;
    }
    const auto& left      = rule.pairs->bindings.at(0);
    const auto& right     = rule.pairs->bindings.at(1);
    const auto recipient  = targeted ? recipient_of(occurrence) : 0;
    const auto left_side  = binding_values(left);
    const auto right_side = binding_values(right);
    for (const auto& a : left_side) {
        for (const auto& b : right_side) {
            if (recipient != 0 && a.entity != recipient && b.entity != recipient) {
                continue;
            }
            Frame row{.handler = &handler, .occurrence = occurrence};
            bind(row, left, a);
            bind(row, right, b);
            rows.push_back(std::move(row));
        }
    }
    return rows;
}

std::vector<std::uint64_t> Machine::unary_rows(const RuleNode& rule, const Occurrence* occurrence, bool targeted) const {
    if (occurrence != nullptr && occurrence->is_lifecycle()) {
        const auto entity = occurrence->recipient;
        return world_.is_live(entity) && lifecycle_holds(world_, index_, *occurrence) && matches(rule, entity)
                   ? std::vector{entity}
                   : std::vector<std::uint64_t>{};
    }
    if (rule.filter.resolved_trait_ids.empty() && rule.exclude.resolved_trait_ids.empty()) {
        return {0};
    }
    if (const auto recipient = targeted ? recipient_of(occurrence) : 0; recipient != 0) {
        return world_.is_live(recipient) && matches(rule, recipient) ? std::vector{recipient}
                                                                     : std::vector<std::uint64_t>{};
    }
    return world_.live_entities() | std::views::filter([&](std::uint64_t entity) { return matches(rule, entity); }) |
           std::ranges::to<std::vector>();
}

std::vector<std::uint64_t> Machine::members(const PairBindingNode& binding) const {
    const auto carries = [&](std::uint64_t entity) {
        return [&, entity](const FilterEntry& entry) {
            return world_.has(entity, index_.trait(*entry.resolved_trait_id)->index);
        };
    };
    return world_.live_entities() | std::views::filter([&](std::uint64_t entity) {
               return (level_ == nullptr || binding.name != level_binding_ || level_->contains(entity)) &&
                      std::ranges::all_of(binding.traits, carries(entity)) &&
                      std::ranges::none_of(binding.exclude.entries, carries(entity));
           }) |
           std::ranges::to<std::vector>();
}

std::vector<BindingValue> Machine::binding_values(const PairBindingNode& binding) {
    if (!binding.is_row()) {
        return members(binding) |
               std::views::transform([](std::uint64_t entity) { return BindingValue{.entity = entity}; }) |
               std::ranges::to<std::vector>();
    }
    const auto& relation = *index_.relation(*binding.resolved_relation_id);
    std::vector<BindingValue> values;
    for (const auto& row : rows_of(relation)) {
        values.push_back(BindingValue{.row = row_value(relation, row)});
    }
    return values;
}

// ── R2k: keep runs ──────────────────────────────────────────────────────────

void Machine::keep_run(const HandlerEntry& handler, const Occurrence* occurrence, std::vector<Frame> rows) {
    const auto& rule  = *handler.rule;
    const auto where  = where_predicates(rule, false);
    std::erase_if(rows, [&](Frame& row) { return !holds(row, where); });
    auto kept = std::move(rows);
    if (rule.reduce.has_value()) {
        kept = fold(handler, occurrence, kept);
    }
    sort_rows(kept, rule.order_by);
    if (rule.limit.has_value()) {
        kept = select(std::move(kept), *rule.limit, rule);
    }
    if (rule.keep->resolved_target->kind == SymbolKind::Relation) {
        keep_relation(rule, kept);
    } else {
        keep_trait(rule, kept);
    }
}

// Each recipient that holds gets `add T` with its first witness's values; every other carrier loses `T`.
// Walking every live entity by creation order issues the same commands as walking the domain and the carriers.
void Machine::keep_trait(const RuleNode& rule, std::vector<Frame>& kept) {
    const auto& keep = *rule.keep;
    const auto trait = index_.trait(*keep.resolved_target)->index;
    std::map<std::uint64_t, Record> recipients;
    for (auto& frame : kept) {
        const auto recipient = keep.binding.has_value() ? frame.bindings.at(*keep.binding) : frame.row;
        if (keep.condition != nullptr && !evaluate(frame, *keep.condition).as<bool>()) {
            continue;
        }
        if (!recipients.contains(recipient)) {
            recipients.emplace(recipient, record_with(frame, trait, keep.fields));
        }
    }
    for (const auto entity : world_.live_entities()) {
        if (const auto found = recipients.find(entity); found != recipients.end()) {
            add_command(Command{.kind = CommandKind::Add, .target = entity, .traits = {{trait, found->second}}, .trait = trait});
        } else if (world_.has(entity, trait)) {
            add_command(Command{.kind = CommandKind::Remove, .target = entity, .trait = trait});
        }
    }
}

// `add R` for each output pair at its first witness, then `remove R` for each row no witness gave.
void Machine::keep_relation(const RuleNode& rule, std::vector<Frame>& kept) {
    const auto& keep     = *rule.keep;
    const auto relation  = *index_.relation(*keep.resolved_target)->index;
    const auto key       = [&](const Frame& frame, const KeepArgument& argument) -> std::uint64_t {
        if (argument.from_endpoint.has_value()) {
            return endpoint_of(frame, argument.spelling, *argument.from_endpoint);
        }
        if (const auto bound = frame.bindings.find(argument.spelling); bound != frame.bindings.end()) {
            return bound->second;
        }
        return frame.locals.at(argument.spelling).as<EntityValue>().issue;  // a `best` winner
    };
    std::set<std::pair<std::uint64_t, std::uint64_t>> given;
    for (auto& frame : kept) {
        const auto from = key(frame, keep.arguments.at(0));
        const auto to   = key(frame, keep.arguments.at(1));
        if (!world_.is_live(from) || !world_.is_live(to) || !given.emplace(from, to).second) {
            continue;
        }
        add_command(Command{.kind     = CommandKind::AddRow,
                            .target   = from,
                            .relation = relation,
                            .to       = to,
                            .row      = row_with(frame, relation, keep.fields)});
    }
    for (const auto& row : world_.rows(relation)) {
        if (!given.contains({row.from, row.to})) {
            add_command(Command{.kind = CommandKind::RemoveRow, .target = row.from, .relation = relation, .to = row.to});
        }
    }
}

// ── R2a: fold ───────────────────────────────────────────────────────────────

std::vector<Frame> Machine::fold(const HandlerEntry& handler, const Occurrence* occurrence, std::vector<Frame>& kept) {
    const auto& rule   = *handler.rule;
    const auto& reduce = *rule.reduce;
    const auto aggregate = [&](Frame& group, const std::vector<Frame*>& rows) {
        for (const auto& reducer : reduce.reducers) {
            group.locals.insert_or_assign(reducer.name, reduce_group(reducer, group, rows));
        }
    };
    if (!reduce.per_binding.has_value()) {
        Frame group{.handler = &handler, .occurrence = occurrence};
        aggregate(group, kept | std::views::transform([](Frame& row) { return &row; }) | std::ranges::to<std::vector>());
        return {std::move(group)};
    }
    const auto& bindings = rule.pairs->bindings;
    const auto& per      = *std::ranges::find(bindings, *reduce.per_binding, &PairBindingNode::name);
    const auto recipient = recipient_of(occurrence);
    const auto group_filter = where_predicates(rule, true);
    // A keep without a condition keeps only groups with rows; their aggregates may have no default.
    const bool rows_only    = rule.keep.has_value() && rule.keep->condition == nullptr;
    std::vector<Frame> groups;
    for (const auto g : members(per)) {
        if (recipient != 0 && g != recipient) {
            continue;
        }
        Frame group{.handler = &handler, .occurrence = occurrence};
        bind(group, per, g);
        if (!holds(group, group_filter)) {
            continue;
        }
        std::vector<Frame*> rows;
        for (auto& row : kept) {
            if (row.bindings.at(per.name) == g) {
                rows.push_back(&row);
            }
        }
        if (rows_only && rows.empty()) {
            continue;
        }
        aggregate(group, rows);
        groups.push_back(std::move(group));
    }
    return groups;
}

Value Machine::reduce_group(const ReducerDecl& reducer, Frame& group, const std::vector<Frame*>& rows) {
    const auto& type = reducer.result_type;
    if (reducer.kind == ReducerKind::Count) {
        return Value{static_cast<int>(rows.size())};
    }
    if (reducer.kind == ReducerKind::Best) {
        Value best_key;
        Value best{EntityValue{}};
        bool seen = false;
        for (auto* row : rows) {
            auto key = evaluate(*row, *reducer.key);
            if (improves(key, best_key, seen)) {
                best_key = std::move(key);
                best     = evaluate(*row, *reducer.input);
                seen     = true;
            }
        }
        return best;
    }
    std::vector<Value> inputs;
    inputs.reserve(rows.size());
    for (auto* row : rows) {
        inputs.push_back(coerce(evaluate(*row, *reducer.input), type));
    }
    const auto fallback = [&] { return coerce(evaluate(group, *reducer.default_value), type); };
    const auto as_int   = [](const Value& value) { return value.as<int>(); };
    const auto as_float = [](const Value& value) { return value.as<float>(); };
    switch (reducer.kind) {
        case ReducerKind::Any:
            return Value{std::ranges::any_of(inputs, [](const Value& input) { return input.as<bool>(); })};
        case ReducerKind::Sum:
            switch (type.kind) {
                case TypeKind::Int:
                    return sum_of<runtime::reduce::Sum<int>>(inputs, as_int);
                case TypeKind::Float:
                    return sum_of<runtime::reduce::Sum<float>>(inputs, as_float);
                case TypeKind::Duration:
                    return sum_of<runtime::reduce::Sum<Duration>>(inputs, [](const Value& v) { return v.as<Duration>(); });
                case TypeKind::Vec2:
                    return sum_of<runtime::reduce::Sum<Vector2>>(inputs, [](const Value& v) { return v.as<Vector2>(); });
                case TypeKind::Vec3:
                    return sum_of<runtime::reduce::Sum<Vector3>>(inputs, [](const Value& v) { return v.as<Vector3>(); });
                case TypeKind::Color:
                    return sum_of<runtime::reduce::Sum<CactusColor>>(inputs,
                                                                    [](const Value& v) { return v.as<CactusColor>(); });
                default:
                    break;
            }
            break;
        case ReducerKind::Product:
            if (inputs.empty() && reducer.default_value != nullptr) {
                return fallback();
            }
            switch (type.kind) {
                case TypeKind::Int:
                    return product_of<int>(inputs, as_int);
                case TypeKind::Float:
                    return product_of<float>(inputs, as_float);
                case TypeKind::Color:
                    return product_of<CactusColor>(inputs, [](const Value& v) { return v.as<CactusColor>(); });
                default:
                    break;
            }
            break;
        case ReducerKind::Min:
        case ReducerKind::Max: {
            if (inputs.empty()) {
                return fallback();
            }
            const bool least = reducer.kind == ReducerKind::Min;
            switch (type.kind) {
                case TypeKind::Int:
                    return extreme_of<int>(inputs, least, as_int);
                case TypeKind::Float:
                    return extreme_of<float>(inputs, least, as_float);
                case TypeKind::Duration:
                    return extreme_of<Duration>(inputs, least, [](const Value& v) { return v.as<Duration>(); });
                default:
                    break;
            }
            break;
        }
        default:
            break;
    }
    throw std::runtime_error(std::string("a `") + reducer_kind_name(reducer.kind) + "` of type " + type.name);
}

// ── R2c: sort ───────────────────────────────────────────────────────────────

void Machine::sort_rows(std::vector<Frame>& rows, const std::vector<SortKey>& keys) {
    if (keys.empty()) {
        return;
    }
    std::vector<std::vector<Value>> values;
    values.reserve(rows.size());
    for (auto& row : rows) {
        values.push_back(keys | std::views::transform([&](const SortKey& key) { return evaluate(row, *key.expression); }) |
                         std::ranges::to<std::vector>());
    }
    std::vector<std::size_t> order(rows.size());
    std::ranges::iota(order, std::size_t{0});
    std::ranges::stable_sort(order, [&](std::size_t lhs, std::size_t rhs) {
        for (std::size_t key = 0; key < keys.size(); ++key) {
            if (const auto by = key_order(values[lhs][key], values[rhs][key], keys[key].descending); by != 0) {
                return by < 0;
            }
        }
        return false;
    });
    std::vector<Frame> sorted;
    sorted.reserve(rows.size());
    for (const auto index : order) {
        sorted.push_back(std::move(rows[index]));
    }
    rows = std::move(sorted);
}

// ── R2b: limit ──────────────────────────────────────────────────────────────

std::vector<Frame> Machine::select(std::vector<Frame> rows, const LimitClause& limit, const RuleNode& rule) {
    if (limit.count != nullptr) {
        Frame constant_frame;
        const auto count = std::max(evaluate(constant_frame, *limit.count).as<int>(), 0);
        rows.resize(std::min(rows.size(), static_cast<std::size_t>(count)));
        return rows;
    }
    const auto key_of = [&](const Frame& row, const LimitPart& part) -> std::uint64_t {
        if (part.from_endpoint.has_value()) {
            return endpoint_of(row, part.binding, *part.from_endpoint);
        }
        return row.bindings.at(rule.pairs->bindings.at(part.resolved_key->binding_index).name);
    };
    std::vector<std::map<std::uint64_t, int>> capacity(limit.parts.size());
    for (auto& row : rows) {
        for (std::size_t index = 0; index < limit.parts.size(); ++index) {
            const auto& part = limit.parts[index];
            if (!capacity[index].contains(key_of(row, part))) {
                capacity[index].emplace(key_of(row, part), evaluate(row, *part.count).as<int>());
            }
        }
    }
    std::vector<Frame> selected;
    for (auto& row : rows) {
        const bool room = std::ranges::all_of(std::views::iota(std::size_t{0}, limit.parts.size()), [&](std::size_t index) {
            return capacity[index].at(key_of(row, limit.parts[index])) > 0;
        });
        if (!room) {
            continue;
        }
        for (std::size_t index = 0; index < limit.parts.size(); ++index) {
            --capacity[index].at(key_of(row, limit.parts[index]));
        }
        selected.push_back(std::move(row));
    }
    return selected;
}

}  // namespace cactus::interp
