#pragma once

#include "fake_raylib/headless_frame_driver.hpp"

#include <algorithm>
#include <iostream>
#include <string>
#include <string_view>

// Modes: `stable` and `swap` run a pair with no declared order; `ordered` and `reverse` declare it.
struct OrderProbe {
    bool reverse;
    bool ordered;
    bool swap;

    OrderProbe(int argc, char** argv)
        : reverse(argc == 2 && std::string_view(argv[1]) == "reverse")
        , ordered(reverse || (argc == 2 && std::string_view(argv[1]) == "ordered"))
        , swap(ordered || (argc == 2 && std::string_view(argv[1]) == "swap")) {}

    [[nodiscard]] bool reversed() const {
        return ordered ? reverse : swap;
    }

    // `first` and `second` name the two results.
    [[nodiscard]] std::string label(std::string_view first, std::string_view second) const {
        return (ordered ? "declared: " : "undeclared: ") + std::string(reversed() ? second : first);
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
