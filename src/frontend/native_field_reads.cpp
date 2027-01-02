#include "frontend/native_field_reads.hpp"

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace cactus {

bool native_observes_world(std::string_view module, std::string_view function) {
    return module == "std.transform" || module.starts_with("std.transform.") ||
           (module == "std.ui" && function == "stacking_order");
}

namespace {

using NativeFieldReadTable = std::map<std::string, std::vector<NativeFieldRead>, std::less<>>;

const NativeFieldReadTable& native_field_read_table() {
    // Parent.parent is `let` and changes only at commit, so a walk of the hierarchy lists no read of it.
    static const NativeFieldReadTable table{
        {"std.transform.flat.world_position",
         {{.module = "std.transform.flat", .trait = "WorldTransform", .field = "position"}}},
        {"std.transform.volume.world_position",
         {{.module = "std.transform.volume", .trait = "WorldTransform", .field = "position"}}},
        {"std.ui.stacking_order", {{.module = "std.ui", .trait = "Node", .field = "z_index"}}},
    };
    return table;
}

}  // namespace

const std::vector<NativeFieldRead>* native_field_reads(std::string_view canonical) {
    const auto& table = native_field_read_table();
    const auto found  = table.find(canonical);
    return found == table.end() ? nullptr : &found->second;
}

std::vector<std::string_view> summarized_natives() {
    std::vector<std::string_view> natives;
    for (const auto& entry : native_field_read_table()) {
        natives.emplace_back(entry.first);
    }
    return natives;
}

bool native_is_world_scan(std::string_view canonical) {
    return canonical == "std.physics.flat.query_cast_nearest" ||
           canonical == "std.physics.flat.query_overlap_deepest" || canonical == "std.physics.flat.query_overlap_all";
}

}  // namespace cactus
