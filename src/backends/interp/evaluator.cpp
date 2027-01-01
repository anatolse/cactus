#include "backends/interp/evaluator.hpp"

#include "common/ast_expressions.hpp"
#include "common/color_channels.hpp"
#include "common/numeric.hpp"

#include <array>
#include <charconv>
#include <cstdint>
#include <limits>
#include <ranges>
#include <stdexcept>

namespace cactus::interp {

namespace {

constexpr std::uint64_t kStaleHandle = std::numeric_limits<std::uint64_t>::max();

[[noreturn]] void fail(const SourceLocation& location, const std::string& message) {
    throw std::runtime_error(location.filename + ":" + std::to_string(location.line) + ":" +
                             std::to_string(location.column) + ": " + message);
}

// ── Values ──────────────────────────────────────────────────────────────────

std::size_t lane_of(std::string_view component) {
    if (component == "x" || component == "r") {
        return 0;
    }
    if (component == "y" || component == "g") {
        return 1;
    }
    if (component == "z" || component == "b") {
        return 2;
    }
    if (component == "w" || component == "a") {
        return 3;
    }
    throw std::runtime_error("no component `" + std::string(component) + "`");
}

template <typename T>
float* lanes_of(T& value) {
    if constexpr (std::is_same_v<T, Vector2> || std::is_same_v<T, Vector3> || std::is_same_v<T, runtime::Quat>) {
        return &value.x;
    } else if constexpr (std::is_same_v<T, CactusColor>) {
        return &value.r;
    } else {
        return nullptr;
    }
}

template <typename T>
constexpr std::size_t lane_count() {
    if constexpr (std::is_same_v<T, Vector2>) {
        return 2;
    } else if constexpr (std::is_same_v<T, Vector3>) {
        return 3;
    } else if constexpr (std::is_same_v<T, runtime::Quat> || std::is_same_v<T, CactusColor>) {
        return 4;
    } else {
        return 0;
    }
}

Value promoted(const Value& value) {
    return value.is<int>() ? Value{static_cast<float>(value.as<int>())} : value;
}

float float_arg(const Value& value) {
    return promoted(value).as<float>();
}

Value declared(const Value& value, const std::optional<TypeRef>& type) {
    return type.has_value() && type->name == "float" ? promoted(value) : value;
}

template <typename T>
float* lane_slot(T& copy, const std::string& name) {
    float* data     = lanes_of(copy);
    const auto lane = lane_of(name);
    if (data == nullptr || lane >= lane_count<T>()) {
        throw std::runtime_error("no component `" + name + "`");
    }
    return data + lane;
}

Value component(const Value& value, const std::string& name) {
    if (value.is<std::shared_ptr<const StructValue>>()) {
        const auto* field = struct_field(*value.as<std::shared_ptr<const StructValue>>(), name);
        if (field == nullptr) {
            throw std::runtime_error("no field `" + name + "`");
        }
        return *field;
    }
    return std::visit(
        [&]<typename T>(const T& held) -> Value {
            auto copy = held;
            return Value{*lane_slot(copy, name)};
        },
        value.data);
}

Value with_component(const Value& value, const std::string& name, const Value& replacement) {
    if (value.is<std::shared_ptr<const StructValue>>()) {
        return with_struct_field(*value.as<std::shared_ptr<const StructValue>>(), name, replacement);
    }
    return std::visit(
        [&]<typename T>(const T& held) -> Value {
            auto copy = held;
            *lane_slot(copy, name) = float_arg(replacement);
            return Value{copy};
        },
        value.data);
}

Value path_value(Value value, std::span<const std::string> path) {
    for (const auto& name : path) {
        value = component(value, name);
    }
    return value;
}

Value with_path(const Value& whole, std::span<const std::string> path, const Value& part) {
    if (path.empty()) {
        return part;
    }
    const auto inner = with_path(component(whole, path.front()), path.subspan(1), part);
    return with_component(whole, path.front(), inner);
}

std::uint64_t handle_of(const Value& value) {
    const auto issue = value.as<EntityValue>().issue;
    return issue == 0 ? kStaleHandle : issue;
}

// ── Operators ───────────────────────────────────────────────────────────────

int int_arithmetic(std::string_view op, int a, int b) {
    if (op == "+") {
        return num::add(a, b);
    }
    if (op == "-") {
        return num::sub(a, b);
    }
    if (op == "*") {
        return num::mul(a, b);
    }
    if (op == "/") {
        return num::div(a, b);
    }
    return num::mod(a, b);
}

template <typename A, typename B>
std::optional<Value> generic_arithmetic(std::string_view op, const A& a, const B& b) {
    if constexpr (std::is_same_v<A, bool> || std::is_same_v<B, bool>) {
        return std::nullopt;
    } else {
        if constexpr (requires { Value::Variant{a + b}; }) {
            if (op == "+") {
                return Value{a + b};
            }
        }
        if constexpr (requires { Value::Variant{a - b}; }) {
            if (op == "-") {
                return Value{a - b};
            }
        }
        if constexpr (requires { Value::Variant{a * b}; }) {
            if (op == "*") {
                return Value{a * b};
            }
        }
        if constexpr (requires { Value::Variant{a / b}; }) {
            if (op == "/") {
                return Value{a / b};
            }
        }
        return std::nullopt;
    }
}

std::optional<DurationOperand> duration_operand(const Value& value) {
    if (value.is<Duration>()) {
        return value.as<Duration>();
    }
    if (value.is<int>()) {
        return std::int64_t{value.as<int>()};
    }
    return std::nullopt;
}

Value arithmetic(std::string_view op, const Value& a, const Value& b) {
    if (a.is<int>() && b.is<int>()) {
        return Value{int_arithmetic(op, a.as<int>(), b.as<int>())};
    }
    if (a.is<Duration>() || b.is<Duration>()) {
        const auto left  = duration_operand(a);
        const auto right = duration_operand(b);
        const auto result =
            left.has_value() && right.has_value() ? apply_duration_operator(op, *left, *right) : std::nullopt;
        if (!result.has_value()) {
            throw std::runtime_error("no duration operator `" + std::string(op) + "` for these operands");
        }
        return std::visit([](auto held) { return Value{held}; }, *result);
    }
    const auto left   = a.is<float>() ? a : promoted(a);
    const auto right  = b.is<float>() ? b : promoted(b);
    const auto result = std::visit(
        [&](const auto& x, const auto& y) { return generic_arithmetic(op, x, y); }, left.data, right.data);
    if (!result.has_value()) {
        throw std::runtime_error("no operator `" + std::string(op) + "` for these operands");
    }
    return *result;
}

bool lanes_equal(const float* a, const float* b, std::size_t count) {
    for (std::size_t lane = 0; lane < count; ++lane) {
        if (a[lane] != b[lane]) {
            return false;
        }
    }
    return true;
}

// `==` as the language defines it: IEEE equality on floats and their lanes.
bool language_equal(const Value& a, const Value& b) {
    if (a.is<int>() != b.is<int>() && (a.is<float>() || b.is<float>())) {
        return promoted(a).as<float>() == promoted(b).as<float>();
    }
    if (a.data.index() != b.data.index()) {
        return false;
    }
    return std::visit(
        [&]<typename T>(const T& left) {
            const auto& right = std::get<T>(b.data);
            if constexpr (std::is_same_v<T, float>) {
                return left == right;
            } else if constexpr (lane_count<T>() != 0) {
                auto l = left;
                auto r = right;
                return lanes_equal(lanes_of(l), lanes_of(r), lane_count<T>());
            } else {
                return values_equal(a, b);
            }
        },
        a.data);
}

bool ordered(std::string_view op, const Value& a, const Value& b) {
    const auto compare = [&](const auto& left, const auto& right) {
        if (op == "<") {
            return left < right;
        }
        if (op == ">") {
            return left > right;
        }
        if (op == "<=") {
            return left <= right;
        }
        return left >= right;
    };
    if (a.is<int>() && b.is<int>()) {
        return compare(a.as<int>(), b.as<int>());
    }
    if (a.is<Duration>() && b.is<Duration>()) {
        return compare(a.as<Duration>(), b.as<Duration>());
    }
    return compare(promoted(a).as<float>(), promoted(b).as<float>());
}

std::string_view binary_op_of(std::string_view compound) {
    return compound.substr(0, 1);
}

bool is_comparison(std::string_view op) {
    return op == "<" || op == ">" || op == "<=" || op == ">=";
}

Value negated(const Value& value) {
    if (value.is<int>()) {
        return Value{num::neg(value.as<int>())};
    }
    if (value.is<Duration>()) {
        return Value{-value.as<Duration>()};
    }
    return std::visit(
        []<typename T>(const T& held) -> Value {
            if constexpr (requires { Value::Variant{-held}; } && !std::is_same_v<T, bool>) {
                return Value{-held};
            } else {
                throw std::runtime_error("no unary `-` for this operand");
            }
        },
        value.data);
}

std::int64_t integer_literal(const std::string& text) {
    std::int64_t parsed      = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), parsed);
    if (error != std::errc{} || end != text.data() + text.size()) {
        throw std::runtime_error("bad integer literal `" + text + "`");
    }
    return parsed;
}

