#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string_view>
#include <utility>

namespace cactus::runtime::entt_backend {

// Work counts that performance regression tests check. Only headless test
// builds count; shipped games compile every call below to nothing.
struct PerfCounters {
    std::uint64_t commands         = 0;  // structural commands applied at commit
    std::uint64_t orderings        = 0;  // binding memberships sorted into creation order
    std::uint64_t candidates       = 0;  // tuples a pair pass, fold or row join checked
    std::uint64_t carrier_lookups  = 0;  // single-trait carriers found at the start of a commit round
    std::uint64_t parallel_batches = 0;  // batches that handed handlers to the worker pool
    std::uint64_t parallel_tasks   = 0;  // handlers handed to the worker pool
    std::uint64_t link_updates     = 0;  // holders a link index added or dropped
    std::uint64_t lost_links       = 0;  // holders marked because their link target was lost
    std::uint64_t keep_runs        = 0;  // keep rule passes run
    std::uint64_t whole_keep_runs  = 0;  // keep rule passes that evaluated their whole selection
    std::uint64_t commit_rounds    = 0;  // commit rounds that applied commands or ran keep rules
    std::uint64_t drawing_rows     = 0;  // domain rows a drawing rule's draw loop visited
    std::uint64_t drawing_quads    = 0;  // quads a drawing rule drew
    std::uint64_t drawing_uniforms = 0;  // shader values a drawing rule set
    std::uint64_t drawing_textures = 0;  // textures a drawing rule bound
    std::uint64_t drawing_draw_calls = 0;  // draw calls a drawing rule issued
    std::uint64_t drawing_passes   = 0;  // drawing rule passes begun, with or without rows
    std::uint64_t drawing_shader_loads = 0;  // drawing rule shaders prepared
    std::uint64_t repeat_passes    = 0;  // passes run by rules with `repeat:`
    std::uint64_t cell_rows        = 0;  // left cells a rule over cells visited
    std::uint64_t clamp_merges     = 0;  // deltas merged into a clamped field's exact pending value
    std::uint64_t clamp_settles    = 0;  // clamped pending values settled when an activation ended
    std::uint64_t component_moves  = 0;  // trait components constructed or destroyed in the registry
    std::uint64_t domain_rows      = 0;  // rows a unary rule's pass visited, before its row tests
    std::uint64_t color_conversions = 0;  // colors converted to 8-bit channels for a raylib call
    std::uint64_t propagated_nodes  = 0;  // entities a transform propagation looked at
    std::uint64_t view_selections   = 0;  // drawn entities tested against the active viewport's OnlyIn/Exclusive
    std::uint64_t projection_resets  = 0;  // projected components a reset dropped
    std::uint64_t projections        = 0;  // projected components stored or patched
    std::uint64_t key_sorts          = 0;  // row sets sorted by `order by:` keys
    std::uint64_t handler_rows       = 0;  // rows a phase handler's unary or pair pass ran its body for
    std::uint64_t change_keys        = 0;  // keys a change feed added to a reader's set
    std::uint64_t index_rebuilds     = 0;  // pair-binding indexes rebuilt from every member
    std::uint64_t index_visits       = 0;  // members an equality index walked past to take its changes
    std::uint64_t maintained_row_updates = 0;  // entities a held row list rechecked when it took its changes

