#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP

#include "../../tests/fake_raylib/headless_frame_driver.hpp"
#include "program_facts.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace {
namespace rt   = cactus::runtime::entt_backend;
namespace rows = cactus_gen::rows;
using program_facts::json_list;
using program_facts::quoted;
using Rows    = std::vector<std::uint64_t>;
using Handler = void (*)(entt::registry&, const cactus_gen::stdlib::core::TickPhase&, std::optional<entt::entity>);

struct Value {
    std::uint64_t row;
    std::string field;
    int value;
};

void inject(entt::registry& registry, auto occurrence) {
    rt::generated_inject_external_event(occurrence);
    rt::generated_drain_external_events(registry);
}

// Every entity, oldest first. No row selection of a pass is used here.
std::vector<std::pair<std::uint64_t, entt::entity>> entities(const entt::registry& registry) {
    std::vector<std::pair<std::uint64_t, entt::entity>> found;
    for (const auto [entity, ordinal] : registry.view<rt::CreationOrdinal>().each()) {
        found.emplace_back(ordinal.value, entity);
    }
    std::ranges::sort(found);
    return found;
}

std::vector<Value> values(const entt::registry& registry) {
    std::vector<Value> found;
    for (const auto& [row, entity] : entities(registry)) {
        const auto add = [&]<typename Trait>(const char* field, int Trait::* member) {
            if (const auto* trait = registry.try_get<Trait>(entity); trait != nullptr) {
                found.push_back({row, field, trait->*member});
            }
        };
        add("rows.Request.velocity", &rows::Request::velocity);
        add("rows.Motion.velocity", &rows::Motion::velocity);
        add("rows.Copy.follow", &rows::Copy::follow);
        add("rows.Copy.push", &rows::Copy::push);
        add("rows.Echo.level", &rows::Echo::level);
        add("rows.Tally.visits", &rows::Tally::visits);
    }
    return found;
}

template <typename... Traits>
Rows required(const entt::registry& registry) {
    Rows found;
    for (const auto& [row, entity] : entities(registry)) {
        if (registry.all_of<Traits...>(entity) && !registry.any_of<rows::Frozen>(entity)) {
            found.push_back(row);
        }
    }
    return found;
}

// The rows that the emitted loop writes, in order and with repeats.
Rows visit(entt::registry& registry, Handler handler) {
    rt::FeedWrites writes;
    auto* const previous = std::exchange(rt::feed_write_buffer(), &writes);
    handler(registry, {}, std::nullopt);
    rt::feed_write_buffer() = previous;
    Rows visited;
    for (const auto& write : writes.writes) {
        if (write.kind != rt::FeedWrite::Kind::Entity || write.slot != writes.writes.front().slot) {
            throw std::runtime_error("The pass wrote more than one field");
        }
        visited.push_back(rt::creation_ordinal(registry, write.from));
    }
    if (visited.empty()) {
        throw std::runtime_error("The change feed recorded no row");
    }
    writes.feeds->merge(writes.writes);
    return visited;
}

std::string pass(entt::registry& registry, const char* name, const Rows& expected, Handler handler) {
    const auto number = [](std::uint64_t row) { return std::to_string(row); };
    const auto entry  = [](const Value& item) {
        return "[" + std::to_string(item.row) + ",[" + quoted(item.field) + "," + std::to_string(item.value) + "]]";
    };
    const auto start   = json_list(values(registry), entry);
    const auto visited = visit(registry, handler);
    return "{\"handler\":" + quoted(std::string(name)) + ",\n \"required\":" + json_list(expected, number) +
           ",\n \"visit\":" + json_list(visited, number) + ",\n \"start\":" + start +
           ",\n \"end\":" + json_list(values(registry), entry) + "}";
}

