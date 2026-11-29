#pragma once

// What drawing rules drew in the last frame, from the runtime's render debug state.
// Include after the generated translation unit.

#include <algorithm>
#include <string_view>

namespace cactus_headless_test {

struct DrawingRuleDraws {
    int rows       = -1;
    int draw_calls = -1;
};

// A rule that did not draw this frame reads as -1 rows and calls.
inline DrawingRuleDraws drawing_rule_draws(std::string_view rule) {
    const auto& all  = cactus::runtime::entt_backend::render_debug_state().drawing_rule_draws;
    const auto found = std::ranges::find(all, rule, &cactus::runtime::entt_backend::RenderDebugState::DrawingRuleDraws::rule);
    return found == all.end() ? DrawingRuleDraws{} : DrawingRuleDraws{.rows = found->rows, .draw_calls = found->draw_calls};
}

inline int drawing_rule_rows(std::string_view rule) {
    return drawing_rule_draws(rule).rows;
}

}  // namespace cactus_headless_test