    PerfCounters& operator+=(const PerfCounters& other) noexcept {
        commands += other.commands;
        orderings += other.orderings;
        candidates += other.candidates;
        carrier_lookups += other.carrier_lookups;
        parallel_batches += other.parallel_batches;
        parallel_tasks += other.parallel_tasks;
        link_updates += other.link_updates;
        lost_links += other.lost_links;
        keep_runs += other.keep_runs;
        whole_keep_runs += other.whole_keep_runs;
        commit_rounds += other.commit_rounds;
        drawing_rows += other.drawing_rows;
        drawing_quads += other.drawing_quads;
        drawing_uniforms += other.drawing_uniforms;
        drawing_textures += other.drawing_textures;
        drawing_draw_calls += other.drawing_draw_calls;
        drawing_passes += other.drawing_passes;
        drawing_shader_loads += other.drawing_shader_loads;
        repeat_passes += other.repeat_passes;
        cell_rows += other.cell_rows;
        clamp_merges += other.clamp_merges;
        clamp_settles += other.clamp_settles;
        component_moves += other.component_moves;
        domain_rows += other.domain_rows;
        color_conversions += other.color_conversions;
        propagated_nodes += other.propagated_nodes;
        view_selections += other.view_selections;
        projection_resets += other.projection_resets;
        projections += other.projections;
        key_sorts += other.key_sorts;
        handler_rows += other.handler_rows;
        change_keys += other.change_keys;
        index_rebuilds += other.index_rebuilds;
        index_visits += other.index_visits;
        maintained_row_updates += other.maintained_row_updates;
        return *this;
    }
};

#ifdef CACTUS_RAYLIB_FAKE
inline PerfCounters& perf_counters() noexcept {
    static PerfCounters counters;
    return counters;
}

// While a parallel handler runs, its counts go to its own counters, added to perf_counters() at the join.
inline PerfCounters*& task_perf_counters() noexcept {
    thread_local PerfCounters* counters = nullptr;
    return counters;
}

inline PerfCounters& counting_target() noexcept {
    auto* task = task_perf_counters();
    return task != nullptr ? *task : perf_counters();
}

inline void count_commands(std::size_t count) noexcept {
    counting_target().commands += count;
}

inline void count_ordering() noexcept {
    ++counting_target().orderings;
}

inline void count_key_sort() noexcept {
    ++counting_target().key_sorts;
}

inline void count_candidate() noexcept {
    ++counting_target().candidates;
}

inline void count_carrier_lookup() noexcept {
    ++counting_target().carrier_lookups;
}

inline void count_parallel_batch(std::size_t tasks) noexcept {
    ++perf_counters().parallel_batches;
    perf_counters().parallel_tasks += tasks;
}

inline void count_link_update() noexcept {
    ++counting_target().link_updates;
}

inline void count_lost_link() noexcept {
    ++counting_target().lost_links;
}

inline void count_keep_run() noexcept {
    ++counting_target().keep_runs;
}

inline void count_whole_keep_run() noexcept {
    ++counting_target().whole_keep_runs;
}

inline void count_commit_round() noexcept {
    ++counting_target().commit_rounds;
}

inline void count_drawing_row() noexcept {
    ++counting_target().drawing_rows;
}

inline void count_drawing_uniform() noexcept {
    ++counting_target().drawing_uniforms;
}

inline void count_drawing_texture() noexcept {
    ++counting_target().drawing_textures;
}

inline void count_view_selection() noexcept {
    ++counting_target().view_selections;
}

inline void count_projection_reset(std::size_t rows) noexcept {
    counting_target().projection_resets += rows;
}

inline void count_projection() noexcept {
    ++counting_target().projections;
}

inline void count_drawing_draw_call(std::size_t quads) noexcept {
    ++counting_target().drawing_draw_calls;
    counting_target().drawing_quads += quads;
}

inline void count_drawing_pass() noexcept {
    ++counting_target().drawing_passes;
}

inline void count_drawing_shader_load() noexcept {
    ++counting_target().drawing_shader_loads;
}

inline void count_cell_row() noexcept {
    ++counting_target().cell_rows;
}

inline void count_repeat_pass() noexcept {
    ++counting_target().repeat_passes;
}

inline void count_clamp_work(std::size_t merges, std::size_t settles) noexcept {
    counting_target().clamp_merges += merges;
    counting_target().clamp_settles += settles;
}

inline void count_component_move() noexcept {
    ++counting_target().component_moves;
}

inline void count_domain_row() noexcept {
    ++counting_target().domain_rows;
}

inline void count_color_conversion() noexcept {
    ++counting_target().color_conversions;
}

inline void count_propagated_node() noexcept {
    ++counting_target().propagated_nodes;
}

inline void count_handler_row() noexcept {
    ++counting_target().handler_rows;
}

inline void count_change_key() noexcept {
    ++counting_target().change_keys;
}

inline void count_index_rebuild() noexcept {
    ++counting_target().index_rebuilds;
}

inline void count_index_visits(std::size_t members) noexcept {
    counting_target().index_visits += members;
}

inline void count_maintained_row_updates(std::size_t entities) noexcept {
    counting_target().maintained_row_updates += entities;
}

// What one keep rule's runs checked, for tests that pin the cost of one keep among many.
struct KeepWork {
    std::uint64_t candidates = 0;
    std::uint64_t runs       = 0;
    std::uint64_t whole_runs = 0;