Value literal_value(const LiteralExpr& literal) {
    switch (literal.kind) {
        case LiteralExpr::Kind::Int:
            return Value{static_cast<int>(static_cast<std::uint32_t>(integer_literal(literal.value)))};
        case LiteralExpr::Kind::Float: {
            float parsed = 0.0F;
            std::from_chars(literal.value.data(), literal.value.data() + literal.value.size(), parsed);
            return Value{parsed};
        }
        case LiteralExpr::Kind::String:
            return Value{literal.value};
        case LiteralExpr::Kind::HexColor: {
            const auto [r, g, b, a] = hex_color_bytes(literal.value);
            return Value{color_from_bytes(r, g, b, a)};
        }
        case LiteralExpr::Kind::Bool:
            return Value{literal.value == "true"};
        case LiteralExpr::Kind::Duration:
            return Value{Duration{duration_literal_units(literal.value).value_or(0)}};
    }
    std::unreachable();
}

const ExprNode* argument(const CallExpr& call, std::size_t position, const std::string& name) {
    for (std::size_t index = 0; index < call.arg_names.size(); ++index) {
        if (call.arg_names[index] == name) {
            return call.args[index].get();
        }
    }
    return position < call.args.size() && (call.arg_names.empty() || call.arg_names[position].empty())
               ? call.args[position].get()
               : nullptr;
}

std::optional<Value> trigger_value(const Frame& frame, const ExprNode& expr) {
    if (frame.handler == nullptr || frame.occurrence == nullptr || frame.handler->body == nullptr ||
        frame.handler->trigger().is_lifecycle()) {
        return std::nullopt;
    }
    const auto spelling = dotted_name_of(expr);
    const auto& body    = *frame.handler->body;
    if (spelling.empty() || (spelling != body.event_name && spelling != body.alias.value_or(""))) {
        return std::nullopt;
    }
    return frame.occurrence->payload;
}

// The values an `on removed` handler's own row had in the trait it lost.
const Record* removed_record(const Frame& frame, std::uint64_t entity, const SymbolId& trait) {
    const auto* occurrence = frame.occurrence;
    const bool lost = occurrence != nullptr && occurrence->kind == OccurrenceKind::Removed &&
                      occurrence->symbol == trait && entity == frame.row && occurrence->snapshot.has_value();
    return lost ? &*occurrence->snapshot : nullptr;
}

// The function's trait parameter `expr` names, or null.
const TraitArgument* trait_param(const Frame& frame, const ExprNode& expr) {
    const auto* ident = std::get_if<IdentExpr>(&expr.expr);
    if (ident == nullptr) {
        return nullptr;
    }
    const auto found = frame.trait_params.find(ident->name);
    return found == frame.trait_params.end() ? nullptr : &found->second;
}

}  // namespace

Value coerce(Value value, const TypeInfo& type) {
    if (type.kind == TypeKind::Float && value.is<int>()) {
        return promoted(value);
    }
    return value;
}

// ── Fields and accumulation ─────────────────────────────────────────────────

const ResolvedField& Machine::field_decl(TraitIndex trait, std::size_t field) const {
    return index_.trait_at(trait).resolved->fields.at(field);
}

std::size_t Machine::field_index(TraitIndex trait, const std::string& field) const {
    const auto& fields = index_.trait_at(trait).resolved->fields;
    const auto found   = std::ranges::find(fields, field, &ResolvedField::name);
    if (found == fields.end()) {
        throw std::runtime_error("trait " + index_.trait_at(trait).resolved->canonical_id + " has no field `" + field +
                                 "`");
    }
    return static_cast<std::size_t>(found - fields.begin());
}

Value Machine::zero_of(const TypeInfo& type) {
    switch (type.kind) {
        case TypeKind::Int:
            return Value{0};
        case TypeKind::Float:
            return Value{0.0F};
        case TypeKind::Bool:
            return Value{false};
        case TypeKind::String:
            return Value{std::string{}};
        case TypeKind::Vec2:
            return Value{Vector2{}};
        case TypeKind::Vec3:
            return Value{Vector3{}};
        case TypeKind::Quat:
            return Value{runtime::Quat{}};
        case TypeKind::Color:
            return Value{CactusColor{}};
        case TypeKind::Duration:
            return Value{Duration{}};
        case TypeKind::EntityId:
            return Value{EntityValue{}};
        case TypeKind::List:
            return make_list({});
        default:
            break;
    }
    if (type.is_asset_handle()) {
        return Value{AssetValue{}};
    }
    if (type.kind == TypeKind::Enum && type.symbol_id.has_value()) {
        const auto* enumeration = index_.enumeration(*type.symbol_id);
        return Value{EnumValue{.enum_id = *type.symbol_id,
                               .index   = 0,
                               .member  = enumeration == nullptr ? "" : enumeration->variants.front()}};
    }
    if (type.kind == TypeKind::Struct && type.symbol_id.has_value()) {
        const auto* resolved = index_.resolved_struct(*type.symbol_id);
        if (resolved != nullptr) {
            std::vector<std::pair<std::string, Value>> fields;
            fields.reserve(resolved->fields.size());
            for (const auto& field : resolved->fields) {
                fields.emplace_back(field.name, zero_of(field.type));
            }
            return make_struct(resolved->canonical_id, std::move(fields));
        }
    }
    return Value{};
}

Value Machine::field_default(const std::vector<FieldNode>* declarations, const ResolvedField& field) {
    if (declarations != nullptr) {
        const auto found = std::ranges::find(*declarations, field.name, &FieldNode::name);
        if (found != declarations->end() && found->default_value.has_value()) {
            Frame constant_frame;
            return coerce(evaluate(constant_frame, **found->default_value), field.type);
        }
    }
    return zero_of(field.type);
}

