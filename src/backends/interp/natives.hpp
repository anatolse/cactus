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
    Vector2 screen{};
};

using Native = Value (*)(std::span<const Value> args, const NativeContext& context);

// The reference implementation of an `extern func`, by symbol; null when the interpreter has none.
// Each calls the same runtime function the native backend calls.
[[nodiscard]] Native find_native(const SymbolId& func);

// The `std.input` native a built-in `input.pressed(b)`, `input.down(b)` or `input.released(b)` call stands for.
[[nodiscard]] Native find_built_in_input(const CallExpr& call);

// `std.text.format`: each replacement field formatted like the native backend's `std::format` over the
// same C++ value. Empty when an argument is not an `int`, `float`, `bool` or `string`.
[[nodiscard]] std::optional<std::string> format_text(std::string_view pattern, std::span<const Value> args);

}  // namespace cactus::interp
