#include "backends/interp/evaluator.hpp"

#include "common/numeric.hpp"

#include <algorithm>
#include <map>
#include <numeric>
#include <ranges>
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
    producer_         = &handler;
    const auto& rule  = *handler.rule;
    const auto passes = rule.repeat.has_value() ? rule.repeat->passes : 1;
    for (int pass = 0; pass < passes; ++pass) {
        run_once(handler, occurrence);
    }
    producer_ = nullptr;
}

void Machine::run_once(const HandlerEntry& handler, const Occurrence* occurrence) {
    const auto& rule = *handler.rule;
    Frame gate{.handler = &handler, .occurrence = occurrence};
    if (!holds(gate, all_predicates(rule.when_clause))) {
        return;
    }
    const bool reduced = rule.reduce.has_value();
    const auto where   = where_predicates(rule, false);
    auto rows          = candidates(handler, occurrence, !reduced);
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
    if (!rule.pairs.has_value()) {
        for (const auto entity : unary_rows(rule, occurrence, targeted)) {
            rows.push_back(Frame{.handler = &handler, .row = entity, .occurrence = occurrence});
        }
        return rows;
    }
    const auto& left      = rule.pairs->bindings.at(0);
    const auto& right     = rule.pairs->bindings.at(1);
    const auto recipient  = targeted ? recipient_of(occurrence) : 0;
    const auto right_side = members(right);
    for (const auto a : members(left)) {
        for (const auto b : right_side) {
            if (recipient != 0 && a != recipient && b != recipient) {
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
               return std::ranges::all_of(binding.traits, carries(entity)) &&
                      std::ranges::none_of(binding.exclude.entries, carries(entity));
           }) |
           std::ranges::to<std::vector>();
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
    const auto key_of = [&](const Frame& row, const LimitPart& part) {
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
