#pragma once

#include "backends/interp/value.hpp"
#include "frontend/ast.hpp"

#include <functional>
#include <span>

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
};

using Native = Value (*)(std::span<const Value> args, const NativeContext& context);

// The reference implementation of an `extern func`, by symbol; null when the interpreter has none.
// Each calls the same runtime function the native backend calls.
[[nodiscard]] Native find_native(const SymbolId& func);

// The `std.input` native a built-in `input.pressed(b)`, `input.down(b)` or `input.released(b)` call stands for.
[[nodiscard]] Native find_built_in_input(const CallExpr& call);

}  // namespace cactus::interp
