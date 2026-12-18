#pragma once

// Shared helpers for the generated-code performance benchmarks. Include after
// the generated translation unit, like fake_raylib/headless_frame_driver.hpp.
//
// Work counts are deterministic and checked in every build. Times are checked
// only in optimized, uninstrumented builds: absolute limits scale by
// CACTUS_PERF_SCALE, growth ratios never do.

#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace cactus_perf {

namespace backend = cactus::runtime::entt_backend;

constexpr int kWarmupFrames   = 5;
constexpr int kMeasuredFrames = 41;

[[nodiscard]] constexpr bool timing_enabled() {
#if defined(NDEBUG) && !defined(CACTUS_PERF_COVERAGE)
    return true;
#else
    return false;
#endif
}

[[nodiscard]] inline double time_scale() {
    std::string value;
#ifdef _WIN32
    char* buffer     = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&buffer, &size, "CACTUS_PERF_SCALE") == 0 && buffer != nullptr) {
        value = buffer;
    }
    std::free(buffer);  // NOLINT(cppcoreguidelines-no-malloc) -- _dupenv_s allocates with malloc
#else
    if (const char* found = std::getenv("CACTUS_PERF_SCALE")) {  // NOLINT(concurrency-mt-unsafe) -- read before frames run
        value = found;
    }
#endif
    const double scale = value.empty() ? 1.0 : std::strtod(value.c_str(), nullptr);
    return scale > 0.0 ? scale : 1.0;
}

// What one call of `step` did, by the runtime's work counters.
template <typename Step>
[[nodiscard]] backend::PerfCounters work_of(Step&& step) {
    const auto before = backend::perf_counters();
    std::forward<Step>(step)();
    const auto& after = backend::perf_counters();
    return {.commands         = after.commands - before.commands,
            .orderings        = after.orderings - before.orderings,
            .candidates       = after.candidates - before.candidates,
            .carrier_lookups  = after.carrier_lookups - before.carrier_lookups,
            .parallel_batches = after.parallel_batches - before.parallel_batches,
            .parallel_tasks   = after.parallel_tasks - before.parallel_tasks,
            .link_updates     = after.link_updates - before.link_updates,
            .lost_links       = after.lost_links - before.lost_links,
            .keep_runs        = after.keep_runs - before.keep_runs,
            .whole_keep_runs  = after.whole_keep_runs - before.whole_keep_runs,
            .commit_rounds    = after.commit_rounds - before.commit_rounds,
            .drawing_rows     = after.drawing_rows - before.drawing_rows,
            .drawing_quads    = after.drawing_quads - before.drawing_quads,
            .drawing_uniforms = after.drawing_uniforms - before.drawing_uniforms,
            .drawing_textures = after.drawing_textures - before.drawing_textures,
            .drawing_draw_calls = after.drawing_draw_calls - before.drawing_draw_calls,
            .drawing_passes   = after.drawing_passes - before.drawing_passes,
            .drawing_shader_loads = after.drawing_shader_loads - before.drawing_shader_loads,
            .repeat_passes    = after.repeat_passes - before.repeat_passes,
            .cell_rows        = after.cell_rows - before.cell_rows,
            .clamp_merges     = after.clamp_merges - before.clamp_merges,
            .clamp_settles    = after.clamp_settles - before.clamp_settles,
            .component_moves  = after.component_moves - before.component_moves,
            .domain_rows      = after.domain_rows - before.domain_rows,
            .color_conversions = after.color_conversions - before.color_conversions,
            .propagated_nodes  = after.propagated_nodes - before.propagated_nodes,
            .view_selections   = after.view_selections - before.view_selections,
            .projection_resets  = after.projection_resets - before.projection_resets,
            .projections        = after.projections - before.projections,
            .key_sorts          = after.key_sorts - before.key_sorts,
            .handler_rows       = after.handler_rows - before.handler_rows,
            .change_keys        = after.change_keys - before.change_keys,
            .index_rebuilds     = after.index_rebuilds - before.index_rebuilds,
            .maintained_row_updates = after.maintained_row_updates - before.maintained_row_updates};
}

// Rows unary passes visited: a keep counts each as a candidate, a handler as a domain row.
[[nodiscard]] inline std::uint64_t unary_rows(const backend::PerfCounters& work) {
    return work.candidates + work.domain_rows;
}

// Median milliseconds per call of `step`, after a warm-up.
template <typename Step>
[[nodiscard]] double median_ms(Step& step, int warmup = kWarmupFrames, int frames = kMeasuredFrames) {
    for (int frame = 0; frame < warmup; ++frame) {
        step();
    }
    std::vector<double> samples;
    samples.reserve(static_cast<std::size_t>(frames));
    for (int frame = 0; frame < frames; ++frame) {
        const auto start = std::chrono::steady_clock::now();
        step();
        const auto stop = std::chrono::steady_clock::now();
        samples.push_back(std::chrono::duration<double, std::milli>(stop - start).count());
    }
    std::ranges::sort(samples);
    return samples[samples.size() / 2];
}

struct TimeLimits {
    double base_ms = 0.0;  // at size N, before CACTUS_PERF_SCALE
    double growth  = 0.0;  // t(2N) / t(N)
};

inline void skip_unless_timed() {
    if (!timing_enabled()) {
        SKIP("time limits run only in optimized builds without coverage");
    }
}

// Checks the median frame of `base_step` (size N) and `double_step` (size 2N) against `limits`.
template <typename BaseStep, typename DoubleStep>
void require_frame_times(BaseStep&& base_step, DoubleStep&& double_step, const TimeLimits& limits) {
    const double base_ms   = median_ms(base_step);
    const double double_ms = median_ms(double_step);
    INFO("t(N) = " << base_ms << " ms, t(2N) = " << double_ms << " ms, ratio = " << double_ms / base_ms);
    CHECK(base_ms <= limits.base_ms * time_scale());
    CHECK(double_ms / base_ms <= limits.growth);
}

// Entities of view `T...`, oldest first.
template <typename... T>
[[nodiscard]] std::vector<entt::entity> oldest_first(entt::registry& registry) {
    return backend::creation_ordered(registry, registry.view<T...>());
}

// Brings a registry to its first frame with `set_size` applied between the
// project's load and its `on load` handlers, so the load spawns that size.
template <typename SetSize>
void load_sized(entt::registry& registry, SetSize&& set_size) {
    backend::generated_init_project(registry);
    backend::generated_load_project(registry);
    std::forward<SetSize>(set_size)(registry);
    cactus_headless_test::dispatch_load_event(registry);
}

}  // namespace cactus_perf
