#include "frontend/native_result_ordering.hpp"

#include <array>
#include <functional>
#include <map>
#include <string>
#include <utility>

namespace cactus {

const NativeOrder* native_result_order(std::string_view canonical) {
    using enum NativeOrderKind;
    static const std::map<std::string, NativeOrder, std::less<>> table{
        {"std.query.children", {.kind = Creation}},
        {"std.query.parent", {.kind = Single}},
        {"std.query.hierarchy_preorder", {.kind = Hierarchy}},
        {"std.query.hierarchy_postorder", {.kind = Hierarchy}},
        {"std.physics.flat.query_cast_nearest", {.kind = Keyed, .name = "cast distance"}},
        {"std.physics.flat.query_overlap_deepest", {.kind = Keyed, .name = "overlap depth, deepest first"}},
        {"std.physics.flat.query_overlap_all", {.kind = Creation}},
        {"std.physics.volume.sweep", {.kind = Single}},
        {"std.pointer.top_target",
         {.kind = Keyed, .name = "window draw order, then flat priority or volume ray distance"}},
        {"std.editor.spawn_template", {.kind = Single}},
        {"std.editor.template_names", {.kind = Sequence, .name = "pub template declaration order"}},
        {"std.ui.RoutePointer", {.kind = Sequence, .name = "leave, enter, press, release, click"}},
        {"std.render.models.ModelAnimation", {.kind = Creation}},
        {"std.persistence.SaveRequested", {.kind = Sequence, .name = "arrival"}},
        {"std.persistence.RestoreRequested", {.kind = Sequence, .name = "arrival"}},
    };
    const auto found = table.find(canonical);
    return found == table.end() ? nullptr : &found->second;
}

bool native_sees_creation_order(std::string_view canonical) {
    const auto* order = native_result_order(canonical);
    if (order == nullptr) {
        return false;
    }
    switch (order->kind) {
        case NativeOrderKind::Creation:
        case NativeOrderKind::Hierarchy:
        case NativeOrderKind::Keyed:
            return true;
        case NativeOrderKind::Sequence:
        case NativeOrderKind::Single:
            return false;
    }
    std::unreachable();
}

std::span<const NativeConsumer> native_consumers() {
    static constexpr std::array consumers{
        NativeConsumer{.event = "std.persistence.SaveRequested", .effect = "persistence"},
        NativeConsumer{.event = "std.persistence.RestoreRequested", .effect = "persistence"},
    };
    return consumers;
}

}  // namespace cactus
