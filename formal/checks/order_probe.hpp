#pragma once

#include "fake_raylib/headless_frame_driver.hpp"

#include <algorithm>
#include <iostream>
#include <string_view>

struct OrderProbe {
    bool ordered;
    bool swap;

    OrderProbe(int argc, char** argv)
        : ordered(argc == 2 && (std::string_view(argv[1]) == "ordered" || std::string_view(argv[1]) == "delete-first"))
        , swap(ordered || (argc == 2 && std::string_view(argv[1]) == "swap")) {}

    [[nodiscard]] bool reversed() const {
        return swap && !ordered;
    }

    bool dispatch(entt::registry& registry,
                  const cactus::runtime::entt_backend::LinearizationPair& pair,
                  auto event) const {
        namespace rt = cactus::runtime::entt_backend;
        rt::set_linearization_swap(pair, swap);
        rt::generated_inject_external_event(event);
        rt::generated_drain_external_events(registry);
        return std::ranges::contains(rt::linearization_pairs(), pair) != ordered;
    }
};
