#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP

#include "../../tests/fake_raylib/headless_frame_driver.hpp"
#include "program_facts.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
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
        add("rows.Total.sum", &rows::Total::sum);
        add("rows.Sign.value", &rows::Sign::value);
        add("rows.Limit.most", &rows::Limit::most);
        add("rows.Gate.level", &rows::Gate::level);
        add("rows.Shown.most", &rows::Shown::most);
        add("rows.Held.velocity", &rows::Held::velocity);
        add("rows.Label.value", &rows::Label::value);
        add("rows.Post.watched", &rows::Post::watched);
        add("rows.Basket.sum", &rows::Basket::sum);
        add("rows.Guard.reach", &rows::Guard::reach);
        add("rows.Guard.rank", &rows::Guard::rank);
        add("rows.Apple.grams", &rows::Apple::grams);
        add("rows.Tint.value", &rows::Tint::value);
        add("rows.Shade.base", &rows::Shade::base);
        add("rows.Shade.accent", &rows::Shade::accent);
        add("rows.Rise.height", &rows::Rise::height);
        add("rows.Spill.depth", &rows::Spill::depth);
        add("rows.Spill.hue", &rows::Spill::hue);
        if (const auto* valve = registry.try_get<rows::Valve>(entity); valve != nullptr) {
            found.push_back({row, "rows.Valve.open", valve->open ? 1 : 0});
        }
        found.push_back({row, "rows.Marked", registry.all_of<rows::Marked>(entity) ? 1 : 0});
    }
    return found;
}

template <typename... Traits>
Rows carriers(const entt::registry& registry, bool with_frozen) {
    Rows found;
    for (const auto& [row, entity] : entities(registry)) {
        if (registry.all_of<Traits...>(entity) && (with_frozen || !registry.any_of<rows::Frozen>(entity))) {
            found.push_back(row);
        }
    }
    return found;
}

template <typename... Traits>
Rows required(const entt::registry& registry) {
    return carriers<Traits...>(registry, false);
}

std::string number(std::uint64_t value) {
    return std::to_string(value);
}

std::string entry(const Value& item) {
    return "[" + std::to_string(item.row) + ",[" + quoted(item.field) + "," + std::to_string(item.value) + "]]";
}

entt::entity entity_a() {
    return cactus_gen::detail::generated_named_slots().rows.A;
}

std::string named_rows(const entt::registry& registry) {
    const auto row = rt::creation_ordinal(registry, entity_a());
    return "[[\"rows.A\"," + number(row) + "]]";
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
    std::cout << "{\"named\":" << named_rows(registry) << ",\n\"passes\":["
              << pass(registry,
                      "rows.ApplyRequest",
                      required<rows::Request, rows::Motion>(registry),
                      generated::apply_request_on)
              << ",\n"
              << pass(registry, "rows.Count", required<rows::Tally, rows::Copy>(registry), generated::count_on) << ",\n"
              << pass(registry, "rows.CopyFromA", required<rows::Copy, rows::Echo>(registry), generated::copy_from_a_on)
              << ",\n"
              << pass(registry, "rows.Tell", required<rows::Sign>(registry), generated::tell_on) << "]}\n";
}

// ── Incremental runs ─────────────────────────────────────────────────────

struct Pass {
    const char* name;
    Handler run;
    Rows (*selection)(const entt::registry&);
};

constexpr std::array kPasses{
    Pass{"rows.ApplyRequest",
         cactus_gen::detail::rows::apply_request_on,
         [](const entt::registry& registry) { return carriers<rows::Request, rows::Motion>(registry, false); }},
    Pass{"rows.Tell",
         cactus_gen::detail::rows::tell_on,
         [](const entt::registry& registry) { return carriers<rows::Sign>(registry, false); }},
    Pass{"rows.Show",
         cactus_gen::detail::rows::show_on,
         [](const entt::registry& registry) { return carriers<rows::Shown>(registry, false); }},
    Pass{"rows.Hold",
         cactus_gen::detail::rows::hold_on,
         [](const entt::registry& registry) { return carriers<rows::Request, rows::Held>(registry, false); }},
    Pass{"rows.Name",
         cactus_gen::detail::rows::name_on,
         [](const entt::registry& registry) { return carriers<rows::Label>(registry, false); }},
    Pass{"rows.Reader",
         cactus_gen::detail::rows::reader_on,
         [](const entt::registry& registry) {
             return carriers<rows::Motion, rows::Echo, rows::Tally, rows::Total>(registry, true);
         }},
    Pass{"rows.Watch",
         cactus_gen::detail::rows::watch_on,
         [](const entt::registry& registry) { return carriers<rows::Post>(registry, true); }},
    Pass{"rows.Collect",
         cactus_gen::detail::rows::collect_on,
         [](const entt::registry& registry) { return carriers<rows::Basket>(registry, true); }},
    Pass{"rows.Plain",
         cactus_gen::detail::rows::plain_on,
         [](const entt::registry& registry) { return carriers<rows::Tint, rows::Shade>(registry, true); }},
    Pass{"rows.Bold",
         cactus_gen::detail::rows::bold_on,
         [](const entt::registry& registry) {
             return carriers<rows::Tint, rows::Shade, rows::Bright>(registry, true);
         }},
    Pass{"rows.Stain",
         cactus_gen::detail::rows::stain_on,
         [](const entt::registry& registry) { return carriers<rows::Tint, rows::Rise>(registry, true); }},
};

