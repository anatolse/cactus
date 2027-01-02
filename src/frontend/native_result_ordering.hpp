#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace cactus {

// How a native function, emitter or consumer orders what it hands back.
enum class NativeOrderKind : std::uint8_t {
    Creation,  // stable creation order
    Keyed,     // `name` first, exact ties by stable creation order
    Sequence,  // the fixed sequence `name` describes
    Single,    // no choice to make: the arguments or the call decide the one entity
};

// A trait declared by the stdlib; `name` is local to `module`.
struct NativeTrait {
    std::string_view module;
    std::string_view name;
};

struct NativeOrder {
    NativeOrderKind kind = NativeOrderKind::Creation;
    std::string_view name;
    std::optional<NativeTrait> visits;  // carried by every entity the call visits; any entity when unset
};

// The declared order of a stdlib extern function, native emitter (by extern
// rule) or native consumer (by event), by canonical id; null when undeclared.
[[nodiscard]] const NativeOrder* native_result_order(std::string_view canonical);

// Whether the function's result can change when its matches were created in another order.
[[nodiscard]] bool native_sees_creation_order(std::string_view canonical);

// A stdlib event the runtime consumes itself, in arrival order, acting on `effect`.
struct NativeConsumer {
    std::string_view event;
    std::string_view effect;
};

[[nodiscard]] std::span<const NativeConsumer> native_consumers();

}  // namespace cactus
