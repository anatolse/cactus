#include "backends/interp/value.hpp"
#include "common/value_text.hpp"

#include <bit>

namespace cactus::interp {

namespace {

bool floats_equal(float a, float b) {
    return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b);
}

}  // namespace

bool values_equal(const Value& a, const Value& b) {
    if (a.data.index() != b.data.index()) {
        return false;
    }
    return std::visit(
        [&b]<typename T>(const T& left) -> bool {
            const auto& right = std::get<T>(b.data);
            if constexpr (std::is_same_v<T, float>) {
                return floats_equal(left, right);
            } else if constexpr (std::is_same_v<T, Vector2>) {
                return floats_equal(left.x, right.x) && floats_equal(left.y, right.y);
            } else if constexpr (std::is_same_v<T, Vector3>) {
                return floats_equal(left.x, right.x) && floats_equal(left.y, right.y) && floats_equal(left.z, right.z);
            } else if constexpr (std::is_same_v<T, runtime::Quat>) {
                return floats_equal(left.x, right.x) && floats_equal(left.y, right.y) &&
                       floats_equal(left.z, right.z) && floats_equal(left.w, right.w);
            } else if constexpr (std::is_same_v<T, CactusColor>) {
                return floats_equal(left.r, right.r) && floats_equal(left.g, right.g) &&
                       floats_equal(left.b, right.b) && floats_equal(left.a, right.a);
            } else if constexpr (std::is_same_v<T, std::shared_ptr<const StructValue>>) {
                return left->fields.size() == right->fields.size() &&
                       std::ranges::equal(left->fields, right->fields, [](const auto& x, const auto& y) {
                           return x.first == y.first && values_equal(x.second, y.second);
                       });
            } else if constexpr (std::is_same_v<T, std::shared_ptr<const ListValue>>) {
                return std::ranges::equal(*left, *right, values_equal);
            } else if constexpr (std::is_same_v<T, std::monostate>) {
                return true;
            } else {
                return left == right;
            }
        },
        a.data);
}

Value make_struct(std::string type_name, std::vector<std::pair<std::string, Value>> fields) {
    return Value{std::make_shared<const StructValue>(
        StructValue{.type_name = std::move(type_name), .fields = std::move(fields)})};
}

Value make_list(ListValue elements) {
    return Value{std::make_shared<const ListValue>(std::move(elements))};
}

const Value* struct_field(const StructValue& value, const std::string& field) {
    const auto found = std::ranges::find(value.fields, field, &std::pair<std::string, Value>::first);
    return found == value.fields.end() ? nullptr : &found->second;
}

Value with_struct_field(const StructValue& value, const std::string& field, Value replacement) {
    auto fields      = value.fields;
    const auto found = std::ranges::find(fields, field, &std::pair<std::string, Value>::first);
    if (found != fields.end()) {
        found->second = std::move(replacement);
    }
    return make_struct(value.type_name, std::move(fields));
}

namespace {

using Identity = std::function<std::string(std::uint64_t)>;

struct ValueText {
    const Identity* identity;

    std::string operator()(std::monostate /*unused*/) const { return "void"; }
    std::string operator()(bool v) const { return v ? "true" : "false"; }
    std::string operator()(int v) const { return std::to_string(v); }
    std::string operator()(float v) const { return value_text::exact_float(v); }
    std::string operator()(Vector2 v) const { return value_text::floats("vec2", {v.x, v.y}); }
    std::string operator()(Vector3 v) const { return value_text::floats("vec3", {v.x, v.y, v.z}); }
    std::string operator()(runtime::Quat v) const { return value_text::floats("quat", {v.x, v.y, v.z, v.w}); }
    std::string operator()(CactusColor v) const { return value_text::floats("color", {v.r, v.g, v.b, v.a}); }
    std::string operator()(Duration v) const { return value_text::duration(v); }
    std::string operator()(const std::string& v) const { return value_text::quoted(v); }
    std::string operator()(EntityValue v) const { return (*identity)(v.issue); }
    std::string operator()(const EnumValue& v) const { return make_canonical_id(v.enum_id) + "." + v.member; }
    std::string operator()(const InputValue& v) const { return make_canonical_id(v.input); }
    std::string operator()(const AssetValue& v) const {
        return value_text::asset(v.asset.has_value() ? make_canonical_id(*v.asset) : std::string{});
    }
    std::string operator()(const std::shared_ptr<const StructValue>& v) const {
        std::string text = v->type_name + "(";
        for (std::size_t i = 0; i < v->fields.size(); ++i) {
            text += (i == 0 ? "" : ", ") + v->fields[i].first + " = " + value_text(v->fields[i].second, *identity);
        }
        return text + ")";
    }
    std::string operator()(const std::shared_ptr<const ListValue>& v) const {
        std::string text = "[";
        for (std::size_t i = 0; i < v->size(); ++i) {
            text += (i == 0 ? "" : ", ") + value_text((*v)[i], *identity);
        }
        return text + "]";
    }
};

}  // namespace

std::string value_text(const Value& value, const std::function<std::string(std::uint64_t)>& identity) {
    return std::visit(ValueText{.identity = &identity}, value.data);
}

}  // namespace cactus::interp