template <typename Visit>
auto Machine::with_clamp_bounds(TraitIndex trait,
                                std::size_t field,
                                const Record& record,
                                const Value& value,
                                const Visit& visit) {
    const auto& declared = field_decl(trait, field);
    Frame constant_frame;
    const auto bound = [&](const std::optional<ResolvedClampBound>& side) -> std::optional<Value> {
        if (!side.has_value()) {
            return std::nullopt;
        }
        if (!side->let_field.empty()) {
            return record.at(field_index(trait, side->let_field));
        }
        return coerce(evaluate(constant_frame, *side->expr), declared.type);
    };
    const auto lo = bound(declared.clamp->min);
    const auto hi = bound(declared.clamp->max);
    return std::visit(
        [&]<typename T>(const T& held) -> decltype(visit(0, 0, 0)) {
            if constexpr (std::is_same_v<T, float> || std::is_same_v<T, int> || std::is_same_v<T, Duration>) {
                return visit(held,
                             lo.has_value() ? lo->template as<T>() : runtime::clamp_lowest<T>(),
                             hi.has_value() ? hi->template as<T>() : runtime::clamp_highest<T>());
            } else {
                throw std::logic_error("a clamped field that is not a number");
            }
        },
        value.data);
}

Value Machine::clamp_value(TraitIndex trait, std::size_t field, const Record& record, Value value) {
    const auto& clamp = field_decl(trait, field).clamp;
    if (!clamp.has_value()) {
        return value;
    }
    return with_clamp_bounds(trait, field, record, value, [&](auto held, auto lo, auto hi) {
        return Value{runtime::clamp_field(held, lo, hi, clamp->min.has_value())};
    });
}

void Machine::project_clamped(TraitIndex trait, Record& record) {
    for (std::size_t field = 0; field < record.size(); ++field) {
        record[field] = clamp_value(trait, field, record, record[field]);
    }
}

Record Machine::default_record(TraitIndex trait) {
    if (const auto found = defaults_.find(trait); found != defaults_.end()) {
        return found->second;
    }
    const auto& entry = index_.trait_at(trait);
    Record record;
    for (const auto& field : entry.resolved->fields) {
        record.push_back(field_default(entry.node == nullptr ? nullptr : &entry.node->fields, field));
    }
    defaults_.emplace(trait, record);
    return record;
}

bool Machine::in_range(TraitIndex trait, const Record& record) {
    const auto& entry = index_.trait_at(trait);
    if (!entry.ranged) {
        return true;
    }
    const auto& fields = entry.resolved->fields;
    Frame value;
    for (std::size_t field = 0; field < fields.size(); ++field) {
        value.locals.emplace(fields[field].name, record.at(field));
    }
    const auto containers_hold = [&](const ExprNode& bound) {
        bool hold = true;
        visit_expression(bound, [&](const ExprNode& expr) {
            if (const auto* access = std::get_if<TraitAccessExpr>(&expr.expr)) {
                const auto container = handle_of(evaluate(value, *access->object));
                hold = hold && world_.has(container, index_.trait(*access->resolved_trait_id)->index);
            }
        });
        return hold;
    };
    for (std::size_t field = 0; field < fields.size(); ++field) {
        if (fields[field].clamp.has_value() &&
            with_clamp_bounds(trait, field, record, record.at(field), [](auto /*held*/, auto lo, auto hi) {
                return runtime::clamp_bounds_cross(lo, hi);
            })) {
            return false;
        }
        const auto& range = fields[field].range;
        if (!range.has_value()) {
            continue;
        }
        if (!containers_hold(*range->lo) || !containers_hold(*range->hi)) {
            return false;
        }
        const auto made = record.at(field).as<int>();
        if (made < evaluate(value, *range->lo).as<int>() || made >= evaluate(value, *range->hi).as<int>()) {
            return false;
        }
    }
    return true;
}

bool Machine::in_range(const TraitRecords& traits, const std::vector<SpawnNode>& children) {
    return std::ranges::all_of(traits, [&](const auto& made) { return in_range(made.first, made.second); }) &&
           std::ranges::all_of(children, [&](const SpawnNode& child) { return in_range(child.traits, child.children); });
}

Value Machine::clamped_total(std::uint64_t entity, TraitIndex trait, std::size_t field, const Record& record) {
    const auto& stored = record.at(field);
    if (const auto pending = deltas_.find({entity, trait, field, 0}); pending != deltas_.end()) {
        auto sum = pending->second;
        sum.add(stored.as<float>());
        return clamp_value(trait, field, record, Value{sum.value()});
    }
    const auto pending = wide_deltas_.find({entity, trait, field});
    if (pending == wide_deltas_.end()) {
        return stored;
    }
    return with_clamp_bounds(trait, field, record, stored, [&]<typename T>(T held, T lo, T hi) -> Value {
        if constexpr (std::is_same_v<T, float>) {
            std::unreachable();
        } else {
            auto sum = pending->second;
            sum.add(runtime::clamp_units(held));
            return Value{runtime::from_clamp_units<T>(sum.clamp(runtime::clamp_units(lo), runtime::clamp_units(hi)))};
        }
    });
}

void Machine::flush(std::uint64_t entity, TraitIndex trait, std::size_t field) {
    if (field_decl(trait, field).clamp.has_value()) {
        if (auto* record = world_.record(entity, trait); record != nullptr) {
            (*record)[field] = clamped_total(entity, trait, field, *record);
        }
        deltas_.erase({entity, trait, field, 0});
        wide_deltas_.erase({entity, trait, field});
        return;
    }
    const auto in_field = [&](const auto& entry) {
        const auto& key = entry.first;
        return std::get<0>(key) == entity && std::get<1>(key) == trait && std::get<2>(key) == field;
    };
    auto lane = deltas_.lower_bound({entity, trait, field, 0});
    auto* record = world_.record(entity, trait);
    while (lane != deltas_.end() && in_field(*lane)) {
        if (record != nullptr) {
            auto& stored        = (*record)[field];
            const auto name     = std::string(1, "xyz"[std::get<3>(lane->first)]);
            auto sum            = lane->second;
            const auto previous = stored.is<float>() ? stored.as<float>() : component(stored, name).as<float>();
            sum.add(previous);
            const Value settled{sum.value()};
            stored = stored.is<float>() ? settled : with_component(stored, name, settled);
        }
        lane = deltas_.erase(lane);
    }
}

void Machine::flush_all() {
    while (!deltas_.empty()) {
        const auto [entity, trait, field, lane] = deltas_.begin()->first;
        flush(entity, trait, field);
    }
    while (!wide_deltas_.empty()) {
        const auto [entity, trait, field] = wide_deltas_.begin()->first;
        flush(entity, trait, field);
    }
}

Value Machine::read_place(const FieldPlace& place) {
    if (place.snapshot != nullptr) {
        return place.snapshot->at(place.field);
    }
    const bool clamped = field_decl(place.trait, place.field).clamp.has_value();
    if (!clamped) {
        flush(place.entity, place.trait, place.field);
    }
    const auto* record = world_.record(place.entity, place.trait);
    if (record == nullptr) {
        throw std::runtime_error("a read of " + index_.trait_at(place.trait).resolved->canonical_id +
                                 " on an entity that does not carry it");
    }
    return clamped ? clamped_total(place.entity, place.trait, place.field, *record) : record->at(place.field);
}

