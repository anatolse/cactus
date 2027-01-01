#include "backends/interp/natives.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <format>
#include <map>
#include <string>
#include <type_traits>
#include <variant>

namespace cactus::interp {

namespace {

namespace math   = runtime::stdlib::math;
namespace random = runtime::stdlib::random;

using Args = std::span<const Value>;

float f(const Value& value) {
    return value.as<float>();
}
Vector2 v2(const Value& value) {
    return value.as<Vector2>();
}
Vector3 v3(const Value& value) {
    return value.as<Vector3>();
}
runtime::Quat q(const Value& value) {
    return value.as<runtime::Quat>();
}

int struct_int(const Value& value, const char* field) {
    return struct_field(*value.as<std::shared_ptr<const StructValue>>(), field)->as<int>();
}
float struct_float(const Value& value, const char* field) {
    return struct_field(*value.as<std::shared_ptr<const StructValue>>(), field)->as<float>();
}

random::Rng rng(const Value& value) {
    return random::Rng{.state = struct_int(value, "state")};
}
Value rng_value(random::Rng value) {
    return make_struct("std.random.Rng", {{"state", Value{value.state}}});
}
random::Uniform uniform(const Value& value) {
    return random::Uniform{.lo = struct_float(value, "lo"), .hi = struct_float(value, "hi")};
}
random::UniformInt uniform_int(const Value& value) {
    return random::UniformInt{.lo = struct_int(value, "lo"), .hi = struct_int(value, "hi")};
}
random::Normal normal(const Value& value) {
    return random::Normal{.mean = struct_float(value, "mean"), .stddev = struct_float(value, "stddev")};
}

ButtonState button(Args a, const NativeContext& context) {
    return context.button(a[0].as<InputValue>().input);
}

template <typename Vector>
Value world_position(Args a, const NativeContext& context, const std::string& module) {
    return context.field(a[0].as<EntityValue>().issue, module + ".WorldTransform", "position")
        .value_or(Value{Vector{}});
}

const std::map<std::string, Native>& natives() {
    static const std::map<std::string, Native> table{
        {"std.core.older",
         +[](Args a, const NativeContext& c) {
             return Value{c.rank(a[0].as<EntityValue>().issue) < c.rank(a[1].as<EntityValue>().issue)};
         }},
        {"std.math.lerp", +[](Args a, const NativeContext&) { return Value{math::lerp(f(a[0]), f(a[1]), f(a[2]))}; }},
        {"std.math.clamp", +[](Args a, const NativeContext&) { return Value{math::clamp(f(a[0]), f(a[1]), f(a[2]))}; }},
        {"std.math.abs", +[](Args a, const NativeContext&) { return Value{math::abs(f(a[0]))}; }},
        {"std.math.min", +[](Args a, const NativeContext&) { return Value{math::min(f(a[0]), f(a[1]))}; }},
        {"std.math.max", +[](Args a, const NativeContext&) { return Value{math::max(f(a[0]), f(a[1]))}; }},
        {"std.math.sqrt", +[](Args a, const NativeContext&) { return Value{math::sqrt(f(a[0]))}; }},
        {"std.math.sin", +[](Args a, const NativeContext&) { return Value{math::sin(f(a[0]))}; }},
        {"std.math.cos", +[](Args a, const NativeContext&) { return Value{math::cos(f(a[0]))}; }},
        {"std.math.radians", +[](Args a, const NativeContext&) { return Value{math::radians(f(a[0]))}; }},
        {"std.math.degrees", +[](Args a, const NativeContext&) { return Value{math::degrees(f(a[0]))}; }},
        {"std.math.atan2", +[](Args a, const NativeContext&) { return Value{math::atan2(f(a[0]), f(a[1]))}; }},
        {"std.math.floor", +[](Args a, const NativeContext&) { return Value{math::floor(f(a[0]))}; }},
        {"std.math.ceil", +[](Args a, const NativeContext&) { return Value{math::ceil(f(a[0]))}; }},
        {"std.math.round", +[](Args a, const NativeContext&) { return Value{math::round(f(a[0]))}; }},
        {"std.math.pow", +[](Args a, const NativeContext&) { return Value{math::pow(f(a[0]), f(a[1]))}; }},
        {"std.math.vec2.length", +[](Args a, const NativeContext&) { return Value{math::vec2::length(v2(a[0]))}; }},
        {"std.math.vec2.normalize",
         +[](Args a, const NativeContext&) { return Value{math::vec2::normalize(v2(a[0]))}; }},
        {"std.math.vec2.dot", +[](Args a, const NativeContext&) { return Value{math::vec2::dot(v2(a[0]), v2(a[1]))}; }},
        {"std.math.vec2.lerp",
         +[](Args a, const NativeContext&) { return Value{math::vec2::lerp(v2(a[0]), v2(a[1]), f(a[2]))}; }},
        {"std.math.vec2.distance",
         +[](Args a, const NativeContext&) { return Value{math::vec2::distance(v2(a[0]), v2(a[1]))}; }},
        {"std.math.vec2.angle", +[](Args a, const NativeContext&) { return Value{math::vec2::angle(v2(a[0]))}; }},
        {"std.math.vec2.clamp",
         +[](Args a, const NativeContext&) { return Value{math::vec2::clamp(v2(a[0]), v2(a[1]), v2(a[2]))}; }},
        {"std.math.vec2.rotate",
         +[](Args a, const NativeContext&) { return Value{math::vec2::rotate(v2(a[0]), f(a[1]))}; }},
        {"std.math.vec3.length", +[](Args a, const NativeContext&) { return Value{math::vec3::length(v3(a[0]))}; }},
        {"std.math.vec3.normalize",
         +[](Args a, const NativeContext&) { return Value{math::vec3::normalize(v3(a[0]))}; }},
        {"std.math.vec3.dot", +[](Args a, const NativeContext&) { return Value{math::vec3::dot(v3(a[0]), v3(a[1]))}; }},
        {"std.math.vec3.cross",
         +[](Args a, const NativeContext&) { return Value{math::vec3::cross(v3(a[0]), v3(a[1]))}; }},
        {"std.math.vec3.lerp",
         +[](Args a, const NativeContext&) { return Value{math::vec3::lerp(v3(a[0]), v3(a[1]), f(a[2]))}; }},
        {"std.math.vec3.distance",
         +[](Args a, const NativeContext&) { return Value{math::vec3::distance(v3(a[0]), v3(a[1]))}; }},
        {"std.math.vec3.reflect",
         +[](Args a, const NativeContext&) { return Value{math::vec3::reflect(v3(a[0]), v3(a[1]))}; }},
        {"std.math.vec3.clamp",
         +[](Args a, const NativeContext&) { return Value{math::vec3::clamp(v3(a[0]), v3(a[1]), v3(a[2]))}; }},
        {"std.math.vec3.rotate",
         +[](Args a, const NativeContext&) { return Value{math::vec3::rotate(v3(a[0]), v3(a[1]), f(a[2]))}; }},
        {"std.math.quat.identity", +[](Args, const NativeContext&) { return Value{math::quat::identity()}; }},
        {"std.math.quat.from_euler",
         +[](Args a, const NativeContext&) { return Value{math::quat::from_euler(f(a[0]), f(a[1]), f(a[2]))}; }},
        {"std.math.quat.from_axis_angle",
         +[](Args a, const NativeContext&) { return Value{math::quat::from_axis_angle(v3(a[0]), f(a[1]))}; }},
        {"std.math.quat.forward", +[](Args a, const NativeContext&) { return Value{math::quat::forward(q(a[0]))}; }},
        {"std.math.quat.right", +[](Args a, const NativeContext&) { return Value{math::quat::right(q(a[0]))}; }},
        {"std.math.quat.up", +[](Args a, const NativeContext&) { return Value{math::quat::up(q(a[0]))}; }},
        {"std.math.quat.rotate",
         +[](Args a, const NativeContext&) { return Value{math::quat::rotate(q(a[0]), v3(a[1]))}; }},
        {"std.math.quat.slerp",
         +[](Args a, const NativeContext&) { return Value{math::quat::slerp(q(a[0]), q(a[1]), f(a[2]))}; }},
        {"std.math.quat.multiply",
         +[](Args a, const NativeContext&) { return Value{math::quat::multiply(q(a[0]), q(a[1]))}; }},
        {"std.math.quat.inverse", +[](Args a, const NativeContext&) { return Value{math::quat::inverse(q(a[0]))}; }},
        {"std.math.quat.normalize",
         +[](Args a, const NativeContext&) { return Value{math::quat::normalize(q(a[0]))}; }},
        {"std.math.quat.dot", +[](Args a, const NativeContext&) { return Value{math::quat::dot(q(a[0]), q(a[1]))}; }},
        {"std.math.quat.compose",
         +[](Args a, const NativeContext&) { return Value{math::quat::compose(q(a[0]), q(a[1]))}; }},
        {"std.math.quat.rotate_local",
         +[](Args a, const NativeContext&) { return Value{math::quat::rotate_local(q(a[0]), q(a[1]))}; }},
        {"std.math.quat.rotate_world",
         +[](Args a, const NativeContext&) { return Value{math::quat::rotate_world(q(a[0]), q(a[1]))}; }},
        {"std.math.quat.same_rotation",
         +[](Args a, const NativeContext&) { return Value{math::quat::same_rotation(q(a[0]), q(a[1]), f(a[2]))}; }},
        {"std.random.seeded", +[](Args a, const NativeContext&) { return rng_value(random::seeded(a[0].as<int>())); }},
        {"std.random.uniform",
         +[](Args a, const NativeContext&) {
             const auto d = random::uniform(f(a[0]), f(a[1]));
             return make_struct("std.random.Uniform", {{"lo", Value{d.lo}}, {"hi", Value{d.hi}}});
         }},
        {"std.random.uniform_int",
         +[](Args a, const NativeContext&) {
             const auto d = random::uniform_int(a[0].as<int>(), a[1].as<int>());
             return make_struct("std.random.UniformInt", {{"lo", Value{d.lo}}, {"hi", Value{d.hi}}});
         }},
        {"std.random.normal",
         +[](Args a, const NativeContext&) {
             const auto d = random::normal(f(a[0]), f(a[1]));
             return make_struct("std.random.Normal", {{"mean", Value{d.mean}}, {"stddev", Value{d.stddev}}});
         }},
        {"std.random.advance", +[](Args a, const NativeContext&) { return rng_value(random::advance(rng(a[0]))); }},
        {"std.random.sample",
         +[](Args a, const NativeContext&) { return Value{random::sample(rng(a[0]), uniform(a[1]))}; }},
        {"std.random.sample_int",
         +[](Args a, const NativeContext&) { return Value{random::sample_int(rng(a[0]), uniform_int(a[1]))}; }},
        {"std.random.sample_normal",
         +[](Args a, const NativeContext&) { return Value{random::sample_normal(rng(a[0]), normal(a[1]))}; }},
        {"std.random.chance", +[](Args a, const NativeContext&) { return Value{random::chance(rng(a[0]), f(a[1]))}; }},
        {"std.random.palette_color",
         +[](Args a, const NativeContext&) { return Value{random::palette_color(a[0].as<int>())}; }},
        {"std.input.pressed", +[](Args a, const NativeContext& c) { return Value{button(a, c).pressed}; }},
        {"std.input.down", +[](Args a, const NativeContext& c) { return Value{button(a, c).down}; }},
        // No key bound to an axis is ever held.
        {"std.input.axis", +[](Args, const NativeContext&) { return Value{0.0F}; }},
        {"std.input.mouse_position", +[](Args, const NativeContext& c) { return Value{c.mouse}; }},
        {"std.transform.flat.world_position",
         +[](Args a, const NativeContext& c) { return world_position<Vector2>(a, c, "std.transform.flat"); }},
        {"std.transform.volume.world_position",
         +[](Args a, const NativeContext& c) { return world_position<Vector3>(a, c, "std.transform.volume"); }},
        {"std.input.released", +[](Args a, const NativeContext& c) { return Value{button(a, c).released}; }},
    };
    return table;
}

std::optional<std::string> format_field(const Value& value, const std::string& spec) {
    return std::visit(
        [&spec]<typename T>(const T& scalar) -> std::optional<std::string> {
            if constexpr (std::is_same_v<T, int> || std::is_same_v<T, float> || std::is_same_v<T, bool> ||
                          std::is_same_v<T, std::string>) {
                return std::vformat(spec, std::make_format_args(scalar));
            } else {
                return std::nullopt;
            }
        },
        value.data);
}

}  // namespace

Native find_native(const SymbolId& func) {
    const auto found = natives().find(make_canonical_id(func));
    return found == natives().end() ? nullptr : found->second;
}

std::optional<std::string> format_text(std::string_view pattern, std::span<const Value> args) {
    std::string text;
    std::size_t automatic = 0;
    for (std::size_t at = 0; at < pattern.size(); ++at) {
        const char glyph = pattern[at];
        if ((glyph == '{' || glyph == '}') && at + 1 < pattern.size() && pattern[at + 1] == glyph) {
            text += glyph;
            ++at;
            continue;
        }
        if (glyph != '{') {
            text += glyph;
            continue;
        }
        const auto close    = pattern.find('}', at);
        const auto field    = pattern.substr(at + 1, close - at - 1);
        const auto colon    = field.find(':');
        const auto position = field.substr(0, colon);
        std::size_t index   = automatic++;
        std::from_chars(position.data(), position.data() + position.size(), index);
        const auto piece = format_field(args[index], colon == std::string_view::npos
                                                         ? std::string{"{}"}
                                                         : "{" + std::string{field.substr(colon)} + "}");
        if (!piece.has_value()) {
            return std::nullopt;
        }
        text += *piece;
        at = close;
    }
    return text;
}

}  // namespace cactus::interp