// A world whose changes are followed by one activation of the incremental rules.
class Recording {
public:
    Recording() {
        cactus_headless_test::init_and_load(registry_);
        for (int velocity = 10; velocity < 26; ++velocity) {
            inject(registry_, rows::ArriveEvent{.velocity = velocity});
        }
        for (const int rank : {5, 7}) {
            inject(registry_, rows::JoinEvent{.rank = rank});
        }
        for (const int height : {1, 2, 3, 4}) {
            inject(registry_, rows::LayEvent{.height = height});
        }
        inject(registry_, rows::PourEvent{.depth = 3});
        step("first run", [](auto&) {});
    }

    void step(const std::string& name, auto change) {
        change(registry_);
        std::vector<std::string> passes;
        const auto start = json_list(values(registry_), entry);
        for (const auto& pass : kPasses) {
            const auto selection = pass.selection(registry_);
            const auto before    = visits();
            pass.run(registry_, {}, std::nullopt);
            const auto visited = visits() - before;
            narrowed_          = narrowed_ || (visited > 0 && visited < selection.size());
            passes.push_back("[" + quoted(std::string(pass.name)) + ",[" + json_list(selection, number) + "," +
                             std::to_string(visited) + "]]");
        }
        steps_.push_back("{\"step\":" + quoted(name) + ",\"passes\":" + json_list(passes, std::identity{}) +
                         ",\n \"start\":" + start + ",\n \"end\":" + json_list(values(registry_), entry) + "}");
    }

    [[nodiscard]] std::string finish() const {
        if (!narrowed_) {
            throw std::runtime_error("No step visited fewer rows than the selection holds");
        }
        return "{\"named\":" + named_rows(registry_) + ",\n \"steps\":" + json_list(steps_, std::identity{}) + "}";
    }

    [[nodiscard]] entt::entity requester(int velocity) const {
        for (const auto [entity, request] : registry_.view<rows::Request>().each()) {
            if (request.velocity == velocity) {
                return entity;
            }
        }
        throw std::runtime_error("No row requests " + std::to_string(velocity));
    }

    [[nodiscard]] entt::entity guard(int rank) const {
        for (const auto [entity, guard] : registry_.view<rows::Guard>().each()) {
            if (guard.rank == rank) {
                return entity;
            }
        }
        throw std::runtime_error("No guard has rank " + std::to_string(rank));
    }

    [[nodiscard]] entt::entity slab(int height) const {
        for (const auto [entity, rise] : registry_.view<rows::Rise>().each()) {
            if (rise.height == height) {
                return entity;
            }
        }
        throw std::runtime_error("No slab has height " + std::to_string(height));
    }

private:
    // Rows of a pass over entities, or pairs that a pair pass looked at.
    static std::uint64_t visits() {
        return rt::perf_counters().domain_rows + rt::perf_counters().candidates;
    }

    entt::registry registry_;
    std::vector<std::string> steps_;
    bool narrowed_ = false;
};

