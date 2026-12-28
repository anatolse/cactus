#pragma once

#include "fake_raylib/headless_frame_driver.hpp"

#include <algorithm>
#include <iostream>
#include <string>
#include <string_view>

// Mode `ordered` runs the first rule first, `reverse` the second. The runner requests a swap, which
// an ordered pair ignores.
struct OrderProbe {
    bool reverse;

    OrderProbe(int argc, char** argv) : reverse(argc == 2 && std::string_view(argv[1]) == "reverse") {}

    [[nodiscard]] bool reversed() const {
        return reverse;
    }

    // `first` and `second` name the two results.
    [[nodiscard]] std::string label(std::string_view first, std::string_view second) const {
        return std::string(reverse ? second : first);
    }

    // Fails when the compiler left the pair unordered.
    bool dispatch(entt::registry& registry,
                  const cactus::runtime::entt_backend::LinearizationPair& pair,
                  auto event) const {
        namespace rt = cactus::runtime::entt_backend;
        rt::set_linearization_swap(pair, true);
        rt::generated_inject_external_event(event);
        rt::generated_drain_external_events(registry);
        return !std::ranges::contains(rt::linearization_pairs(), pair);
    }
};