void Machine::write_place(const FieldPlace& place, const std::vector<std::string>& lanes, Value value) {
    flush(place.entity, place.trait, place.field);
    auto* record = world_.record(place.entity, place.trait);
    if (record == nullptr) {
        throw std::runtime_error("a write of " + index_.trait_at(place.trait).resolved->canonical_id +
                                 " on an entity that does not carry it");
    }
    auto& stored = (*record)[place.field];
    auto updated = lanes.empty() ? coerce(std::move(value), field_decl(place.trait, place.field).type)
                                 : with_path(stored, lanes, value);
    stored       = clamp_value(place.trait, place.field, *record, std::move(updated));
}

void Machine::accumulate(const FieldPlace& place,
                         const std::vector<std::string>& lanes,
                         const Value& delta,
                         bool subtract) {
    const auto& declared = field_decl(place.trait, place.field);
    const auto& type     = declared.type;
    if (declared.clamp.has_value() && type.kind != TypeKind::Float) {
        const auto units =
            delta.is<Duration>() ? runtime::clamp_units(delta.as<Duration>()) : runtime::clamp_units(delta.as<int>());
        wide_deltas_[{place.entity, place.trait, place.field}].accumulate(units, subtract);
        return;
    }
    if (type.kind == TypeKind::Int || type.kind == TypeKind::Duration) {
        auto* record = world_.record(place.entity, place.trait);
        auto& stored = record->at(place.field);
        stored       = arithmetic(subtract ? "-" : "+", stored, delta);
        return;
    }
    const auto add = [&](std::size_t lane, float value) {
        deltas_[{place.entity, place.trait, place.field, lane}].add(subtract ? -value : value);
    };
    if (!lanes.empty()) {
        add(lane_of(lanes.front()), float_arg(delta));
        return;
    }
    std::visit(
        [&]<typename T>(const T& held) {
            if constexpr (std::is_same_v<T, float>) {
                add(0, held);
            } else if constexpr (std::is_same_v<T, int>) {
                add(0, static_cast<float>(held));
            } else if constexpr (std::is_same_v<T, Vector2> || std::is_same_v<T, Vector3>) {
                auto copy          = held;
                const float* data  = lanes_of(copy);
                for (std::size_t lane = 0; lane < lane_count<T>(); ++lane) {
                    add(lane, data[lane]);
                }
            } else {
                throw std::runtime_error("an accumulation of a value with no float lanes");
            }
        },
        delta.data);
}

// ── Statements ──────────────────────────────────────────────────────────────

void Machine::run_body(Frame& frame, const std::vector<std::unique_ptr<StmtNode>>& body) {
    for (const auto& statement : body) {
        if (frame.done) {
            return;
        }
        run_statement(frame, *statement);
    }
}

void Machine::run_statement(Frame& frame, const StmtNode& statement) {
    std::visit(
        [&]<typename Node>(const Node& node) {
            if constexpr (std::is_same_v<Node, LetStmt>) {
                frame.locals.insert_or_assign(node.name, declared(evaluate(frame, *node.value), node.type));
            } else if constexpr (std::is_same_v<Node, VarAssign>) {
                assign(frame, node);
            } else if constexpr (std::is_same_v<Node, EmitStmt>) {
                emit(frame, node);
            } else if constexpr (std::is_same_v<Node, ProjectTraitStmt>) {
                project(frame, node);
            } else if constexpr (std::is_same_v<Node, SpawnStmt>) {
                (void)spawn(frame, node.resolved_template_id, node.arguments, node.overrides, node.child_overrides);
            } else if constexpr (std::is_same_v<Node, DestroyStmt>) {
                add_command(Command{.kind = CommandKind::Destroy, .target = target_of(frame, node.target_expr)});
            } else if constexpr (std::is_same_v<Node, AddTraitStmt>) {
                const auto trait = index_.trait(*node.resolved_trait_id)->index;
                auto record      = record_with(frame, trait, node.args);
                add_command(Command{.kind   = CommandKind::Add,
                                    .target = target_of(frame, node.target_expr),
                                    .traits = {{trait, std::move(record)}},
                                    .trait  = trait});
            } else if constexpr (std::is_same_v<Node, RemoveTraitStmt>) {
                add_command(Command{.kind   = CommandKind::Remove,
                                    .target = target_of(frame, node.target_expr),
                                    .trait  = index_.trait(*node.resolved_trait_id)->index});
            } else if constexpr (std::is_same_v<Node, AddRelationStmt>) {
                const auto relation = *index_.relation(*node.resolved_relation_id)->index;
                add_command(Command{.kind     = CommandKind::AddRow,
                                    .target   = handle_of(evaluate(frame, *node.from)),
                                    .relation = relation,
                                    .to       = handle_of(evaluate(frame, *node.to)),
                                    .row      = row_with(frame, relation, node.args)});
            } else if constexpr (std::is_same_v<Node, RemoveRelationStmt>) {
                const bool any_from = is_wildcard_pattern(*node.from);
                const bool any_to   = is_wildcard_pattern(*node.to);
                add_command(Command{.kind     = CommandKind::RemoveRow,
                                    .target   = any_from ? 0 : handle_of(evaluate(frame, *node.from)),
                                    .relation = *index_.relation(*node.resolved_relation_id)->index,
                                    .to       = any_to ? 0 : handle_of(evaluate(frame, *node.to)),
                                    .any_from = any_from,
                                    .any_to   = any_to});
            } else if constexpr (std::is_same_v<Node, SetTraitStmt>) {
                const auto trait = index_.trait(*node.resolved_trait_id)->index;
                Command command{.kind = CommandKind::Set, .target = handle_of(evaluate(frame, *node.target_expr)), .trait = trait};
                for (const auto& argument : node.args) {
                    const auto field = field_index(trait, argument.name);
                    command.fields.emplace_back(field,
                                                coerce(evaluate(frame, *argument.value), field_decl(trait, field).type));
                }
                add_command(std::move(command));
            } else if constexpr (std::is_same_v<Node, ReturnStmt>) {
                if (node.value.has_value()) {
                    frame.returned = evaluate(frame, **node.value);
                }
                frame.done = true;
            } else if constexpr (std::is_same_v<Node, ExprStmt>) {
                (void)evaluate(frame, *node.expr);
            } else if constexpr (std::is_same_v<Node, IfStmt>) {
                run_if(frame, node);
            } else if constexpr (std::is_same_v<Node, ForeachStmt>) {
                run_for(frame, node);
            } else if constexpr (std::is_same_v<Node, MatchStmt>) {
                run_match(frame, node);
            } else {
                fail(node.location, "a statement outside the interpreter's fragment");
            }
        },
        statement.stmt);
}

void Machine::run_if(Frame& frame, const IfStmt& branch) {
    if (evaluate(frame, *branch.condition).as<bool>()) {
        run_body(frame, branch.then_body);
        return;
    }
    for (const auto& alternative : branch.else_if_branches) {
        if (evaluate(frame, *alternative.condition).as<bool>()) {
            run_body(frame, alternative.body);
            return;
        }
    }
    run_body(frame, branch.else_body);
}

