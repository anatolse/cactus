// Plays the storage order fixture and writes, per frame, the world digest, what
// each drawing rule drew, and the numbers of the sprites the game rules drew in
// draw order, so a build that walks storage can be compared with one that sorts.
#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP

#include "fake_raylib/fake_raylib.hpp"
#include "fake_raylib/headless_frame_driver.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <print>
#include <vector>

namespace {

namespace backend = cactus::runtime::entt_backend;

constexpr int kFrames = 10;

// Each game rule's record starts with the drawn position; a sprite's number is its x / 10.
void write_numbers(std::ofstream& out, const backend::RenderDebugState::DrawingRuleDraws& draw) {
    out << "  " << draw.rule << " order";
    if (draw.stride <= 0) {
        out << '\n';
        return;
    }
    const auto stride = static_cast<std::size_t>(draw.stride);
    for (std::size_t offset = 0; offset + stride <= draw.records.size(); offset += stride) {
        float x = 0.0F;
        std::memcpy(&x, draw.records.data() + offset, sizeof(x));
        out << ' ' << std::lround(x / 10.0F);
    }
    out << '\n';
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::println(stderr, "usage: {} <output file>", argv[0]);
        return 2;
    }
    cactus_raylib_fake::reset();
    cactus_raylib_fake::set_window_ready(true);
    backend::drawing_rule_digests() = true;
    std::ofstream out(argv[1]);
    {
        entt::registry registry;
        cactus_headless_test::init_and_load(registry);
        for (int frame = 1; frame <= kFrames; ++frame) {
            cactus_headless_test::drive_frame(registry);
            out << "frame " << frame << " world " << backend::generated_world_digest(registry) << '\n';
            auto draws = backend::render_debug_state().drawing_rule_draws;
            std::ranges::sort(draws, {}, &backend::RenderDebugState::DrawingRuleDraws::rule);
            for (const auto& draw : draws) {
                out << "  " << draw.rule << " rows " << draw.rows << " calls " << draw.draw_calls << " digest "
                    << draw.digest << '\n';
                if (draw.rule == "DrawInOrder" || draw.rule == "DrawByLayer") {
                    write_numbers(out, draw);
                }
            }
        }
        cactus_headless_test::dispatch_unload_event(registry);
    }
    return out.good() ? 0 : 1;
}
