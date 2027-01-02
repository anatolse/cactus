#pragma once

#include <string_view>
#include <vector>

namespace cactus {

// One trait field a stdlib native reads; `trait` is local to `module`.
struct NativeFieldRead {
    std::string_view module;
    std::string_view trait;
    std::string_view field;

    friend bool operator==(const NativeFieldRead&, const NativeFieldRead&) = default;
};

// Whether a stdlib extern function observes the `world` effect domain.
[[nodiscard]] bool native_observes_world(std::string_view module, std::string_view function);

// The trait fields a stdlib extern function reads natively, by canonical id;
// null when no summary is declared.
[[nodiscard]] const std::vector<NativeFieldRead>* native_field_reads(std::string_view canonical);

// The canonical ids of every stdlib extern function with a field-read summary, sorted.
[[nodiscard]] std::vector<std::string_view> summarized_natives();

// Whether one call of a stdlib native visits every candidate entity, by canonical id.
[[nodiscard]] bool native_is_world_scan(std::string_view canonical);

}  // namespace cactus