// The subject is read once. A trait or state arm tests membership of `entity`, which it sets.
const MatchStmtArm* Machine::matching_arm(Frame& frame, const MatchStmt& match, std::uint64_t& entity) {
    const auto first = [&](const auto& test) -> const MatchStmtArm* {
        const auto found =
            std::ranges::find_if(match.arms, [&](const MatchStmtArm& arm) { return arm.is_wildcard() || test(arm); });
        return found == match.arms.end() ? nullptr : &*found;
    };
    if (match.kind == MatchKind::Value) {
        const auto subject = evaluate(frame, *match.subject);
        return first([&](const MatchStmtArm& arm) { return language_equal(subject, evaluate(frame, *arm.pattern)); });
    }
    entity = match.kind == MatchKind::State ? entity_of(frame, *match.subject) : handle_of(evaluate(frame, *match.subject));
    if (!world_.is_live(entity)) {
        return nullptr;
    }
    return first([&](const MatchStmtArm& arm) { return world_.has(entity, index_.trait(*arm.resolved_trait_id)->index); });
}

void Machine::run_match(Frame& frame, const MatchStmt& match) {
    std::uint64_t entity = 0;
    const auto* arm      = matching_arm(frame, match, entity);
    if (arm == nullptr) {
        return;
    }
    if (!arm->alias.has_value()) {
        run_body(frame, arm->body);
        return;
    }
    frame.locals.erase(*arm->alias);  // an alias never shadows a local in scope, only one a closed block left
    frame.trait_params.insert_or_assign(
        *arm->alias, TraitArgument{.entity = entity, .trait = index_.trait(*arm->resolved_trait_id)->index});
    run_body(frame, arm->body);
    frame.trait_params.erase(*arm->alias);
}

Value Machine::match_value(Frame& frame, const MatchExpr& match) {
    const auto chosen = [&](const auto& test) -> Value {
        const auto found = std::ranges::find_if(
            match.arms, [&](const MatchArm& arm) { return is_wildcard_pattern(*arm.pattern) || test(arm); });
        if (found == match.arms.end()) {
            fail(match.location, "a `match` with no matching arm");
        }
        return evaluate(frame, *found->body);
    };
    if (!match.on_state_slot) {
        const auto subject = evaluate(frame, *match.subject);
        return chosen([&](const MatchArm& arm) { return language_equal(subject, evaluate(frame, *arm.pattern)); });
    }
    const auto alias  = dotted_name_of(*match.subject);
    const auto slot   = std::ranges::find(frame.handler->rule->filter.entries, alias, [](const auto& entry) {
        return entry.alias.value_or("");
    });
    const auto variant = world_.variant(entity_of(frame, *match.subject), index_.trait(*slot->resolved_trait_id)->index);
    return chosen([&](const MatchArm& arm) { return arm.state_variant == variant; });
}

void Machine::run_for(Frame& frame, const ForeachStmt& loop) {
    const auto* range = std::get_if<CallExpr>(&loop.iterable->expr);
    const auto* name  = range == nullptr ? nullptr : std::get_if<IdentExpr>(&range->callee->expr);
    if (name != nullptr && name->name == "range" && !range->resolved_callee_id.has_value()) {
        run_range(frame, loop, *range);
        return;
    }
    const auto list = evaluate(frame, *loop.iterable);
    for (const auto& element : *list.as<std::shared_ptr<const ListValue>>()) {
        if (frame.done) {
            return;
        }
        frame.locals.insert_or_assign(loop.var_name, element);
        run_body(frame, loop.body);
    }
}

void Machine::run_range(Frame& frame, const ForeachStmt& loop, const CallExpr& range) {
    const std::int64_t begin = evaluate(frame, *range.args.at(0)).as<int>();
    const std::int64_t end   = evaluate(frame, *range.args.at(1)).as<int>();
    const std::int64_t step  = range.args.size() == 3 ? evaluate(frame, *range.args[2]).as<int>() : 1;
    const auto more = [&](std::int64_t index) { return step > 0 ? index < end : step < 0 && index > end; };
    for (std::int64_t index = begin; more(index) && !frame.done; index += step) {
        frame.locals.insert_or_assign(loop.var_name, Value{static_cast<int>(index)});
        run_body(frame, loop.body);
    }
}

std::pair<FieldPlace, std::vector<std::string>> Machine::write_place_of(Frame& frame,
                                                                        const VarAssign& assign,
                                                                        const TraitFieldRef& ref) {
    const auto trait = index_.trait(ref.trait)->index;
    FieldPlace place{.entity = frame.row, .trait = trait, .field = field_index(trait, *ref.field)};
    std::vector<std::string> lanes;
    if (const auto target = assign_trait_target(assign); target.has_value()) {
        place.entity = entity_of_access(frame, *target->first);
        lanes.assign(target->second.begin() + 1, target->second.end());
        return {place, lanes};
    }
    bool alias = true;
    if (const auto param = frame.trait_params.find(assign.name); param != frame.trait_params.end()) {
        place.entity = param->second.entity;
    } else if (const auto bound = frame.bindings.find(assign.name); bound != frame.bindings.end()) {
        place.entity = bound->second;
    } else {
        alias = false;
    }
    if (!alias && assign.name == *ref.field) {
        lanes = assign.path;
    } else if (!assign.path.empty()) {
        lanes.assign(assign.path.begin() + 1, assign.path.end());
    }
    return {place, lanes};
}

void Machine::assign(Frame& frame, const VarAssign& assign) {
    if (assign.accumulation.has_value()) {
        const TraitFieldRef ref{.trait = assign.accumulation->trait, .field = assign.accumulation->field};
        const auto [place, lanes] = write_place_of(frame, assign, ref);
        accumulate(place, lanes, evaluate(frame, *assign.value), assign.op == "-=");
        return;
    }
    auto target = assign.field_write;
    if (const auto param = frame.trait_params.find(assign.name);
        !target.has_value() && param != frame.trait_params.end() && !assign.path.empty()) {
        target = TraitFieldRef{.trait = index_.trait_at(param->second.trait).symbol, .field = assign.path.front()};
    }
    if (!target.has_value()) {
        assign_local(frame, assign);
        return;
    }
    if (!target->field.has_value()) {
        fail(assign.location, "a whole-trait write");
    }
    const auto [place, lanes] = write_place_of(frame, assign, *target);
    auto value                = evaluate(frame, *assign.value);
    if (assign.op != "=") {
        value = arithmetic(binary_op_of(assign.op), path_value(read_place(place), lanes), value);
    }
    write_place(place, lanes, std::move(value));
}

void Machine::assign_local(Frame& frame, const VarAssign& assign) {
    const auto found = frame.locals.find(assign.name);
    if (found == frame.locals.end()) {
        fail(assign.location, "an assignment to `" + assign.name + "`, which names no local");
    }
    auto value         = evaluate(frame, *assign.value);
    const auto current = path_value(found->second, assign.path);
    if (assign.op != "=") {
        value = arithmetic(binary_op_of(assign.op), current, value);
    }
    if (current.is<float>()) {
        value = promoted(value);
    }
    found->second = with_path(found->second, assign.path, value);
}

Value Machine::payload_of(const std::vector<ResolvedField>& fields,
                          const std::string& type_name,
                          const std::vector<std::pair<std::string, Value>>& given,
                          const std::vector<FieldNode>* defaults) {
    std::vector<std::pair<std::string, Value>> values;
    values.reserve(fields.size());
    for (const auto& field : fields) {
        const auto supplied = std::ranges::find(given, field.name, &std::pair<std::string, Value>::first);
        if (supplied != given.end()) {
            values.emplace_back(field.name, coerce(supplied->second, field.type));
            continue;
        }
        values.emplace_back(field.name, field_default(defaults, field));
    }
    return make_struct(type_name, std::move(values));
}

