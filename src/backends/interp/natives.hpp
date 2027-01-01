#pragma once

#include "backends/interp/value.hpp"
#include "frontend/ast.hpp"

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace cactus::interp {

// A button's answers for one activation.
struct ButtonState {
    bool pressed  = false;
    bool down     = false;
    bool released = false;
};

// What a native may observe besides its arguments.
struct NativeContext {
    std::function<ButtonState(const SymbolId& input)> button;
    // A trait's field on a live entity that carries it, by the trait's canonical id.
    std::function<std::optional<Value>(std::uint64_t entity, const std::string& trait, const std::string& field)> field;
    std::function<std::uint64_t(std::uint64_t entity)> rank;  // grows with the creation order
    Vector2 screen{};
    Vector2 mouse{};
};

using Native = Value (*)(std::span<const Value> args, const NativeContext& context);

// The reference implementation of an `extern func`, by symbol; null when the interpreter has none.
// Each calls the same runtime function the native backend calls.
[[nodiscard]] Native find_native(const SymbolId& func);

// `std.text.format`: each replacement field formatted like the native backend's `std::format` over the
// same C++ value. Empty when an argument is not an `int`, `float`, `bool` or `string`.
[[nodiscard]] std::optional<std::string> format_text(std::string_view pattern, std::span<const Value> args);

}  // namespace cactus::interp