void record() {
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    for (const int velocity : {4, 5, 6}) {
        inject(registry, rows::ArriveEvent{.velocity = velocity});
    }
    inject(registry, rows::LeaveEvent{.velocity = 4});
    for (const int velocity : {7, 8}) {
        inject(registry, rows::ArriveEvent{.velocity = velocity});
    }

    const auto& pool = registry.storage<rows::Motion>();
    Rows stored;
    for (std::size_t index = 0; index < pool.size(); ++index) {
        stored.push_back(rt::creation_ordinal(registry, pool.data()[index]));
    }
    if (std::ranges::is_sorted(stored) || std::ranges::is_sorted(stored, std::greater{})) {
        throw std::runtime_error("Storage order equals creation order");
    }

    namespace generated = cactus_gen::detail::rows;
    const auto named    = rt::creation_ordinal(registry, cactus_gen::detail::generated_named_slots().rows.A);
    std::cout << "{\"named\":[[\"rows.A\"," << named << "]],\n\"passes\":["
              << pass(registry,
                      "rows.ApplyRequest",
                      required<rows::Request, rows::Motion>(registry),
                      generated::apply_request_on)
              << ",\n"
              << pass(registry, "rows.Count", required<rows::Tally, rows::Copy>(registry), generated::count_on) << ",\n"
              << pass(registry, "rows.CopyFromA", required<rows::Copy, rows::Echo>(registry), generated::copy_from_a_on)
              << "]}\n";
}

// ── Cost ─────────────────────────────────────────────────────────────────

enum class Order : std::uint8_t { Free, Walk, Sort };

void add_row(entt::registry& registry) {
    const auto entity = registry.create();
    registry.emplace<rt::CreationOrdinal>(entity, rt::generated_next_creation_ordinal());
    registry.emplace<rows::Tally>(entity);
    registry.emplace<rows::Copy>(entity);
}

// The three loops the backend emits for one body.
void count_rows(entt::registry& registry, Order order) {
    if (order == Order::Free) {
        registry.view<rows::Copy, rows::Tally>().each([](auto& copy, auto& tally) { tally.visits += copy.push; });
        return;
    }
    if (order == Order::Walk) {
        auto& walk = rt::creation_ordered_storage<rows::Copy>(registry);
        auto& pool = registry.storage<rows::Tally>();
        for (auto&& [entity, copy] : walk.reach()) {
            if (pool.contains(entity)) {
                pool.get(entity).visits += copy.push;
            }
        }
        return;
    }
    const auto view = registry.view<rows::Copy, rows::Tally>();
    for (const auto entity : rt::creation_ordered(registry, view)) {
        view.get<rows::Tally>(entity).visits += view.get<rows::Copy>(entity).push;
    }
}

double median_us(Order order, std::size_t size, std::size_t replaced) {
    constexpr int kFrames = 201;
    entt::registry registry;
    for (std::size_t row = 0; row < size; ++row) {
        add_row(registry);
    }
    std::uint64_t random = 1;
    std::vector<double> samples;
    for (int frame = 0; frame < kFrames; ++frame) {
        for (std::size_t row = 0; row < replaced; ++row) {
            random = random * 6364136223846793005U + 1442695040888963407U;
            registry.destroy(registry.storage<rows::Copy>().data()[(random >> 33U) % size]);
            add_row(registry);
        }
        const auto start = std::chrono::steady_clock::now();
        count_rows(registry, order);
        const auto stop = std::chrono::steady_clock::now();
        samples.push_back(std::chrono::duration<double, std::micro>(stop - start).count());
    }
    std::ranges::sort(samples);
    return samples[samples.size() / 2];
}

void measure() {
    std::cout << "rows, replaced per pass: free, storage walk, sorted list (median microseconds)\n";
    for (const std::size_t size : {std::size_t{1'000}, std::size_t{10'000}, std::size_t{100'000}}) {
        for (const std::size_t replaced : {std::size_t{0}, size / 100}) {
            std::cout << size << ", " << replaced << ": " << median_us(Order::Free, size, replaced) << ", "
                      << median_us(Order::Walk, size, replaced) << ", " << median_us(Order::Sort, size, replaced)
                      << "\n";
        }
    }
}
}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--time") {
            measure();
        } else {
            record();
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << "\n";
        return 1;
    }
}