void Machine::emit(Frame& frame, const EmitStmt& emit) {
    const auto& symbol = *emit.resolved_event_id;
    const auto* event  = index_.event(symbol);
    const auto* node   = index_.event_node(symbol);
    std::vector<std::pair<std::string, Value>> given;
    given.reserve(emit.payload.size());
    for (const auto& field : emit.payload) {
        given.emplace_back(field.name, evaluate(frame, *field.value));
    }
    Occurrence occurrence{.kind      = OccurrenceKind::Event,
                          .symbol    = symbol,
                          .payload   = payload_of(event->fields, event->canonical_id, given, node == nullptr ? nullptr : &node->fields),
                          .recipient = emit.target.has_value() ? handle_of(evaluate(frame, **emit.target)) : 0,
                          .snapshot  = std::nullopt};
    const auto consumers =
        index_.handlers_for(ResolvedHandlerTrigger{.kind = HandlerTriggerKind::Event, .symbol = symbol});
    split(std::move(occurrence), consumers, {producer_});
}

void Machine::project(Frame& frame, const ProjectTraitStmt& project) {
    const auto trait   = index_.trait(*project.resolved_trait_id)->index;
    const auto target  = target_of(frame, project.target_expr);
    const auto* entry  = world_.record(target, trait);
    auto record        = entry == nullptr ? default_record(trait) : *entry;
    apply_assignments(frame, trait, record, project.args);
    project_clamped(trait, record);
    if (in_range(trait, record)) {
        world_.project(target, trait, std::move(record));
    }
}

void Machine::apply_assignments(Frame& frame,
                                TraitIndex trait,
                                Record& record,
                                const std::vector<FieldAssignment>& assignments) {
    for (const auto& assignment : assignments) {
        const auto field = field_index(trait, assignment.name);
        record[field]    = coerce(evaluate(frame, *assignment.value), field_decl(trait, field).type);
    }
}

Record Machine::record_with(Frame& frame, TraitIndex trait, const std::vector<FieldAssignment>& assignments) {
    auto record = default_record(trait);
    apply_assignments(frame, trait, record, assignments);
    project_clamped(trait, record);
    return record;
}

Record Machine::row_with(Frame& frame, RelationIndex relation, const std::vector<FieldAssignment>& assignments) {
    const auto& entry = index_.relation_at(relation);
    Record record;
    for (const auto& field : entry.resolved->fields) {
        record.push_back(field_default(entry.node == nullptr ? nullptr : &entry.node->fields, field));
    }
    for (const auto& assignment : assignments) {
        const auto* field = entry.resolved->find_field(assignment.name);
        record.at(static_cast<std::size_t>(field - entry.resolved->fields.data())) =
            coerce(evaluate(frame, *assignment.value), field->type);
    }
    return record;
}

Frame Machine::template_frame(Frame* caller,
                              const std::vector<InitializerSlot>& slots,
                              const std::vector<FieldAssignment>* written) {
    Frame building;
    for (std::size_t position = 0; position < slots.size(); ++position) {
        const auto& slot = slots[position];
        if (slot.value == nullptr) {
            continue;
        }
        // A slot's copy was taken before field reads were annotated; the written argument carries them.
        const auto& source = written != nullptr && !slot.is_default && position < written->size()
                                 ? *(*written)[position].value
                                 : *slot.value;
        auto value = evaluate(slot.is_default || caller == nullptr ? building : *caller, source);
        building.slots.insert_or_assign(slot.index, coerce(std::move(value), slot.type));
    }
    return building;
}

std::uint64_t Machine::spawn(Frame& frame,
                             const std::optional<SymbolId>& template_id,
                             const TemplateArguments& arguments,
                             const std::vector<ArchetypeTraitEntry>& overrides,
                             const std::vector<ChildOverrideNode>& child_overrides) {
    const auto* node = index_.template_node(*template_id);
    auto building     = template_frame(&frame, arguments.bindings, &arguments.values);
    for (const auto& slot : node->initializers) {
        if (slot.value != nullptr && !building.slots.contains(slot.index)) {
            building.slots.emplace(slot.index, coerce(evaluate(building, *slot.value), slot.type));
        }
    }
    auto traits       = node_traits(building, node->traits, frame, overrides);
    const auto origin = make_canonical_id(*template_id);
    auto children     = spawn_nodes(building, origin, node->children, frame, child_overrides);
    const auto issued = world_.issue();
    add_command(Command{.kind     = CommandKind::Spawn,
                        .target   = issued,
                        .traits   = std::move(traits),
                        .children = std::move(children),
                        .origin   = origin});
    return issued;
}

TraitRecords Machine::node_traits(Frame& building,
                                  const std::vector<ArchetypeTraitEntry>& entries,
                                  Frame& caller,
                                  const std::vector<ArchetypeTraitEntry>& overrides) {
    std::map<TraitIndex, Record> traits;
    for (const auto& entry : entries) {
        const auto trait = index_.trait(*entry.resolved_trait_id)->index;
        auto record      = default_record(trait);
        apply_assignments(building, trait, record, entry.assignments);
        traits.insert_or_assign(trait, std::move(record));
    }
    for (const auto& entry : overrides) {
        const auto& given = *index_.trait(*entry.resolved_trait_id);
        const auto trait  = given.index;
        std::erase_if(traits, [&](const auto& made) {
            return given.slot.has_value() && made.first != trait && index_.trait_at(made.first).slot == given.slot;
        });
        const auto made = traits.try_emplace(trait, default_record(trait)).first;
        apply_assignments(caller, trait, made->second, entry.assignments);
    }
    for (auto& [trait, record] : traits) {
        project_clamped(trait, record);
    }
    return traits | std::ranges::to<TraitRecords>();
}

std::vector<SpawnNode> Machine::spawn_nodes(Frame& building,
                                            const std::string& origin,
                                            const std::vector<ChildArchetypeNode>& nodes,
                                            Frame& caller,
                                            const std::vector<ChildOverrideNode>& overrides) {
    static const std::vector<ArchetypeTraitEntry> no_traits;
    static const std::vector<ChildOverrideNode> no_children;
    std::vector<SpawnNode> spawned;
    spawned.reserve(nodes.size());
    for (const auto& node : nodes) {
        const auto found      = std::ranges::find(overrides, node.role, &ChildOverrideNode::role);
        const auto* override_ = found == overrides.end() ? nullptr : &*found;
        auto path = origin + "/" + node.role;
        spawned.push_back(SpawnNode{
            .origin   = path,
            .traits   = node_traits(building, node.traits, caller, override_ == nullptr ? no_traits : override_->traits),
            .children = spawn_nodes(
                building, path, node.children, caller, override_ == nullptr ? no_children : override_->children)});
    }
    return spawned;
}

std::pair<TraitIndex, Record> Machine::parent_record(std::uint64_t parent) {
    const auto trait = index_.find_trait("std.core.Parent")->index;
    auto record      = default_record(trait);
    record[field_index(trait, "parent")] = Value{EntityValue{.issue = parent}};
    return {trait, std::move(record)};
}

void Machine::add_command(Command command) {
    if (!active_) {
        throw std::runtime_error("a command outside an activation");
    }
    command.producer = producer_;
    commands_.push_back(std::move(command));
}

std::uint64_t Machine::target_of(Frame& frame, const std::optional<std::unique_ptr<ExprNode>>& target) {
    return target.has_value() ? handle_of(evaluate(frame, **target)) : frame.row;
}