    KeepWork& operator+=(const KeepWork& other) noexcept {
        candidates += other.candidates;
        runs += other.runs;
        whole_runs += other.whole_runs;
        return *this;
    }

    friend KeepWork operator-(const KeepWork& left, const KeepWork& right) noexcept {
        return {.candidates = left.candidates - right.candidates,
                .runs       = left.runs - right.runs,
                .whole_runs = left.whole_runs - right.whole_runs};
    }
};

// By rule name; tests clear it before the step they measure.
inline std::map<std::string_view, KeepWork, std::less<>>& keep_work() noexcept {
    static std::map<std::string_view, KeepWork, std::less<>> work;
    return work;
}

// Adds what a keep run counts while it lives to `keep_work()`. What only a check build
// evaluates counts toward nothing: its nested full run, and a run it would skip.
class KeepWorkScope {
public:
    explicit KeepWorkScope(std::string_view rule) noexcept
        : rule_(rule), start_(now()), parent_(std::exchange(active(), this)) {}
    KeepWorkScope(const KeepWorkScope&)            = delete;
    KeepWorkScope& operator=(const KeepWorkScope&) = delete;
    KeepWorkScope(KeepWorkScope&&)                 = delete;
    KeepWorkScope& operator=(KeepWorkScope&&)      = delete;
    ~KeepWorkScope() {
        active()         = parent_;
        const auto total = now() - start_;
        if (parent_ != nullptr && parent_->rule_ == rule_) {
            parent_->checked_ += total;
            return;
        }
        // A run that started no keep run was skipped; a check build evaluates it anyway.
        if (total.runs == checked_.runs) {
            return;
        }
        try {
            keep_work()[rule_] += total - checked_;
        } catch (...) {
            return;
        }
    }

private:
    static KeepWork now() noexcept {
        const auto& counters = counting_target();
        return {.candidates = counters.candidates, .runs = counters.keep_runs, .whole_runs = counters.whole_keep_runs};
    }

    static KeepWorkScope*& active() noexcept {
        thread_local KeepWorkScope* scope = nullptr;
        return scope;
    }

    std::string_view rule_;
    KeepWork start_;
    KeepWork checked_;
    KeepWorkScope* parent_;
};
#else
inline void count_commands(std::size_t /*count*/) noexcept {}
inline void count_ordering() noexcept {}
inline void count_key_sort() noexcept {}
inline void count_candidate() noexcept {}
inline void count_carrier_lookup() noexcept {}
inline void count_parallel_batch(std::size_t /*tasks*/) noexcept {}
inline void count_link_update() noexcept {}
inline void count_lost_link() noexcept {}
inline void count_keep_run() noexcept {}
inline void count_whole_keep_run() noexcept {}
inline void count_commit_round() noexcept {}
inline void count_drawing_row() noexcept {}
inline void count_cell_row() noexcept {}
inline void count_drawing_uniform() noexcept {}
inline void count_drawing_texture() noexcept {}
inline void count_view_selection() noexcept {}
inline void count_projection_reset(std::size_t /*rows*/) noexcept {}
inline void count_projection() noexcept {}
inline void count_drawing_draw_call(std::size_t /*quads*/) noexcept {}
inline void count_drawing_pass() noexcept {}
inline void count_drawing_shader_load() noexcept {}
inline void count_repeat_pass() noexcept {}
inline void count_clamp_work(std::size_t /*merges*/, std::size_t /*settles*/) noexcept {}
inline void count_component_move() noexcept {}
inline void count_domain_row() noexcept {}
inline void count_color_conversion() noexcept {}
inline void count_propagated_node() noexcept {}
inline void count_handler_row() noexcept {}
inline void count_change_key() noexcept {}
inline void count_index_rebuild() noexcept {}
inline void count_index_visits(std::size_t /*members*/) noexcept {}
inline void count_maintained_row_updates(std::size_t /*entities*/) noexcept {}

class KeepWorkScope {
public:
    explicit KeepWorkScope(std::string_view /*rule*/) noexcept {}
};
#endif

}  // namespace cactus::runtime::entt_backend