void record_steps() {
    Recording world;
    const auto request = [](entt::entity row, int velocity) {
        return [=](entt::registry& registry) {
            registry.patch<rows::Request>(row, [=](auto& value) { value.velocity = velocity; });
        };
    };
    const auto kept   = world.requester(15);
    const auto still  = world.requester(9);
    const auto leaver = world.requester(16);
    world.step("no change", [](auto&) {});
    world.step("host edit of a read field", request(kept, 50));
    world.step("host edit of a written field", [=](entt::registry& registry) {
        registry.patch<rows::Motion>(kept, [](auto& motion) { motion.velocity = 70; });
    });
    world.step("spawn", [](entt::registry& registry) { inject(registry, rows::ArriveEvent{.velocity = 30}); });
    world.step("removal", [](entt::registry& registry) { inject(registry, rows::LeaveEvent{.velocity = 17}); });
    world.step("a row enters", [=](entt::registry& registry) { registry.remove<rows::Frozen>(still); });
    world.step("a row leaves", [=](entt::registry& registry) { registry.emplace<rows::Frozen>(leaver); });
    world.step("edit outside the selection", request(leaver, 60));
    world.step("the row enters again", [=](entt::registry& registry) { registry.remove<rows::Frozen>(leaver); });
    world.step("the named field changes", [](entt::registry& registry) {
        registry.patch<rows::Limit>(entity_a(), [](auto& limit) { limit.most = 6; });
    });
    const auto set_gate = [](entt::registry& registry, int level) {
        registry.patch<rows::Gate>(entity_a(), [=](auto& gate) { gate.level = level; });
    };
    world.step("a row changes behind a closed gate", [=](entt::registry& registry) {
        set_gate(registry, 0);
        request(kept, 80)(registry);
    });
    world.step("the gate opens", [=](entt::registry& registry) { set_gate(registry, 1); });
    world.step("a tested trait leaves", [=](entt::registry& registry) { registry.remove<rows::Marked>(kept); });
    world.step("the tested trait returns", [=](entt::registry& registry) { registry.emplace<rows::Marked>(kept); });
    const auto oldest = world.guard(5);
    world.step("a partner leaves the choice", [=](entt::registry& registry) {
        registry.patch<rows::Guard>(oldest, [](auto& guard) { guard.reach = 0; });
    });
    world.step("a partner is spawned", [](entt::registry& registry) { inject(registry, rows::JoinEvent{.rank = 8}); });
    // The storage now holds the newest guard first.
    world.step("a partner is removed", [](entt::registry& registry) { inject(registry, rows::QuitEvent{.rank = 5}); });
    world.step("host edit of a pair result", [](entt::registry& registry) {
        for (const auto post : registry.view<rows::Post>()) {
            registry.patch<rows::Post>(post, [](auto& value) { value.watched = 90; });
        }
    });
    const auto low = world.slab(1);
    world.step("a slab leaves the middle layer", [=](entt::registry& registry) { registry.remove<rows::Bright>(low); });
    world.step("an input of the base layer changes", [=](entt::registry& registry) {
        registry.patch<rows::Shade>(low, [](auto& shade) { shade.base = 41; });
    });
    world.step("an input of the middle layer changes", [slab = world.slab(2)](entt::registry& registry) {
        registry.patch<rows::Shade>(slab, [](auto& shade) { shade.accent = 42; });
    });
    world.step("an input of the pair layer changes", [](entt::registry& registry) {
        for (const auto spill : registry.view<rows::Spill>()) {
            registry.patch<rows::Spill>(spill, [](auto& value) { value.hue = 43; });
        }
    });
    world.step("a slab leaves the pair layer", [slab = world.slab(3)](entt::registry& registry) {
        registry.patch<rows::Rise>(slab, [](auto& rise) { rise.height = 0; });
    });
    const auto set_valve = [](entt::registry& registry, bool open) {
        registry.patch<rows::Valve>(entity_a(), [=](auto& valve) { valve.open = open; });
    };
    world.step("the gate of a layer closes", [=](entt::registry& registry) { set_valve(registry, false); });
    world.step("the gate of a layer opens", [=](entt::registry& registry) { set_valve(registry, true); });
    world.step("host edit of a group result", [=](entt::registry& registry) {
        registry.patch<rows::Tint>(low, [](auto& tint) { tint.value = 90; });
    });
    world.step("nothing changes for the group", request(kept, 81));
    std::cout << world.finish() << "\n";
}

// Changes one request behind the runtime's back, alone or next to a reported change.
void record_lost(bool alone) {
    Recording world;
    const auto lost     = world.requester(15);
    const auto reported = world.requester(16);
    world.step("reported change", [=](entt::registry& registry) {
        registry.patch<rows::Request>(reported, [](auto& value) { value.velocity = 40; });
    });
    world.step("lost change", [=](entt::registry& registry) {
        registry.get<rows::Request>(lost).velocity = 50;
        if (!alone) {
            registry.patch<rows::Request>(reported, [](auto& value) { value.velocity = 60; });
        }
    });
    std::cout << world.finish() << "\n";
}

// Changes the field of A that every row reads, behind the runtime's back.
void record_lost_named() {
    Recording world;
    const auto reported = world.requester(16);
    world.step("lost change", [=](entt::registry& registry) {
        registry.get<rows::Limit>(entity_a()).most = 9;
        registry.patch<rows::Request>(reported, [](auto& value) { value.velocity = 60; });
    });
    std::cout << world.finish() << "\n";
}

// Changes what only the choice of pairs reads, behind the runtime's back.
void record_lost_partner() {
    Recording world;
    const auto oldest   = world.guard(5);
    const auto reported = world.requester(16);
    world.step("lost change", [=](entt::registry& registry) {
        registry.get<rows::Guard>(oldest).reach = 0;
        registry.patch<rows::Request>(reported, [](auto& value) { value.velocity = 60; });
    });
    std::cout << world.finish() << "\n";
}

// Changes an input of the lowest layer, behind the runtime's back.
void record_lost_layer() {
    Recording world;
    const auto low      = world.slab(1);
    const auto reported = world.slab(2);
    world.step("reported change", [=](entt::registry& registry) { registry.remove<rows::Bright>(low); });
    world.step("lost change", [=](entt::registry& registry) {
        registry.get<rows::Shade>(low).base = 9;
        registry.patch<rows::Shade>(reported, [](auto& shade) { shade.accent = 60; });
    });
    std::cout << world.finish() << "\n";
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
        const std::string_view mode = argc == 2 ? argv[1] : "";
        if (mode == "--time") {
            measure();
        } else if (mode == "--steps") {
            record_steps();
        } else if (mode == "--lost" || mode == "--lost-with-another") {
            record_lost(mode == "--lost");
        } else if (mode == "--lost-named") {
            record_lost_named();
        } else if (mode == "--lost-partner") {
            record_lost_partner();
        } else if (mode == "--lost-layer") {
            record_lost_layer();
        } else {
            record();
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << "\n";
        return 1;
    }
}