// ── Expressions ─────────────────────────────────────────────────────────────

std::uint64_t Machine::entity_of_access(Frame& frame, const TraitAccessExpr& access) {
    if (access.resolved_entity_id.has_value()) {
        return named_entity(*access.resolved_entity_id);
    }
    return entity_of(frame, *access.object);
}

std::uint64_t Machine::entity_of(Frame& frame, const ExprNode& base) {
    if (const auto* access = std::get_if<TraitAccessExpr>(&base.expr)) {
        return entity_of_access(frame, *access);
    }
    if (const auto* ident = std::get_if<IdentExpr>(&base.expr)) {
        if (const auto bound = frame.bindings.find(ident->name); bound != frame.bindings.end()) {
            return bound->second;
        }
    }
    if (const auto* ident = std::get_if<IdentExpr>(&base.expr); ident != nullptr && !ident->resolved_entity_id.has_value() &&
                                                                 !frame.locals.contains(ident->name)) {
        const auto param = frame.trait_params.find(ident->name);
        return param == frame.trait_params.end() ? frame.row : param->second.entity;
    }
    if (std::holds_alternative<SelfExpr>(base.expr)) {
        return frame.row;
    }
    return handle_of(evaluate(frame, base));
}

FieldPlace Machine::read_place_of(Frame& frame, const ExprNode& expr, const TraitFieldRef& ref) {
    const auto trait  = index_.trait(ref.trait)->index;
    const auto* member = std::get_if<MemberExpr>(&expr.expr);
    FieldPlace place{.entity = entity_of(frame, member != nullptr ? *member->object : expr),
                     .trait  = trait,
                     .field  = field_index(trait, *ref.field)};
    place.snapshot = removed_record(frame, place.entity, ref.trait);
    return place;
}

TraitArgument Machine::trait_argument(Frame& frame, const ExprNode& given, const SymbolId& trait) {
    if (const auto* passed = trait_param(frame, given)) {
        return *passed;
    }
    const auto entity = entity_of(frame, given);
    return {.entity = entity, .trait = index_.trait(trait)->index, .snapshot = removed_record(frame, entity, trait)};
}

Value Machine::constant(const SymbolId& symbol) {
    const auto canonical = make_canonical_id(symbol);
    if (const auto found = constants_.find(canonical); found != constants_.end()) {
        return found->second;
    }
    const auto* assignment = index_.constant(symbol);
    if (assignment == nullptr) {
        throw std::runtime_error("no constant " + canonical);
    }
    Frame constant_frame;
    auto value = declared(evaluate(constant_frame, *assignment->value), assignment->type);
    constants_.emplace(canonical, value);
    return value;
}

Value Machine::identifier(Frame& frame, const ExprNode& expr, const IdentExpr& ident) {
    if (ident.resolved_entity_id.has_value()) {
        return Value{EntityValue{.issue = named_entity(*ident.resolved_entity_id)}};
    }
    if (ident.resolved_const_id.has_value()) {
        return constant(*ident.resolved_const_id);
    }
    if (ident.resolved_input_id.has_value()) {
        return Value{InputValue{.input = *ident.resolved_input_id}};
    }
    if (ident.template_slot.has_value()) {
        return frame.slots.at(*ident.template_slot);
    }
    if (const auto found = frame.locals.find(ident.name); found != frame.locals.end()) {
        return found->second;
    }
    if (const auto bound = frame.bindings.find(ident.name); bound != frame.bindings.end()) {
        return Value{EntityValue{.issue = bound->second}};
    }
    if (expr.field_read.has_value() && expr.field_read->field.has_value()) {
        return read_place(read_place_of(frame, expr, *expr.field_read));
    }
    if (auto payload = trigger_value(frame, expr)) {
        return *std::move(payload);
    }
    if (auto asset = index_.asset(ident.name)) {
        return Value{AssetValue{.asset = std::move(asset)}};
    }
    fail(ident.location, "`" + ident.name + "` names nothing the interpreter can read");
}

Value Machine::member(Frame& frame, const ExprNode& expr, const MemberExpr& member) {
    if (member.resolved_phase_dt.has_value()) {
        const auto found = phase_payloads_.find(make_canonical_id(*member.resolved_phase_dt));
        return found == phase_payloads_.end() ? Value{0.0F} : component(found->second, member.member);
    }
    if (member.resolved_enum_member.has_value()) {
        const auto& resolved = *member.resolved_enum_member;
        return Value{EnumValue{.enum_id = resolved.enum_id, .index = resolved.index, .member = resolved.member}};
    }
    if (member.resolved_entity_id.has_value()) {
        return Value{EntityValue{.issue = named_entity(*member.resolved_entity_id)}};
    }
    if (member.resolved_asset_id.has_value()) {
        return Value{AssetValue{.asset = member.resolved_asset_id}};
    }
    if (member.resolved_input_id.has_value()) {
        return Value{InputValue{.input = *member.resolved_input_id}};
    }
    if (member.resolved_const_id.has_value()) {
        return constant(*member.resolved_const_id);
    }
    if (expr.field_read.has_value() && expr.field_read->field == member.member) {
        return read_place(read_place_of(frame, expr, *expr.field_read));
    }
    if (auto payload = trigger_value(frame, expr)) {
        return *std::move(payload);
    }
    if (const auto* param = trait_param(frame, *member.object)) {
        const auto& [entity, trait, snapshot] = *param;
        return read_place(
            {.entity = entity, .trait = trait, .field = field_index(trait, member.member), .snapshot = snapshot});
    }
    if (const auto* access = std::get_if<TraitAccessExpr>(&member.object->expr); access != nullptr) {
        return read_place(read_place_of(frame, expr, {.trait = *access->resolved_trait_id, .field = member.member}));
    }
    return component(evaluate(frame, *member.object), member.member);
}

Value Machine::construct(Frame& frame, const CallExpr& call, const SymbolId& type) {
    const auto* resolved = index_.resolved_struct(type);
    const auto* node     = index_.struct_node(type);
    std::vector<std::pair<std::string, Value>> fields;
    fields.reserve(resolved->fields.size());
    for (std::size_t position = 0; position < resolved->fields.size(); ++position) {
        const auto& field = resolved->fields[position];
        if (const auto* given = argument(call, position, field.name); given != nullptr) {
            fields.emplace_back(field.name, coerce(evaluate(frame, *given), field.type));
            continue;
        }
        fields.emplace_back(field.name, field_default(&node->fields, field));
    }
    return make_struct(resolved->canonical_id, std::move(fields));
}

Value Machine::builtin(Frame& frame, const std::string& name, const CallExpr& call) {
    std::vector<Value> args;
    args.reserve(call.args.size());
    for (const auto& arg : call.args) {
        args.push_back(evaluate(frame, *arg));
    }
    if (name == "float") {
        return Value{float_arg(args.at(0))};
    }
    if (name == "exists") {
        return Value{world_.is_live(handle_of(args.at(0)))};
    }
    if (name == "seconds") {
        return Value{cactus::seconds(args.at(0).as<Duration>())};
    }
    if (name == "duration") {
        return Value{duration_from_seconds(float_arg(args.at(0)))};
    }
    std::vector<float> lanes;
    lanes.reserve(args.size());
    for (const auto& arg : args) {
        lanes.push_back(float_arg(arg));
    }
    if (name == "vec2" && lanes.size() == 2) {
        return Value{vec2(lanes[0], lanes[1])};
    }
    if (name == "vec3" && lanes.size() == 3) {
        return Value{vec3(lanes[0], lanes[1], lanes[2])};
    }
    if (name == "quat" && lanes.size() == 4) {
        return Value{runtime::Quat{.x = lanes[0], .y = lanes[1], .z = lanes[2], .w = lanes[3]}};
    }
    if (name == "color" && lanes.size() == 4) {
        return Value{color_from_components(lanes[0], lanes[1], lanes[2], lanes[3])};
    }
    fail(call.location, "`" + name + "` with " + std::to_string(args.size()) + " arguments");
}

