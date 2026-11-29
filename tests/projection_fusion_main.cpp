// Plays the projection fusion fixture and writes, per frame, the world digest and
// what each drawing rule drew, so a fused build can be compared with a stored one.
#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP

#include "fake_raylib/fake_raylib.hpp"
#include "fake_raylib/headless_frame_driver.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <print>
#include <variant>
#include <vector>

namespace {

namespace backend = cactus::runtime::entt_backend;

constexpr int kFrames = 10;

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
        for (int frame = 0; frame < kFrames; ++frame) {
            cactus_raylib_fake::clear_call_log();
            cactus_headless_test::drive_frame(registry);
            out << "frame " << frame << " world " << backend::generated_world_digest(registry) << '\n';
            auto draws = backend::render_debug_state().drawing_rule_draws;
            std::ranges::sort(draws, {}, &backend::RenderDebugState::DrawingRuleDraws::rule);
            for (const auto& draw : draws) {
                out << "  " << draw.rule << " rows " << draw.rows << " calls " << draw.draw_calls << " digest "
                    << draw.digest << '\n';
            }
            for (const auto& call : cactus_raylib_fake::call_log()) {
                if (const auto* label = std::get_if<cactus_raylib_fake::RecordedDrawTextPro>(&call)) {
                    out << "  text " << label->text << " at " << label->position.x << ' ' << label->position.y
                        << " turn " << label->rotation << " size " << label->fontSize << " tint "
                        << int{label->tint.r} << ' ' << int{label->tint.g} << ' ' << int{label->tint.b} << ' '
                        << int{label->tint.a} << '\n';
                }
            }
        }
        cactus_headless_test::dispatch_unload_event(registry);
    }
    return out.good() ? 0 : 1;
}