NativeContext Machine::native_context() {
    return NativeContext{
        .button =
            [this](const SymbolId& input) {
                const auto found = buttons_.find(make_canonical_id(input));
                return found == buttons_.end() ? ButtonState{} : found->second;
            },
        .field =
            [this](std::uint64_t entity, const std::string& name, const std::string& field) {
                const auto* trait = index_.find_trait(name);
                return trait != nullptr && world_.has(entity, trait->index)
                           ? std::optional{read_place(
                                 {.entity = entity, .trait = trait->index, .field = field_index(trait->index, field)})}
                           : std::nullopt;
            },
        .rank   = [this](std::uint64_t entity) { return world_.rank(entity); },
        .screen = screen_,
        .mouse  = mouse_};
}

Value Machine::call_function(Frame& caller, const SymbolId& func, const CallExpr& call) {
    const auto* resolved = index_.func(func);
    if (resolved->is_extern) {
        std::vector<Value> args;
        args.reserve(resolved->params.size());
        for (std::size_t position = 0; position < resolved->params.size(); ++position) {
            const auto* given = argument(call, position, resolved->params[position].name);
            args.push_back(coerce(evaluate(caller, *given), resolved->params[position].type));
        }
        return find_native(func)(args, native_context());
    }
    const auto* node = index_.func_node(func);
    Frame callee;
    for (std::size_t position = 0; position < resolved->params.size(); ++position) {
        const auto& param = resolved->params[position];
        const auto* given = argument(call, position, param.name);
        if (param.type.kind == TypeKind::TraitRef) {
            callee.trait_params.emplace(param.name, trait_argument(caller, *given, *param.type.symbol_id));
        } else {
            callee.locals.emplace(param.name, coerce(evaluate(caller, *given), param.type));
        }
    }
    run_body(callee, node->body);
    auto returned = callee.returned.value_or(Value{});
    return resolved->return_type.has_value() ? coerce(std::move(returned), *resolved->return_type) : returned;
}

Value Machine::text_format(Frame& frame, const CallExpr& call) {
    std::vector<Value> args;
    args.reserve(call.args.size());
    for (const auto& arg : call.args | std::views::drop(1)) {
        args.push_back(evaluate(frame, *arg));
    }
    auto text = format_text(evaluate(frame, *call.args.front()).as<std::string>(), args);
    if (!text.has_value()) {
        fail(call.location, "`text.format` of an entity or asset handle");
    }
    return Value{*std::move(text)};
}

Value Machine::call(Frame& frame, const CallExpr& call) {
    if (index_.is_text_format(call)) {
        return text_format(frame, call);
    }
    if (call.resolved_struct_id.has_value()) {
        return construct(frame, call, *call.resolved_struct_id);
    }
    if (const auto callee = index_.callee(call); callee.has_value()) {
        return call_function(frame, *callee, call);
    }
    const auto* ident = std::get_if<IdentExpr>(&call.callee->expr);
    if (ident == nullptr) {
        fail(call.location, "a call the interpreter cannot resolve");
    }
    return builtin(frame, ident->name, call);
}

Value Machine::binary(Frame& frame, const BinaryExpr& binary) {
    if (binary.op == "and") {
        return Value{evaluate(frame, *binary.left).as<bool>() && evaluate(frame, *binary.right).as<bool>()};
    }
    if (binary.op == "or") {
        return Value{evaluate(frame, *binary.left).as<bool>() || evaluate(frame, *binary.right).as<bool>()};
    }
    const auto left  = evaluate(frame, *binary.left);
    const auto right = evaluate(frame, *binary.right);
    if (binary.op == "==") {
        return Value{language_equal(left, right)};
    }
    if (binary.op == "!=") {
        return Value{!language_equal(left, right)};
    }
    if (is_comparison(binary.op)) {
        return Value{ordered(binary.op, left, right)};
    }
    return arithmetic(binary.op, left, right);
}

Value Machine::unary(Frame& frame, const UnaryExpr& unary) {
    if (unary.op == "not") {
        return Value{!evaluate(frame, *unary.operand).as<bool>()};
    }
    const auto* literal = std::get_if<LiteralExpr>(&unary.operand->expr);
    if (literal != nullptr && literal->kind == LiteralExpr::Kind::Int) {
        return Value{static_cast<int>(static_cast<std::uint32_t>(-integer_literal(literal->value)))};
    }
    return negated(evaluate(frame, *unary.operand));
}

Value Machine::evaluate(Frame& frame, const ExprNode& expr) {
    return std::visit(
        [&]<typename Node>(const Node& node) -> Value {
            if constexpr (std::is_same_v<Node, LiteralExpr>) {
                return literal_value(node);
            } else if constexpr (std::is_same_v<Node, IdentExpr>) {
                return identifier(frame, expr, node);
            } else if constexpr (std::is_same_v<Node, SelfExpr>) {
                return Value{EntityValue{.issue = frame.row}};
            } else if constexpr (std::is_same_v<Node, BinaryExpr>) {
                return binary(frame, node);
            } else if constexpr (std::is_same_v<Node, UnaryExpr>) {
                return unary(frame, node);
            } else if constexpr (std::is_same_v<Node, CallExpr>) {
                return call(frame, node);
            } else if constexpr (std::is_same_v<Node, MemberExpr>) {
                return member(frame, expr, node);
            } else if constexpr (std::is_same_v<Node, IfExpr>) {
                return evaluate(frame, evaluate(frame, *node.condition).template as<bool>() ? *node.then_expr : *node.else_expr);
            } else if constexpr (std::is_same_v<Node, MatchExpr>) {
                return match_value(frame, node);
            } else if constexpr (std::is_same_v<Node, ListExpr>) {
                ListValue elements;
                for (const auto& element : node.elements) {
                    elements.push_back(evaluate(frame, *element));
                }
                return make_list(std::move(elements));
            } else if constexpr (std::is_same_v<Node, SpawnExpr>) {
                return Value{EntityValue{.issue = spawn(frame, node.resolved_template_id, node.arguments, node.overrides, node.child_overrides)}};
            } else if constexpr (std::is_same_v<Node, RelationTestExpr>) {
                const auto end = [&](const std::unique_ptr<ExprNode>& argument) -> std::optional<std::uint64_t> {
                    if (argument == nullptr || is_wildcard_pattern(*argument)) {
                        return std::nullopt;
                    }
                    return handle_of(evaluate(frame, *argument));
                };
                return Value{related(*index_.relation(node.relation), end(node.from), end(node.to))};
            } else if constexpr (std::is_same_v<Node, TraitAccessExpr>) {
                if (expr.field_read.has_value() && expr.field_read->field.has_value()) {
                    return read_place(read_place_of(frame, expr, *expr.field_read));
                }
                fail(node.location, "a whole-trait read");
            } else {
                fail(node.location, "an expression outside the interpreter's fragment");
            }
        },
        expr.expr);
}

}  // namespace cactus::interp
