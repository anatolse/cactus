#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP

#include "fake_raylib/fake_raylib.hpp"
#include "fake_raylib/fake_raylib_assertions.hpp"
#include "fake_raylib/headless_frame_driver.hpp"
#include "persistence_test_adapter.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <numeric>
#include <queue>
#include <tuple>
#include <utility>
#include <vector>

namespace {

namespace game      = cactus_gen::world;
namespace territory = cactus_gen::territory;
namespace tasks     = cactus_gen::tasks;
namespace units     = cactus_gen::units;
namespace backend   = cactus::runtime::entt_backend;
using Cell          = cactus_gen::stdlib::voxel::volume::Cell;
using Volume        = cactus_gen::stdlib::voxel::volume::Volume;
using Solid         = cactus_gen::stdlib::physics::volume::Solid;
using Transform     = cactus_gen::stdlib::transform::volume::WorldTransform;

constexpr int kSize   = 16;
constexpr int kMiddle = kSize / 2;
constexpr int kEnemy  = kSize - 5;

struct World {
    entt::registry registry;
    std::map<std::pair<int, int>, entt::entity> tiles;
    int side;

    explicit World(int seed = 7, int robots = 4, int size = kSize, bool autostart = true) : side(size) {
        backend::reset_quit_request();
        cactus_raylib_fake::reset();
        cactus_raylib_fake::set_screen_size(1280, 720);
        cactus_raylib_fake::set_mouse_position(Vector2{640.0F, 360.0F});
        cactus_raylib_fake::set_window_ready(true);
        backend::release_render_resources();
        backend::generated_init_project(registry);
        backend::generated_load_project(registry);
        for (auto [entity, config] : registry.view<game::WorldConfig>().each()) {
            config.autostart       = autostart;
            config.seed            = seed;
            config.starting_robots = robots;
            config.size            = size;
            config.batch           = 4 * size * size;
        }
        cactus_headless_test::dispatch_load_event(registry);
        frame(4);
    }

    void frame(int count = 1) {
        for (int i = 0; i < count; ++i) {
            cactus_raylib_fake::clear_call_log();
            cactus_headless_test::drive_frame(registry);
        }
    }

    entt::entity tile(int x, int z) {
        const auto cached = tiles.find({x, z});
        if (cached != tiles.end() && is_tile(cached->second, x, z)) {
            return cached->second;
        }
        tiles.clear();
        for (auto [entity, cell, tile] : registry.view<Cell, game::Tile>().each()) {
            tiles.emplace(std::pair{cell.x, cell.z}, entity);
        }
        const auto found = tiles.find({x, z});
        return found == tiles.end() ? entt::null : found->second;
    }

    template <typename Condition>
    void frames_until(int limit, Condition done) {
        for (int i = 0; i < limit && !done(); ++i) {
            frame();
        }
    }

    // A restored save reuses entity ids, so a live handle can name another entity.
    bool is_tile(entt::entity entity, int x, int z) {
        if (!registry.valid(entity) || !registry.all_of<Cell, game::Tile>(entity)) {
            return false;
        }
        const auto& cell = registry.get<Cell>(entity);
        return cell.x == x && cell.z == z;
    }

    std::vector<game::Kind> kinds() {
        std::vector<game::Kind> result;
        for (int x = 0; x < side; ++x) {
            for (int z = 0; z < side; ++z) {
                const auto entity = tile(x, z);
                REQUIRE((entity != entt::null));
                result.push_back(registry.get<game::Tile>(entity).kind);
            }
        }
        return result;
    }

    void floor(int x, int z) {
        const auto entity = tile(x, z);
        REQUIRE((entity != entt::null));
        registry.patch<game::Tile>(entity, [&](game::Tile& cactus_value) { cactus_value.kind = game::Kind::Floor; });
        registry.remove<Solid>(entity);
    }

    entt::entity human() {
        return cactus_gen::detail::generated_named_slots().world.Human;
    }

    void mark(int x, int z, game::Kind kind = game::Kind::Earth) {
        const auto target = tile(x, z);
        registry.patch<game::Tile>(target, [&](game::Tile& cactus_value) { cactus_value.kind = kind; });
        registry.emplace_or_replace<Solid>(target);
        backend::relation_store<tasks::DigMark>(registry).add(human(), target, tasks::DigMark{});
    }

    entt::entity worker(int x, int z) {
        const auto robot = cactus_gen::detail::small_map::create_worker(
            registry, Vector3{static_cast<float>(x) + 0.5F, 1.25F, static_cast<float>(z) + 0.5F});
        backend::relation_store<tasks::Located>(registry).add(robot, tile(x, z), tasks::Located{});
        backend::relation_store<tasks::Commands>(registry).add(robot, human(), tasks::Commands{});
        return robot;
    }

    void remove_workers() {
        const auto workers = registry.view<game::Robot>();
        const std::vector<entt::entity> entities(workers.begin(), workers.end());
        for (const auto entity : entities) {
            registry.destroy(entity);
        }
    }
};

using Span = cactus_gen::stdlib::time::Span;

float pace(World& world) {
    const auto clocks = world.registry.view<cactus_gen::stdlib::core::Pace>();
    REQUIRE(clocks.size() == 1);
    return world.registry.get<cactus_gen::stdlib::core::Pace>(clocks.front()).scale;
}

// Timing runs measure skipped keep runs, not check mode's full evaluation of each.
struct KeepCheckOff {
    KeepCheckOff() { backend::incremental_check_enabled() = false; }
    KeepCheckOff(const KeepCheckOff&)            = delete;
    KeepCheckOff& operator=(const KeepCheckOff&) = delete;
    KeepCheckOff(KeepCheckOff&&)                 = delete;
    KeepCheckOff& operator=(KeepCheckOff&&)      = delete;
    ~KeepCheckOff() { backend::incremental_check_enabled() = true; }
};

TEST_CASE("Dungeon seed repeats tiles, bases and robots", "[cactus-dungeon][headless]") {
    using Snapshot =
        std::tuple<std::vector<game::Kind>, std::vector<std::tuple<int, int>>, std::vector<std::tuple<float, float>>>;
    const auto capture = [](int seed) {
        World world(seed);
        REQUIRE(world.registry.view<game::Tile>().size() == kSize * kSize);
        std::vector<std::tuple<int, int>> hearts;
        for (auto [entity, cell, heart] : world.registry.view<Cell, game::Heart>().each()) {
            hearts.emplace_back(cell.x, cell.z);
        }
        std::vector<std::tuple<float, float>> robots;
        for (auto [entity, transform] : world.registry.view<Transform, game::Robot>().each()) {
            robots.emplace_back(transform.position.x, transform.position.z);
        }
        REQUIRE(hearts.size() == 2);
        REQUIRE(robots.size() == 8);
        return Snapshot{world.kinds(), hearts, robots};
    };
    const auto first = capture(7);
    REQUIRE(capture(7) == first);
    REQUIRE(std::get<0>(capture(71)) != std::get<0>(first));
}

using game::walled;

TEST_CASE("Dungeon volume has a rock border, a solid floor and tall rough walls", "[cactus-dungeon][headless]") {
    World world;
    REQUIRE(world.registry.view<game::Tile>().size() == kSize * kSize);
    REQUIRE(world.registry.view<Cell>().size() == 4 * kSize * kSize);
    std::array<std::array<int, kSize>, kSize> top{};
    for (auto [entity, cell] : world.registry.view<Cell>().each()) {
        if (cell.y == 0) {
            REQUIRE(world.registry.all_of<Solid>(entity));
            continue;
        }
        const auto below = world.tile(cell.x, cell.z);
        REQUIRE((below != entt::null));
        const auto kind = world.registry.get<game::Tile>(below).kind;
        if (cell.x == 0 || cell.z == 0 || cell.x == kSize - 1 || cell.z == kSize - 1) {
            REQUIRE(kind == game::Kind::Rock);
        }
        INFO("cell " << cell.x << "," << cell.y << "," << cell.z);
        if (!world.registry.all_of<Solid>(entity)) {
            continue;
        }
        REQUIRE(walled(kind));
        REQUIRE(cell.texture == world.registry.get<Cell>(below).texture);
        top[cell.x][cell.z] = std::max(top[cell.x][cell.z], cell.y);
    }
    std::vector<int> heights;
    for (int x = 1; x + 1 < kSize; ++x) {
        for (int z = 1; z + 1 < kSize; ++z) {
            const auto kind = world.registry.get<game::Tile>(world.tile(x, z)).kind;
            INFO("column " << x << "," << z);
            REQUIRE((top[x][z] > 1) == walled(kind));
            if (walled(kind)) {
                heights.push_back(top[x][z]);
            }
        }
    }
    REQUIRE(std::ranges::minmax(heights).min != std::ranges::minmax(heights).max);
    for (auto [entity, cell] : world.registry.view<Cell>().each()) {
        INFO("gap " << cell.x << "," << cell.y << "," << cell.z);
        REQUIRE((cell.y == 0 || cell.y > top[cell.x][cell.z] || world.registry.all_of<Solid>(entity)));
    }
    using Renderer = cactus_gen::stdlib::voxel::volume::VolumeRenderer;
    using Style    = cactus_gen::stdlib::voxel::volume::SurfaceStyle;
    for (auto [entity, renderer] : world.registry.view<Renderer>().each()) {
        REQUIRE(renderer.style == Style::Smooth);
        REQUIRE(renderer.roughness >= 0.35F);
    }
}

TEST_CASE("Dungeon digging opens the whole wall column", "[cactus-dungeon][headless]") {
    World world;
    const auto target = world.tile(1, 4);
    REQUIRE(walled(world.registry.get<game::Tile>(target).kind));
    const auto solid_at = [&](int x) {
        int count = 0;
        for (auto [entity, cell] : world.registry.view<Cell, Solid>().each()) {
            count += cell.y > 0 && cell.z == 4 && cell.x == x ? 1 : 0;
        }
        return count;
    };
    REQUIRE(solid_at(1) > 1);
    const auto border = solid_at(0);
    world.remove_workers();
    world.worker(2, 4);
    world.mark(1, 4);
    for (int i = 0; i < 600 && world.registry.get<game::Tile>(target).kind != game::Kind::Floor; ++i) {
        world.frame();
    }
    world.frame(2);
    REQUIRE(world.registry.get<game::Tile>(target).kind == game::Kind::Floor);
    REQUIRE(solid_at(1) == 0);
    REQUIRE(solid_at(0) == border);
}

using Flipbook = cactus_gen::stdlib::voxel::volume::TextureFlipbook;

std::vector<decltype(Cell::texture)> column_textures(World& world, int x, int z) {
    std::vector<decltype(Cell::texture)> textures;
    for (auto [entity, cell] : world.registry.view<Cell, Solid>().each()) {
        if (cell.y > 0 && cell.x == x && cell.z == z) {
            textures.push_back(cell.texture);
        }
    }
    return textures;
}

bool animated(World& world, decltype(Cell::texture) texture) {
    for (auto [entity, flipbook] : world.registry.view<Flipbook>().each()) {
        if (flipbook.texture == texture) {
            return true;
        }
    }
    return false;
}

bool glows(World& world, int x, int z) {
    const auto textures = column_textures(world, x, z);
    return textures.size() > 1 && std::ranges::all_of(textures, [&](auto texture) {
               return texture == textures.front() && animated(world, texture);
           });
}

TEST_CASE("Dungeon walls marked by the human glow over their whole column", "[cactus-dungeon][headless][marks]") {
    World world(7, 0);
    world.frame(8);
    world.mark(7, 4);
    world.frame(3);
    const auto plain = column_textures(world, 7, 3);
    REQUIRE(plain.size() > 1);
    REQUIRE_FALSE(glows(world, 7, 3));
    world.mark(7, 3);
    world.frame(3);
    REQUIRE(glows(world, 7, 3));
    REQUIRE(glows(world, 7, 4));
    REQUIRE(column_textures(world, 7, 3) != plain);
    backend::relation_store<tasks::DigMark>(world.registry).erase(world.human(), world.tile(7, 3));
    world.frame(3);
    REQUIRE_FALSE(glows(world, 7, 3));
    REQUIRE(glows(world, 7, 4));
    const auto enemy = cactus_gen::detail::generated_named_slots().world.Enemy;
    backend::relation_store<tasks::DigMark>(world.registry).add(enemy, world.tile(7, 3), tasks::DigMark{});
    world.frame(3);
    REQUIRE_FALSE(glows(world, 7, 3));
}

TEST_CASE("Dungeon a dug wall stops glowing", "[cactus-dungeon][headless][marks]") {
    World world(7, 0);
    world.frame(8);
    world.worker(6, 4);
    world.mark(7, 4);
    world.frame(3);
    REQUIRE(glows(world, 7, 4));
    world.frames_until(600, [&] { return world.registry.get<game::Tile>(world.tile(7, 4)).kind == game::Kind::Floor; });
    world.frame(3);
    REQUIRE(world.registry.get<game::Tile>(world.tile(7, 4)).kind == game::Kind::Floor);
    REQUIRE_FALSE(animated(world, world.registry.get<Cell>(world.tile(7, 4)).texture));
}

TEST_CASE("Dungeon lava never touches water", "[cactus-dungeon][headless]") {
    constexpr int size = 85;
    Volume volume{};
    volume.max_x = size - 1;
    volume.max_y = 4;
    volume.max_z = size - 1;
    int lava  = 0;
    int water = 0;
    for (int seed = 1; seed <= 20; ++seed) {
        const game::Generation recipe{.seed = seed, .starting_robots = 4};
        std::vector<game::Kind> kinds(static_cast<std::size_t>(size * size));
        for (int x = 0; x < size; ++x) {
            for (int z = 0; z < size; ++z) {
                kinds[static_cast<std::size_t>(x * size + z)] =
                    game::kind_at(Cell{.volume = entt::null, .x = x, .y = 1, .z = z, .texture = 0}, volume, recipe);
            }
        }
        const auto at = [&](int x, int z) { return kinds[static_cast<std::size_t>(x * size + z)]; };
        for (int x = 1; x + 1 < size; ++x) {
            for (int z = 1; z + 1 < size; ++z) {
                lava += at(x, z) == game::Kind::Lava ? 1 : 0;
                water += at(x, z) == game::Kind::Water ? 1 : 0;
                if (at(x, z) != game::Kind::Lava) {
                    continue;
                }
                for (int dx = -1; dx <= 1; ++dx) {
                    for (int dz = -1; dz <= 1; ++dz) {
                        INFO("seed " << seed << " lava at " << x << "," << z << " water at " << x + dx << "," << z + dz);
                        REQUIRE(at(x + dx, z + dz) != game::Kind::Water);
                    }
                }
            }
        }
    }
    REQUIRE(lava > 0);
    REQUIRE(water > 0);
}

TEST_CASE("Dungeon bases have a diggable route between them", "[cactus-dungeon][headless]") {
    World world;
    std::vector<std::pair<int, int>> hearts;
    for (auto [entity, cell, heart] : world.registry.view<Cell, game::Heart>().each()) {
        REQUIRE(world.registry.get<game::Tile>(entity).kind == game::Kind::Floor);
        hearts.emplace_back(cell.x, cell.z);
    }
    REQUIRE(hearts.size() == 2);
    std::array<std::array<bool, kSize>, kSize> seen{};
    std::queue<std::pair<int, int>> pending;
    pending.push(hearts.front());
    while (!pending.empty()) {
        const auto [x, z] = pending.front();
        pending.pop();
        if (x < 0 || z < 0 || x >= kSize || z >= kSize || seen[x][z]) {
            continue;
        }
        const auto entity = world.tile(x, z);
        REQUIRE((entity != entt::null));
        const auto kind = world.registry.get<game::Tile>(entity).kind;
        if (kind != game::Kind::Earth && kind != game::Kind::Gold && kind != game::Kind::Floor) {
            continue;
        }
        seen[x][z] = true;
        pending.emplace(x + 1, z);
        pending.emplace(x - 1, z);
        pending.emplace(x, z + 1);
        pending.emplace(x, z - 1);
    }
    REQUIRE(seen[hearts.back().first][hearts.back().second]);
}

TEST_CASE("Dungeon walk links follow a dug floor", "[cactus-dungeon][headless]") {
    World world;
    world.frame(4);
    auto& walk       = backend::relation_store<territory::Walk>(world.registry);
    const auto edge  = world.tile(6, 4);
    const auto earth = world.tile(7, 4);
    REQUIRE_FALSE(walk.contains(edge, earth));
    world.floor(7, 4);
    world.frame(3);
    REQUIRE(walk.contains(edge, earth));
    REQUIRE(walk.contains(earth, edge));
    REQUIRE_FALSE(walk.contains(edge, world.tile(7, 5)));
}

TEST_CASE("Dungeon claimed bases connect to their hearts", "[cactus-dungeon][headless]") {
    World world;
    world.frame(5);
    const auto& slots = cactus_gen::detail::generated_named_slots().world;
    auto& owned       = backend::relation_store<game::OwnedBy>(world.registry);
    for (auto [entity, cell, heart] : world.registry.view<Cell, game::Heart>().each()) {
        REQUIRE(world.registry.all_of<territory::Connected>(entity));
        const auto player = cell.x == 4 ? slots.Human : slots.Enemy;
        REQUIRE(owned.contains(entity, player));
        const auto corner = world.tile(cell.x + 2, cell.z + 2);
        REQUIRE(owned.contains(corner, player));
        REQUIRE(world.registry.all_of<territory::Connected>(corner));
    }
    REQUIRE_FALSE(world.registry.all_of<territory::Connected>(world.tile(7, 4)));
}

TEST_CASE("Dungeon bridge removal disconnects and rebuilding reconnects", "[cactus-dungeon][headless]") {
    World world;
    const auto player                           = cactus_gen::detail::generated_named_slots().world.Human;
    const auto bridge                           = world.tile(7, 4);
    const auto island                           = world.tile(8, 4);
    world.registry.patch<game::Tile>(bridge, [&](game::Tile& cactus_value) { cactus_value.kind = game::Kind::Water; });
    world.registry.remove<Solid>(bridge);
    world.floor(8, 4);
    auto& owned = backend::relation_store<game::OwnedBy>(world.registry);
    owned.add(island, player, game::OwnedBy{});
    backend::relation_store<territory::BridgePlan>(world.registry).add(player, bridge, territory::BridgePlan{});
    world.frame(5);
    REQUIRE(world.registry.all_of<territory::Connected>(island));
    backend::relation_store<territory::BridgePlan>(world.registry)
        .add(player, bridge, territory::BridgePlan{.sell = true});
    world.frame(4);
    REQUIRE_FALSE(world.registry.all_of<territory::Connected>(island));
    REQUIRE(owned.contains(island, player));
    backend::relation_store<territory::BridgePlan>(world.registry).add(player, bridge, territory::BridgePlan{});
    world.frame(5);
    REQUIRE(world.registry.all_of<territory::Connected>(island));
}

TEST_CASE("Dungeon marks create tasks only for diggable tiles", "[cactus-dungeon][headless]") {
    World world;
    world.mark(7, 4);
    world.mark(7, 5, game::Kind::Rock);
    world.frame(5);
    REQUIRE(world.registry.all_of<tasks::Task>(world.tile(7, 4)));
    REQUIRE_FALSE(world.registry.all_of<tasks::Task>(world.tile(7, 5)));
}

TEST_CASE("Dungeon robots claim the nearest reachable free tasks once", "[cactus-dungeon][headless]") {
    World world;
    world.remove_workers();
    const auto first = world.worker(6, 4);
    const auto second = world.worker(4, 4);
    const auto third = world.worker(3, 4);
    world.mark(7, 4);
    world.mark(7, 6);
    world.mark(kMiddle, kMiddle);
    world.frame(8);
    auto& claims = backend::relation_store<tasks::Claim>(world.registry);
    REQUIRE(claims.size() == 2);
    REQUIRE(claims.contains(first, world.tile(7, 4)));
    REQUIRE(claims.contains(second, world.tile(7, 6)));
    REQUIRE_FALSE(claims.contains(third, world.tile(7, 4)));
    REQUIRE_FALSE(claims.contains(third, world.tile(7, 6)));
    REQUIRE_FALSE(claims.contains(first, world.tile(kMiddle, kMiddle)));
    REQUIRE_FALSE(claims.contains(second, world.tile(kMiddle, kMiddle)));
}

TEST_CASE("Dungeon robots dig and mine through route steps", "[cactus-dungeon][headless]") {
    World world;
    world.remove_workers();
    const auto robot = world.worker(4, 4);
    const auto initial_gold = world.registry.get<game::Player>(world.human()).gold;
    world.mark(7, 4);
    world.mark(8, 4, game::Kind::Gold);
    // The dug floor at (7, 4) is claimable at once, so the robot claims it before it mines (8, 4).
    world.frames_until(360, [&] { return world.registry.get<game::Tile>(world.tile(8, 4)).kind == game::Kind::Floor; });
    world.frame(2);
    REQUIRE(world.registry.get<game::Tile>(world.tile(7, 4)).kind == game::Kind::Floor);
    REQUIRE(world.registry.get<game::Tile>(world.tile(8, 4)).kind == game::Kind::Floor);
    REQUIRE_FALSE(world.registry.all_of<Solid>(world.tile(8, 4)));
    REQUIRE(world.registry.get<game::Player>(world.human()).gold > initial_gold);
    REQUIRE(world.registry.get<units::Unit>(robot).xp > 0);
    REQUIRE(backend::relation_store<tasks::Located>(world.registry).contains(robot, world.tile(7, 4)));
    REQUIRE_FALSE(backend::relation_store<tasks::DigMark>(world.registry).contains(world.human(), world.tile(8, 4)));
}

TEST_CASE("Dungeon infinite gold pays repeatedly without disappearing", "[cactus-dungeon][headless]") {
    World world;
    world.remove_workers();
    const auto robot = world.worker(6, 4);
    world.mark(7, 4, game::Kind::InfiniteGold);
    const auto gold         = [&] { return world.registry.get<game::Player>(world.human()).gold; };
    const auto xp           = [&] { return world.registry.get<units::Unit>(robot).xp; };
    const auto initial_gold = gold();
    world.frames_until(180, [&] { return gold() > initial_gold && xp() > 0; });
    const auto first_gold = gold();
    const auto first_xp   = xp();
    REQUIRE(first_gold > initial_gold);
    REQUIRE(first_xp > 0);
    world.frames_until(180, [&] { return gold() > first_gold && xp() > first_xp; });
    REQUIRE(world.registry.get<game::Player>(world.human()).gold > first_gold);
    REQUIRE(world.registry.get<units::Unit>(robot).xp > first_xp);
    REQUIRE(world.registry.get<game::Tile>(world.tile(7, 4)).kind == game::Kind::InfiniteGold);
    REQUIRE(world.registry.all_of<Solid>(world.tile(7, 4)));
}

TEST_CASE("Dungeon floor marks cannot trap a worker in an invalid digging claim", "[cactus-dungeon][headless]") {
    World world;
    world.remove_workers();
    const auto robot = world.worker(4, 4);
    const auto floor = world.tile(5, 4);
    backend::relation_store<tasks::DigMark>(world.registry).add(world.human(), floor, tasks::DigMark{});
    world.frame(8);
    REQUIRE_FALSE(backend::relation_store<tasks::Claim>(world.registry).contains(robot, floor));
    REQUIRE_FALSE(world.registry.all_of<tasks::Task>(floor));
}

TEST_CASE("Dungeon canceled marks release claims and accumulated work", "[cactus-dungeon][headless]") {
    World world;
    world.remove_workers();
    const auto robot = world.worker(6, 4);
    const auto target = world.tile(7, 4);
    world.mark(7, 4);
    world.frame(10);
    REQUIRE(backend::relation_store<tasks::Claim>(world.registry).contains(robot, target));
    REQUIRE(world.registry.get<tasks::Work>(target).progress > 0.0F);
    backend::relation_store<tasks::DigMark>(world.registry).erase(world.human(), target);
    world.frame(5);
    REQUIRE_FALSE(backend::relation_store<tasks::Claim>(world.registry).contains(robot, target));
    REQUIRE_FALSE(world.registry.all_of<tasks::Work>(target));
    REQUIRE(world.registry.get<game::Tile>(target).kind == game::Kind::Earth);
}

TEST_CASE("Dungeon robots claim neutral floor next to their territory", "[cactus-dungeon][headless]") {
    World world;
    world.remove_workers();
    const auto robot = world.worker(6, 4);
    world.floor(7, 4);
    world.floor(kMiddle, kMiddle);
    world.frame(180);
    auto& owned = backend::relation_store<game::OwnedBy>(world.registry);
    REQUIRE(owned.contains(world.tile(7, 4), world.human()));
    REQUIRE_FALSE(owned.has_from(world.tile(kMiddle, kMiddle)));
    REQUIRE(world.registry.all_of<territory::Connected>(world.tile(7, 4)));
    REQUIRE(world.registry.get<units::Unit>(robot).xp > 0);
}

TEST_CASE("Dungeon floor claiming keeps multiple supports and cancels the final one", "[cactus-dungeon][headless]") {
    World world;
    world.remove_workers();
    world.floor(kMiddle, kMiddle);
    world.floor(kMiddle - 1, kMiddle);
    world.floor(kMiddle, kMiddle - 1);
    const auto robot = world.worker(kMiddle - 1, kMiddle);
    const auto target = world.tile(kMiddle, kMiddle);
    auto& owned = backend::relation_store<game::OwnedBy>(world.registry);
    owned.add(world.tile(kMiddle - 1, kMiddle), world.human(), {});
    owned.add(world.tile(kMiddle, kMiddle - 1), world.human(), {});
    world.frame(8);
    REQUIRE(world.registry.all_of<tasks::Task>(target));
    owned.erase_from(world.tile(kMiddle - 1, kMiddle));
    owned.compact();
    world.frame(8);
    REQUIRE(world.registry.all_of<tasks::Task>(target));
    SECTION("remaining support permits claiming") {
        world.frames_until(180, [&] { return owned.contains(target, world.human()); });
        REQUIRE(owned.contains(target, world.human()));
    }
    SECTION("removing the final support cancels work") {
        owned.erase_from(world.tile(kMiddle, kMiddle - 1));
        owned.compact();
        world.frame(180);
        REQUIRE_FALSE(owned.has_from(target));
        REQUIRE_FALSE(world.registry.all_of<tasks::Task>(target));
        REQUIRE_FALSE(backend::relation_store<tasks::Claim>(world.registry).contains(robot, target));
    }
}

TEST_CASE("Dungeon floor claiming uses the worker faction", "[cactus-dungeon][headless]") {
    World world;
    world.remove_workers();
    world.floor(kMiddle, kMiddle);
    world.floor(kMiddle - 1, kMiddle);
    const auto robot = world.worker(kMiddle - 1, kMiddle);
    const auto blue = cactus_gen::detail::generated_named_slots().world.Enemy;
    auto& commands = backend::relation_store<tasks::Commands>(world.registry);
    commands.erase_from(robot);
    commands.compact();
    commands.add(robot, blue, {});
    auto& owned = backend::relation_store<game::OwnedBy>(world.registry);
    owned.add(world.tile(kMiddle - 1, kMiddle), blue, {});
    world.frames_until(180, [&] { return owned.contains(world.tile(kMiddle, kMiddle), blue); });
    REQUIRE(owned.contains(world.tile(kMiddle, kMiddle), blue));
    REQUIRE_FALSE(owned.contains(world.tile(kMiddle, kMiddle), world.human()));
}

TEST_CASE("Dungeon workers release a task marked only by the other faction", "[cactus-dungeon][headless]") {
    World world;
    world.remove_workers();
    const auto robot = world.worker(6, 4);
    const auto target = world.tile(7, 4);
    world.mark(7, 4);
    world.frame(10);
    auto& marks = backend::relation_store<tasks::DigMark>(world.registry);
    marks.erase(world.human(), target);
    marks.add(cactus_gen::detail::generated_named_slots().world.Enemy, target, tasks::DigMark{});
    world.frame(5);
    REQUIRE_FALSE(backend::relation_store<tasks::Claim>(world.registry).contains(robot, target));
}

TEST_CASE("Dungeon XP thresholds raise unit stats through level ten", "[cactus-dungeon][headless][levels]") {
    constexpr std::array thresholds{0, 100, 300, 600, 1000, 1500, 2100, 2800, 3600, 4500};
    for (std::size_t i = 1; i < thresholds.size(); ++i) {
        const auto previous = units::stats_for(units::Unit{.xp = thresholds[i] - 1});
        const auto current  = units::stats_for(units::Unit{.xp = thresholds[i]});
        REQUIRE(previous.level == static_cast<int>(i));
        REQUIRE(current.level == static_cast<int>(i + 1));
        REQUIRE(current.max_health > previous.max_health);
        REQUIRE(current.attack > previous.attack);
        REQUIRE(current.defense > previous.defense);
        REQUIRE(current.work_speed > previous.work_speed);
        const auto knight = units::stats_for(units::Unit{.kind = units::UnitKind::Knight, .xp = thresholds[i]});
        REQUIRE(knight.max_health > current.max_health);
        REQUIRE(knight.attack > current.attack);
        REQUIRE(knight.defense > current.defense);
    }
    REQUIRE(units::stats_for(units::Unit{.xp = -10}).level == 1);
    REQUIRE(units::stats_for(units::Unit{.xp = 100000}).level == 10);
}

TEST_CASE("Dungeon robots gain XP for every worker activity", "[cactus-dungeon][headless][levels]") {
    World world;
    world.remove_workers();
    const auto robot = world.worker(4, 4);
    auto& unit       = world.registry.get<units::Unit>(robot);
    constexpr std::array activities{units::Activity::Dig,
                                    units::Activity::Mine,
                                    units::Activity::Build,
                                    units::Activity::Claim,
                                    units::Activity::Combat};
    for (const auto activity : activities) {
        const auto before = unit.xp;
        cactus_headless_test::dispatch_boundary_event(world.registry, units::GainXPEvent{.activity = activity});
        REQUIRE(unit.xp > before);
    }
    const auto before = unit.xp;
    cactus_headless_test::dispatch_boundary_event(world.registry,
                                                  units::GainXPEvent{.activity = units::Activity::Train});
    REQUIRE(unit.xp == before);
}

TEST_CASE("Dungeon level ups grow health and keep XP bounded", "[cactus-dungeon][headless][levels]") {
    World world;
    world.remove_workers();
    const auto robot  = world.worker(4, 4);
    auto& unit        = world.registry.get<units::Unit>(robot);
    world.registry.patch<units::Unit>(robot, [&](auto& written) { written.xp = 99; });
    const auto before = unit.health;
    cactus_headless_test::dispatch_boundary_event(world.registry, units::GainXPEvent{.activity = units::Activity::Dig});
    REQUIRE(units::stats_for(unit).level == 2);
    REQUIRE(unit.health > before);
    world.registry.patch<units::Unit>(robot, [&](auto& written) { written.xp = 4499; });
    for (int i = 0; i < 3; ++i) {
        cactus_headless_test::dispatch_boundary_event(world.registry,
                                                      units::GainXPEvent{.activity = units::Activity::Combat});
    }
    REQUIRE(unit.xp == 4500);
    REQUIRE(units::stats_for(unit).level == 10);
}

TEST_CASE("Dungeon knights gain XP from combat and training", "[cactus-dungeon][headless][levels]") {
    World world;
    world.remove_workers();
    const auto robot = world.worker(4, 4);
    auto& unit       = world.registry.get<units::Unit>(robot);
    world.registry.patch<units::Unit>(robot, [&](auto& written) { written.kind = units::UnitKind::Knight; });
    world.registry.patch<units::Unit>(robot, [&](auto& written) { written.health = 300.0F; });
    cactus_headless_test::dispatch_boundary_event(world.registry,
                                                  units::GainXPEvent{.activity = units::Activity::Combat});
    const auto combat = unit.xp;
    REQUIRE(combat > 0);
    cactus_headless_test::dispatch_boundary_event(world.registry,
                                                  units::GainXPEvent{.activity = units::Activity::Train});
    REQUIRE(unit.xp > combat);
    const auto trained = unit.xp;
    cactus_headless_test::dispatch_boundary_event(world.registry, units::GainXPEvent{.activity = units::Activity::Dig});
    REQUIRE(unit.xp == trained);
}

TEST_CASE("Dungeon working grants XP and higher levels work faster", "[cactus-dungeon][headless][levels]") {
    const auto progress = [](int xp) {
        World world;
        world.remove_workers();
        const auto robot                          = world.worker(6, 4);
        world.registry.patch<units::Unit>(robot, [&](units::Unit& cactus_value) { cactus_value.xp = xp; });
        world.mark(7, 4);
        world.frame(20);
        return world.registry.get<tasks::Work>(world.tile(7, 4)).progress;
    };
    const auto novice = progress(0);
    REQUIRE(novice > 0.0F);
    REQUIRE(progress(4500) > novice);

    World world;
    world.remove_workers();
    const auto robot = world.worker(6, 4);
    world.mark(7, 4);
    world.frames_until(90, [&] { return world.registry.get<units::Unit>(robot).xp > 0; });
    REQUIRE(world.registry.get<units::Unit>(robot).xp > 0);
}

TEST_CASE("Dungeon units walk between tile centers and face their next tile", "[cactus-dungeon][headless][walking]") {
    World world;
    world.remove_workers();
    const auto walker =
        cactus_gen::detail::small_map::create_recruit(world.registry, Vector3{2.5F, 1.25F, 4.5F}, world.tile(2, 2));
    world.frame(2);
    auto& located  = backend::relation_store<tasks::Located>(world.registry);
    auto& headings = backend::relation_store<tasks::Heading>(world.registry);
    bool between      = false;
    float previous_x  = world.registry.get<Transform>(walker).position.x;
    float longest     = 0.0F;
    bool faced_east   = false;
    bool arrived      = false;
    for (int i = 0; i < 240 && !arrived; ++i) {
        for (int x = 2; x < 5 && !headings.has_from(walker); ++x) {
            if (located.contains(walker, world.tile(x, 4))) {
                headings.add(walker, world.tile(x + 1, 4), {});
            }
        }
        world.frame();
        const auto& pose = world.registry.get<Transform>(walker);
        const float x    = pose.position.x;
        longest          = std::max(longest, std::abs(x - previous_x));
        REQUIRE(x >= previous_x - 0.0001F);
        previous_x = x;
        between    = between || (x > 2.6F && x < 3.4F) || (x > 3.6F && x < 4.4F);
        if (x > 2.6F && x < 5.4F) {
            faced_east = faced_east || (std::abs(pose.rotation.y - 0.7071F) < 0.01F && std::abs(pose.rotation.w - 0.7071F) < 0.01F);
        }
        arrived = backend::relation_store<tasks::Located>(world.registry).contains(walker, world.tile(5, 4));
    }
    REQUIRE(arrived);
    REQUIRE(between);
    REQUIRE(faced_east);
    REQUIRE(longest < 0.25F);
    REQUIRE(world.registry.get<Transform>(walker).position.x == 5.5F);
}

TEST_CASE("Dungeon units walk faster with level and kind", "[cactus-dungeon][headless][walking]") {
    units::Unit novice{.kind = units::UnitKind::Robot, .xp = 0, .health = 100.0F};
    units::Unit veteran{.kind = units::UnitKind::Robot, .xp = 4500, .health = 100.0F};
    units::Unit knight{.kind = units::UnitKind::Knight, .xp = 0, .health = 300.0F};
    REQUIRE(units::stats_for(veteran).move_speed > units::stats_for(novice).move_speed);
    REQUIRE(units::stats_for(knight).move_speed != units::stats_for(novice).move_speed);
}

TEST_CASE("Dungeon unit clips follow their state and restart only on change", "[cactus-dungeon][headless][animation]") {
    namespace animation = cactus_gen::animation;
    using Animator      = cactus_gen::stdlib::render::models::ModelAnimator;
    using Playback      = cactus_gen::stdlib::render::models::ModelPlayback;
    World world;
    world.remove_workers();
    const auto robot = world.worker(5, 4);
    world.mark(7, 4, game::Kind::InfiniteGold);
    world.frame();
    REQUIRE(world.registry.get<Animator>(robot).clip == animation::ROBOT_CLIPS.idle);
    bool walked  = false;
    int switches = 0;
    int previous = world.registry.get<Animator>(robot).clip;
    int revision = world.registry.get<Playback>(robot).revision;
    for (int i = 0; i < 180; ++i) {
        world.frame();
        const auto& animator = world.registry.get<Animator>(robot);
        const int current    = world.registry.get<Playback>(robot).revision;
        const bool changed   = animator.clip != previous;
        walked               = walked || animator.clip == animation::ROBOT_CLIPS.walk;
        REQUIRE(current - revision == (changed ? 1 : 0));
        switches += changed ? 1 : 0;
        previous = animator.clip;
        revision = current;
    }
    REQUIRE(walked);
    REQUIRE(previous == animation::ROBOT_CLIPS.work);
    REQUIRE(switches == 2);
}

TEST_CASE("Dungeon units use the CC0 robot and knight models", "[cactus-dungeon][headless][animation]") {
    namespace animation = cactus_gen::animation;
    using Animator      = cactus_gen::stdlib::render::models::ModelAnimator;
    World world;
    world.frame(2);
    for (auto [entity, unit, animator] : world.registry.view<units::Unit, Animator>().each()) {
        REQUIRE(animator.clip == animation::clip_for(unit.kind, animation::Pose::Idle));
    }
    REQUIRE(animation::clip_for(units::UnitKind::Knight, animation::Pose::Walk) == animation::KNIGHT_CLIPS.walk);
    REQUIRE(animation::KNIGHT_CLIPS.walk != animation::ROBOT_CLIPS.walk);
    const auto art = std::filesystem::path(__FILE__).parent_path().parent_path() / "examples" / "cactus-dungeon" / "art";
    REQUIRE(std::filesystem::exists(art / "generate_textures.py"));
    REQUIRE_FALSE(std::filesystem::exists(art / "robot.glb"));
    REQUIRE_FALSE(std::filesystem::exists(art / "knight.glb"));
}

TEST_CASE("Dungeon idle robots wander inside their territory", "[cactus-dungeon][headless][walking]") {
    World world;
    world.remove_workers();
    const auto robot = world.worker(4, 4);
    auto& located    = backend::relation_store<tasks::Located>(world.registry);
    auto& owned      = backend::relation_store<game::OwnedBy>(world.registry);
    int moves        = 0;
    entt::entity at  = world.tile(4, 4);
    for (int i = 0; i < 600 && moves < 4; ++i) {
        world.frame();
        for (int x = 1; x < 9; ++x) {
            for (int z = 1; z < 9; ++z) {
                const auto tile = world.tile(x, z);
                if (tile != at && located.contains(robot, tile)) {
                    REQUIRE(owned.contains(tile, world.human()));
                    at = tile;
                    ++moves;
                }
            }
        }
    }
    REQUIRE(moves >= 2);
}

TEST_CASE("Dungeon attack requests keep their target and release work", "[cactus-dungeon][headless][orders]") {
    World world;
    world.remove_workers();
    const auto robot = world.worker(6, 4);
    world.mark(7, 4, game::Kind::InfiniteGold);
    world.frame(8);
    const auto destination = world.worker(kEnemy + 1, kEnemy + 1);
    auto& commands         = backend::relation_store<tasks::Commands>(world.registry);
    commands.erase_from(destination);
    commands.add(destination, cactus_gen::detail::generated_named_slots().world.Enemy, {});
    backend::generated_process_root_event(world.registry, units::AttackRequestedEvent{destination}, robot);
    world.frame(2);
    REQUIRE(world.registry.all_of<units::Order::AttackUnit>(robot));
    REQUIRE(world.registry.get<units::Order::AttackUnit>(robot).target == destination);
    REQUIRE_FALSE(backend::relation_store<tasks::Claim>(world.registry).has_from(robot));
}

TEST_CASE("Dungeon attack orders end when their target is gone", "[cactus-dungeon][headless][orders]") {
    World world;
    world.remove_workers();
    const auto robot = world.worker(6, 4);
    world.frame(2);
    SECTION("a request whose target can't be attacked is dropped") {
        backend::generated_process_root_event(world.registry, units::AttackRequestedEvent{world.tile(5, 4)}, robot);
        world.frame(2);
        REQUIRE(world.registry.all_of<units::Order::Auto>(robot));
        REQUIRE(world.registry.all_of<units::OrderRequest::None>(robot));
    }
    SECTION("a destroyed unit") {
        const auto enemy = world.worker(kEnemy + 1, kEnemy + 1);
        backend::generated_process_root_event(world.registry, units::AttackRequestedEvent{enemy}, robot);
        world.frame(2);
        REQUIRE(world.registry.get<units::Order::AttackUnit>(robot).target == enemy);
        world.registry.patch<units::Unit>(enemy, [&](units::Unit& cactus_value) { cactus_value.health = 0.0F; });
        world.frames_until(600, [&] { return !world.registry.valid(enemy); });
        REQUIRE_FALSE(world.registry.valid(enemy));
        world.frame(3);
        REQUIRE(world.registry.all_of<units::Order::Auto>(robot));
    }
    SECTION("a fallen heart") {
        const auto heart = world.tile(kSize - 5, kSize - 5);
        backend::generated_process_root_event(world.registry, units::AttackRequestedEvent{heart}, robot);
        world.frame(2);
        REQUIRE(world.registry.get<units::Order::AttackHeart>(robot).target == heart);
        world.registry.patch<game::Heart>(heart, [&](game::Heart& cactus_value) { cactus_value.health = 0.0F; });
        world.frame(3);
        REQUIRE_FALSE(world.registry.all_of<game::Heart>(heart));
        REQUIRE(world.registry.all_of<units::Order::Auto>(robot));
    }
    REQUIRE(backend::runtime_fault_count() == 0);
}

TEST_CASE("Dungeon larger starting crews stay on owned walkable tiles", "[cactus-dungeon][headless][crews]") {
    World world(7, 10);
    world.frame(4);
    REQUIRE(world.registry.view<game::Robot>().size() == 20);
    auto& locations = backend::relation_store<tasks::Located>(world.registry);
    auto& commands  = backend::relation_store<tasks::Commands>(world.registry);
    auto& owned     = backend::relation_store<game::OwnedBy>(world.registry);
    for (const auto robot : world.registry.view<game::Robot>()) {
        REQUIRE(commands.has_from(robot));
        int places = 0;
        locations.for_each_from(robot, [&](const auto& place) {
            ++places;
            REQUIRE(world.registry.get<game::Tile>(place.to).kind == game::Kind::Floor);
            REQUIRE(owned.has_from(place.to));
        });
        REQUIRE(places == 1);
    }
}

TEST_CASE("Dungeon room plans charge once and reject invalid ground", "[cactus-dungeon][rooms][headless]") {
    World world(7, 0);
    world.frame(8);
    namespace rooms  = cactus_gen::rooms;
    auto& plans      = backend::relation_store<rooms::RoomPlan>(world.registry);
    const auto valid = world.tile(3, 3);
    REQUIRE(world.registry.all_of<territory::Connected>(valid));
    const auto wall         = world.tile(7, 3);
    const auto neutral      = world.tile(8, 3);
    const auto disconnected = world.tile(9, 3);
    world.floor(8, 3);
    world.floor(9, 3);
    backend::relation_store<game::OwnedBy>(world.registry).add(disconnected, world.human(), {});
    const auto gold = world.registry.get<game::Player>(world.human()).gold;
    for (const auto tile : {valid, wall, neutral, disconnected}) {
        plans.add(world.human(), tile, rooms::RoomPlan{.kind = rooms::RoomKind::Lair});
    }
    world.frame(5);
    REQUIRE(world.registry.all_of<rooms::RoomTile>(valid));
    for (const auto tile : {wall, neutral, disconnected}) {
        REQUIRE_FALSE(world.registry.all_of<rooms::RoomTile>(tile));
    }
    REQUIRE(world.registry.get<game::Player>(world.human()).gold == gold - rooms::price(rooms::RoomKind::Lair));
    plans.add(world.human(), valid, rooms::RoomPlan{.kind = rooms::RoomKind::Farm});
    world.frame(3);
    REQUIRE(world.registry.get<rooms::RoomTile>(valid).kind == rooms::RoomKind::Lair);
    REQUIRE(world.registry.get<game::Player>(world.human()).gold == gold - rooms::price(rooms::RoomKind::Lair));
    world.registry.patch<game::Player>(world.human(), [&](game::Player& cactus_value) { cactus_value.gold = 0; });
    plans.add(world.human(), world.tile(3, 4), rooms::RoomPlan{.kind = rooms::RoomKind::Farm});
    world.frame(3);
    REQUIRE_FALSE(world.registry.all_of<rooms::RoomTile>(world.tile(3, 4)));
}

TEST_CASE("Dungeon rooms merge by oldest tile and selling shrinks capacity", "[cactus-dungeon][rooms][headless]") {
    World world(7, 0);
    world.frame(8);
    namespace rooms  = cactus_gen::rooms;
    auto& plans      = backend::relation_store<rooms::RoomPlan>(world.registry);
    const auto left  = world.tile(3, 3);
    const auto gap   = world.tile(4, 3);
    const auto right = world.tile(5, 3);
    for (const auto tile : {left, right}) {
        plans.add(world.human(), tile, rooms::RoomPlan{.kind = rooms::RoomKind::Lair});
    }
    world.frame(5);
    REQUIRE(world.registry.view<rooms::RoomStats>().size() == 2);
    REQUIRE(world.registry.get<rooms::RoomStats>(left).capacity == 1);
    REQUIRE(world.registry.get<rooms::RoomStats>(right).capacity == 1);
    auto& membership = backend::derived_relation<rooms::Room>(world.registry);
    REQUIRE(membership.contains(left, left));
    REQUIRE(membership.contains(right, right));
    plans.add(world.human(), gap, rooms::RoomPlan{.kind = rooms::RoomKind::Lair});
    world.frame(5);
    REQUIRE(world.registry.view<rooms::RoomStats>().size() == 1);
    REQUIRE(membership.contains(right, left));
    REQUIRE(world.registry.get<rooms::RoomStats>(left).capacity == 3);
    const auto gold = world.registry.get<game::Player>(world.human()).gold;
    plans.add(world.human(), gap, rooms::RoomPlan{.sell = true});
    world.frame(5);
    REQUIRE_FALSE(world.registry.all_of<rooms::RoomTile>(gap));
    REQUIRE(world.registry.get<game::Tile>(gap).kind == game::Kind::Floor);
    REQUIRE(backend::relation_store<game::OwnedBy>(world.registry).contains(gap, world.human()));
    REQUIRE(world.registry.get<game::Player>(world.human()).gold == gold + rooms::price(rooms::RoomKind::Lair) / 2);
    REQUIRE(world.registry.view<rooms::RoomStats>().size() == 2);
    REQUIRE(world.registry.get<rooms::RoomStats>(left).capacity == 1);
    REQUIRE(world.registry.get<rooms::RoomStats>(right).capacity == 1);
}

TEST_CASE("Dungeon disconnected rooms stay built but inactive", "[cactus-dungeon][rooms][headless]") {
    World world(7, 0);
    world.frame(8);
    namespace rooms                             = cactus_gen::rooms;
    const auto bridge                           = world.tile(7, 4);
    const auto island                           = world.tile(8, 4);
    world.registry.patch<game::Tile>(bridge, [&](game::Tile& cactus_value) { cactus_value.kind = game::Kind::Water; });
    world.registry.remove<Solid>(bridge);
    world.floor(8, 4);
    backend::relation_store<game::OwnedBy>(world.registry).add(island, world.human(), {});
    auto& bridges = backend::relation_store<territory::BridgePlan>(world.registry);
    bridges.add(world.human(), bridge, {});
    world.frame(8);
    backend::relation_store<rooms::RoomPlan>(world.registry)
        .add(world.human(), island, rooms::RoomPlan{.kind = rooms::RoomKind::Farm});
    world.frame(5);
    REQUIRE(world.registry.all_of<rooms::ActiveRoom>(island));
    bridges.add(world.human(), bridge, territory::BridgePlan{.sell = true});
    world.frame(5);
    REQUIRE(world.registry.all_of<rooms::RoomTile, rooms::RoomStats>(island));
    REQUIRE_FALSE(world.registry.all_of<rooms::ActiveRoom>(island));
    bridges.add(world.human(), bridge, {});
    world.frame(8);
    REQUIRE(world.registry.all_of<rooms::ActiveRoom>(island));
}

TEST_CASE("Dungeon painted bridges cost gold and refund half on sale", "[cactus-dungeon][rooms][headless]") {
    World world(7, 0);
    world.frame(8);
    namespace rooms    = cactus_gen::rooms;
    const auto bridge  = world.tile(7, 4);
    const auto distant = world.tile(10, 4);
    for (const auto tile : {bridge, distant}) {
        world.registry.patch<game::Tile>(tile, [&](game::Tile& cactus_value) { cactus_value.kind = game::Kind::Water; });
        world.registry.remove<Solid>(tile);
    }
    world.frame(2);
    auto& plans     = backend::relation_store<rooms::RoomPlan>(world.registry);
    const auto gold = world.registry.get<game::Player>(world.human()).gold;
    for (const auto tile : {bridge, distant, world.tile(3, 3)}) {
        plans.add(world.human(), tile, rooms::RoomPlan{.kind = rooms::RoomKind::Bridge});
    }
    world.frame(8);
    REQUIRE(world.registry.all_of<territory::Bridge>(bridge));
    REQUIRE_FALSE(world.registry.all_of<territory::Bridge>(distant));
    REQUIRE_FALSE(world.registry.all_of<territory::Bridge>(world.tile(3, 3)));
    REQUIRE_FALSE(world.registry.all_of<rooms::RoomTile>(bridge));
    REQUIRE(world.registry.get<game::Player>(world.human()).gold == gold - rooms::price(rooms::RoomKind::Bridge));
    plans.add(world.human(), bridge, rooms::RoomPlan{.kind = rooms::RoomKind::Bridge, .sell = true});
    world.frame(8);
    REQUIRE_FALSE(world.registry.all_of<territory::Bridge>(bridge));
    REQUIRE(world.registry.get<game::Tile>(bridge).kind == game::Kind::Water);
    REQUIRE_FALSE(backend::relation_store<game::OwnedBy>(world.registry).has_from(bridge));
    REQUIRE(world.registry.get<game::Player>(world.human()).gold == gold - rooms::price(rooms::RoomKind::Bridge) / 2);
}

TEST_CASE("Dungeon separate six and four tile lairs retain their own capacity", "[cactus-dungeon][rooms][headless]") {
    World world(7, 0);
    world.frame(8);
    namespace rooms = cactus_gen::rooms;
    auto& plans     = backend::relation_store<rooms::RoomPlan>(world.registry);
    const std::array<std::pair<int, int>, 10> tiles{
        {{2, 2}, {2, 3}, {2, 4}, {3, 2}, {3, 3}, {3, 4}, {5, 2}, {5, 3}, {6, 2}, {6, 3}}};
    for (const auto [x, z] : tiles) {
        plans.add(world.human(), world.tile(x, z), rooms::RoomPlan{.kind = rooms::RoomKind::Lair});
    }
    world.frame(8);
    REQUIRE(world.registry.view<rooms::RoomStats>().size() == 2);
    REQUIRE(world.registry.get<rooms::RoomStats>(world.tile(2, 2)).capacity == 6);
    REQUIRE(world.registry.get<rooms::RoomStats>(world.tile(5, 2)).capacity == 4);
    plans.add(world.human(), world.tile(4, 3), rooms::RoomPlan{.kind = rooms::RoomKind::Lair});
    world.frame(8);
    REQUIRE(world.registry.view<rooms::RoomStats>().size() == 1);
    REQUIRE(world.registry.get<rooms::RoomStats>(world.tile(2, 2)).capacity == 11);
    REQUIRE(backend::derived_relation<rooms::Room>(world.registry).contains(world.tile(6, 3), world.tile(2, 2)));
}

TEST_CASE("Dungeon recruitment requires a free bed and food", "[cactus-dungeon][knights][headless]") {
    namespace rooms   = cactus_gen::rooms;
    namespace knights = cactus_gen::knights;
    World world(7, 0);
    world.frame(8);
    auto& plans = backend::relation_store<rooms::RoomPlan>(world.registry);
    backend::generated_process_root_event(world.registry, knights::RecruitRequestedEvent{}, world.human());
    world.frame(8);
    REQUIRE(world.registry.view<knights::Knight>().size() == 0);
    plans.add(world.human(), world.tile(3, 3), rooms::RoomPlan{.kind = rooms::RoomKind::Lair});
    world.frame(8);
    REQUIRE(world.registry.view<knights::Knight>().size() == 0);
    plans.add(world.human(), world.tile(5, 3), rooms::RoomPlan{.kind = rooms::RoomKind::Farm});
    world.frame(8);
    world.registry.patch<knights::FarmStock>(world.tile(5, 3), [&](knights::FarmStock& cactus_value) { cactus_value.food = 2; });
    world.frame(12);
    REQUIRE(world.registry.view<knights::Knight>().size() == 1);
    for (const auto knight : world.registry.view<knights::Knight>()) {
        REQUIRE(backend::relation_store<tasks::Commands>(world.registry).contains(knight, world.human()));
        REQUIRE(backend::relation_store<knights::Sleeps>(world.registry).contains(knight, world.tile(3, 3)));
        REQUIRE(backend::relation_store<tasks::Located>(world.registry).contains(knight, world.tile(4, 4)));
        REQUIRE(world.registry.get<units::Unit>(knight).kind == units::UnitKind::Knight);
    }
    REQUIRE(world.registry.get<knights::FarmStock>(world.tile(5, 3)).food == 1);
    REQUIRE(world.registry.get<knights::BedFill>(world.tile(3, 3)).count == 1);
    backend::generated_process_root_event(world.registry, knights::RecruitRequestedEvent{}, world.human());
    world.frame(12);
    REQUIRE(world.registry.view<knights::Knight>().size() == 1);
}

TEST_CASE("Dungeon knights travel to food and their beds", "[cactus-dungeon][knights][headless]") {
    namespace rooms   = cactus_gen::rooms;
    namespace knights = cactus_gen::knights;
    World world(7, 0);
    world.frame(8);
    auto& plans = backend::relation_store<rooms::RoomPlan>(world.registry);
    plans.add(world.human(), world.tile(2, 2), rooms::RoomPlan{.kind = rooms::RoomKind::Lair});
    plans.add(world.human(), world.tile(6, 6), rooms::RoomPlan{.kind = rooms::RoomKind::Farm});
    world.frame(8);
    auto& food  = world.registry.get<knights::FarmStock>(world.tile(6, 6));
    world.registry.patch<knights::FarmStock>(world.tile(6, 6), [&](auto& written) { written.food = 3; });
    world.registry.emplace<cactus_gen::stdlib::time::Paused>(world.tile(6, 6));
    backend::generated_process_root_event(world.registry, knights::RecruitRequestedEvent{}, world.human());
    world.frame(12);
    REQUIRE(world.registry.view<knights::Knight>().size() == 1);
    const auto knight = *world.registry.view<knights::Knight>().begin();
    auto& needs       = world.registry.get<knights::Knight>(knight);
    world.registry.patch<knights::Knight>(knight, [&](auto& written) { written.hunger = cactus::duration_from_seconds(6.0F); });
    REQUIRE(food.food == 2);
    auto hungry = needs.hunger;
    for (int i = 0; i < 360 && food.food == 2; ++i) {
        hungry = needs.hunger;
        world.frame();
    }
    REQUIRE(food.food == 1);
    REQUIRE(needs.hunger < hungry - cactus::duration_from_seconds(4.9F));
    REQUIRE(backend::relation_store<tasks::Located>(world.registry).contains(knight, world.tile(6, 6)));
    world.registry.patch<knights::Knight>(knight, [&](auto& written) { written.fatigue = cactus::duration_from_seconds(11.0F); });
    world.registry.patch<units::Unit>(knight, [&](units::Unit& cactus_value) { cactus_value.health = 200.0F; });
    backend::generated_process_root_event(world.registry, units::PickedUpEvent{1}, knight);
    world.frame(12);
    REQUIRE(world.registry.all_of<units::Order::Held>(knight));
    REQUIRE(world.registry.get<units::Unit>(knight).health == 200.0F);
    backend::generated_process_root_event(
        world.registry, units::DroppedEvent{world.tile(6, 6), Vector3{6.5F, 1.25F, 6.5F}}, knight);
    world.frame();
    REQUIRE(backend::relation_store<tasks::Located>(world.registry).contains(knight, world.tile(6, 6)));
    for (int i = 0; i < 900 && needs.fatigue >= cactus::duration_from_seconds(10.0F); ++i) {
        world.registry.patch<knights::Knight>(knight, [&](auto& written) { written.hunger = cactus::Duration{}; });
        world.frame();
    }
    REQUIRE(needs.fatigue < cactus::duration_from_seconds(10.0F));
    REQUIRE(backend::relation_store<tasks::Located>(world.registry).contains(knight, world.tile(2, 2)));
    REQUIRE(world.registry.get<units::Unit>(knight).health > 200.0F);
    world.registry.patch<units::Unit>(knight, [&](units::Unit& cactus_value) { cactus_value.health = 0.0F; });
    world.frames_until(100, [&] { return !world.registry.valid(knight); });
    REQUIRE_FALSE(world.registry.valid(knight));
}

TEST_CASE("Dungeon training pays gold for XP and disconnected farms stop growing",
          "[cactus-dungeon][knights][headless]") {
    namespace rooms   = cactus_gen::rooms;
    namespace knights = cactus_gen::knights;
    World world(7, 0);
    world.frame(8);
    auto& plans = backend::relation_store<rooms::RoomPlan>(world.registry);
    plans.add(world.human(), world.tile(3, 3), rooms::RoomPlan{.kind = rooms::RoomKind::Lair});
    plans.add(world.human(), world.tile(5, 3), rooms::RoomPlan{.kind = rooms::RoomKind::Farm});
    plans.add(world.human(), world.tile(5, 5), rooms::RoomPlan{.kind = rooms::RoomKind::Training});
    world.frame(8);
    auto& stock = world.registry.get<knights::FarmStock>(world.tile(5, 3));
    world.registry.patch<knights::FarmStock>(world.tile(5, 3), [&](auto& written) { written.food = 2; });
    backend::generated_process_root_event(world.registry, knights::RecruitRequestedEvent{}, world.human());
    world.frame(12);
    const auto knight = *world.registry.view<knights::Knight>().begin();
    const auto gold   = world.registry.get<game::Player>(world.human()).gold;
    world.frames_until(240, [&] {
        return world.registry.get<units::Unit>(knight).xp >= 5 &&
               world.registry.get<game::Player>(world.human()).gold < gold;
    });
    REQUIRE(world.registry.get<units::Unit>(knight).xp >= 5);
    REQUIRE(world.registry.get<game::Player>(world.human()).gold < gold);
    REQUIRE(stock.food >= 2);
    world.registry.patch<game::Player>(world.human(), [&](game::Player& cactus_value) { cactus_value.gold = 0; });
    const auto xp                                        = world.registry.get<units::Unit>(knight).xp;
    world.frame(90);
    REQUIRE(world.registry.get<units::Unit>(knight).xp == xp);
    REQUIRE(world.registry.get<game::Player>(world.human()).gold == 0);
    backend::relation_store<game::OwnedBy>(world.registry).erase_from(world.tile(5, 3));
    world.frame(3);
    REQUIRE_FALSE(world.registry.all_of<cactus_gen::territory::Connected>(world.tile(5, 3)));
    world.registry.patch<knights::FarmStock>(world.tile(5, 3), [&](auto& written) { written.food = 0; });
    world.frame(90);
    REQUIRE(stock.food == 0);
}

TEST_CASE("Dungeon knights defend their own territory", "[cactus-dungeon][knights][headless]") {
    namespace knights = cactus_gen::knights;
    World world(7, 0);
    world.frame(8);
    const auto defender =
        cactus_gen::detail::small_map::create_recruit(world.registry, Vector3{4.5F, 1.25F, 4.5F}, world.tile(3, 3));
    const auto enemy = world.worker(5, 4);
    auto& commands   = backend::relation_store<tasks::Commands>(world.registry);
    commands.erase_from(enemy);
    commands.add(enemy, cactus_gen::detail::generated_named_slots().world.Enemy, {});
    world.frame(12);
    using Attack = units::Order::AttackUnit;
    REQUIRE(world.registry.all_of<Attack>(defender));
    REQUIRE(world.registry.get<Attack>(defender).target == enemy);
}

TEST_CASE("Dungeon opposing units fight while friendly units do not", "[cactus-dungeon][combat][headless]") {
    World world(7, 0);
    world.frame(8);
    const auto first  = world.worker(4, 4);
    const auto second = world.worker(5, 4);
    SECTION("friendly units") {
        world.frame(90);
        REQUIRE(world.registry.get<units::Unit>(first).health == 100.0F);
        REQUIRE(world.registry.get<units::Unit>(second).health == 100.0F);
        REQUIRE(world.registry.get<game::Heart>(world.tile(4, 4)).health == 2000.0F);
    }
    SECTION("opposing units") {
        auto& commands = backend::relation_store<tasks::Commands>(world.registry);
        commands.erase_from(second);
        commands.add(second, cactus_gen::detail::generated_named_slots().world.Enemy, {});
        world.frames_until(90, [&] {
            return world.registry.get<units::Unit>(first).health < 100.0F &&
                   world.registry.get<units::Unit>(second).health < 100.0F;
        });
        REQUIRE(world.registry.get<units::Unit>(first).health < 100.0F);
        REQUIRE(world.registry.get<units::Unit>(second).health < 100.0F);
        REQUIRE(world.registry.get<units::Unit>(first).health > 0.0F);
    }
}

TEST_CASE("Dungeon equal level knights beat robots and death loses XP", "[cactus-dungeon][combat][headless]") {
    World world(7, 0);
    world.frame(8);
    const auto knight =
        cactus_gen::detail::small_map::create_recruit(world.registry, Vector3{4.5F, 1.25F, 4.5F}, world.tile(3, 3));
    const auto robot                          = world.worker(5, 4);
    world.registry.patch<units::Unit>(robot, [&](units::Unit& cactus_value) { cactus_value.xp = 80; });
    auto& commands                            = backend::relation_store<tasks::Commands>(world.registry);
    commands.erase_from(robot);
    commands.add(robot, cactus_gen::detail::generated_named_slots().world.Enemy, {});
    world.frames_until(400, [&] { return !world.registry.valid(robot); });
    world.frame(2);
    REQUIRE(world.registry.valid(knight));
    REQUIRE_FALSE(world.registry.valid(robot));
    REQUIRE(world.registry.get<units::Unit>(knight).health > 0.0F);
    REQUIRE(world.registry.get<units::Unit>(knight).xp >= 20);
    const auto replacement = world.worker(6, 6);
    REQUIRE(world.registry.get<units::Unit>(replacement).xp == 0);
    world.registry.patch<units::Unit>(replacement, [&](units::Unit& cactus_value) { cactus_value.health = 0.0F; });
    world.frames_until(100, [&] { return !world.registry.valid(replacement); });
    REQUIRE_FALSE(world.registry.valid(replacement));
}

TEST_CASE("Dungeon hearts take damage without attacking", "[cactus-dungeon][combat][headless]") {
    namespace combat = cactus_gen::combat;
    World world(7, 0);
    world.frame(8);
    const auto robot = world.worker(4, 4);
    auto& commands   = backend::relation_store<tasks::Commands>(world.registry);
    commands.erase_from(robot);
    commands.add(robot, cactus_gen::detail::generated_named_slots().world.Enemy, {});
    const auto heart = world.tile(4, 4);
    world.frame(60);
    REQUIRE(world.registry.get<game::Heart>(heart).health < 2000.0F);
    REQUIRE(world.registry.get<units::Unit>(robot).health == 100.0F);
    REQUIRE_FALSE(world.registry.all_of<units::Unit>(heart));
    REQUIRE(world.registry.get<combat::Outcome>(world.human()).status == combat::BattleResult::Active);
}

TEST_CASE("Dungeon simultaneous kills cannot restore dead units through a level gain",
          "[cactus-dungeon][combat][headless]") {
    World world(7, 0);
    world.frame(8);
    const auto first  = world.worker(4, 4);
    const auto second = world.worker(5, 4);
    auto& commands    = backend::relation_store<tasks::Commands>(world.registry);
    commands.erase_from(second);
    commands.add(second, cactus_gen::detail::generated_named_slots().world.Enemy, {});
    for (const auto unit : {first, second}) {
        world.registry.patch<units::Unit>(unit, [&](auto& written) { written.xp = 80; });
        world.registry.patch<units::Unit>(unit, [&](auto& written) { written.health = 0.01F; });
    }
    world.frames_until(100, [&] { return !world.registry.valid(first) && !world.registry.valid(second); });
    REQUIRE_FALSE(world.registry.valid(first));
    REQUIRE_FALSE(world.registry.valid(second));
}

TEST_CASE("Dungeon a fallen heart records victory and defeat", "[cactus-dungeon][combat][headless]") {
    namespace combat = cactus_gen::combat;
    World world(7, 0);
    world.frame(8);
    const auto enemy = cactus_gen::detail::generated_named_slots().world.Enemy;
    SECTION("human heart falls") {
        world.registry.patch<game::Heart>(world.tile(4, 4), [&](game::Heart& cactus_value) { cactus_value.health = 0.0F; });
        world.frame(2);
        REQUIRE(world.registry.get<combat::Outcome>(world.human()).status == combat::BattleResult::Lost);
        REQUIRE(world.registry.get<combat::Outcome>(enemy).status == combat::BattleResult::Won);
        REQUIRE_FALSE(world.registry.all_of<game::Heart>(world.tile(4, 4)));
        REQUIRE_FALSE(world.registry.all_of<cactus_gen::stdlib::render::models::ModelRenderer>(world.tile(4, 4)));
        REQUIRE(world.registry.all_of<game::Tile>(world.tile(4, 4)));
    }
    SECTION("enemy heart falls") {
        world.registry.patch<game::Heart>(world.tile(kSize - 5, kSize - 5), [&](game::Heart& cactus_value) { cactus_value.health = 0.0F; });
        world.frame(2);
        REQUIRE(world.registry.get<combat::Outcome>(world.human()).status == combat::BattleResult::Won);
        REQUIRE(world.registry.get<combat::Outcome>(enemy).status == combat::BattleResult::Lost);
        world.frame(2);
        REQUIRE(pace(world) == 0.0F);
    }
}

namespace controls = cactus_gen::controls;
namespace camera   = cactus_gen::stdlib::camera::volume;

entt::entity overview() {
    return cactus_gen::detail::generated_named_slots().controls.Overview;
}

Vector2 screen_at(World& world, entt::entity entity) {
    auto position = world.registry.get<Transform>(entity).position;
    if (world.registry.all_of<Cell>(entity) && !world.registry.all_of<game::Heart>(entity)) {
        position.y = world.registry.all_of<Solid>(entity) ? 2.0F : 1.0F;
    }
    return camera::to_screen(world.registry.get<camera::CameraView>(overview()), position).position;
}

void press_key(World& world, int key) {
    cactus_raylib_fake::set_key_down(key, true);
    cactus_raylib_fake::set_key_pressed_this_frame(key, true);
    world.frame();
    cactus_raylib_fake::set_key_pressed_this_frame(key, false);
    cactus_raylib_fake::set_key_down(key, false);
}

TEST_CASE("Dungeon camera pans with arrows, Shift and screen edges, not WASD", "[cactus-dungeon][controls][headless]") {
    World world(7, 0);
    world.frame(8);
    auto& rig = world.registry.get<controls::Rig>(overview());
    cactus_raylib_fake::set_mouse_position(Vector2{640.0F, 360.0F});
    const auto initial = rig.focus;
    for (const int key : {KEY_W, KEY_A, KEY_S, KEY_D}) {
        cactus_raylib_fake::set_key_down(key, true);
        world.frame(5);
        cactus_raylib_fake::set_key_down(key, false);
    }
    REQUIRE(rig.focus.x == initial.x);
    REQUIRE(rig.focus.z == initial.z);
    cactus_raylib_fake::set_key_down(KEY_UP, true);
    world.frame(5);
    cactus_raylib_fake::set_key_down(KEY_UP, false);
    REQUIRE(rig.focus.z < initial.z);
    const auto before_arrow = rig.focus;
    cactus_raylib_fake::set_key_down(KEY_RIGHT, true);
    world.frame(5);
    cactus_raylib_fake::set_key_down(KEY_RIGHT, false);
    const auto plain = rig.focus.x - before_arrow.x;
    REQUIRE(plain > 0.0F);
    const auto before_fast = rig.focus;
    cactus_raylib_fake::set_key_down(KEY_LEFT_SHIFT, true);
    cactus_raylib_fake::set_key_down(KEY_RIGHT, true);
    world.frame(5);
    cactus_raylib_fake::set_key_down(KEY_RIGHT, false);
    cactus_raylib_fake::set_key_down(KEY_LEFT_SHIFT, false);
    REQUIRE(rig.focus.x - before_fast.x > plain * 1.5F);
    const auto before_edge = rig.focus;
    cactus_raylib_fake::set_mouse_position(Vector2{1279.0F, 360.0F});
    world.frame(5);
    REQUIRE(rig.focus.x > before_edge.x);
    REQUIRE(rig.focus.z == before_edge.z);
    cactus_raylib_fake::set_mouse_position(Vector2{640.0F, 360.0F});
    world.frame();
    const auto settled = rig.focus;
    world.frame(5);
    REQUIRE(rig.focus.x == settled.x);
    cactus_raylib_fake::set_mouse_position(Vector2{1279.0F, 360.0F});
    world.frames_until(600, [&] { return rig.focus.x >= static_cast<float>(kSize - 2); });
    world.frame(2);
    REQUIRE(rig.focus.x == static_cast<float>(kSize - 2));
}

TEST_CASE("Dungeon Delete, Page Down and Ctrl arrows turn the camera in eased quarter steps",
          "[cactus-dungeon][controls][headless]") {
    World world(7, 0);
    world.frame(8);
    cactus_raylib_fake::set_mouse_position(Vector2{640.0F, 360.0F});
    auto& rig = world.registry.get<controls::Rig>(overview());
    press_key(world, KEY_PAGE_DOWN);
    REQUIRE(rig.yaw > 0.0F);
    REQUIRE(rig.yaw < 1.5F);
    world.frame(90);
    REQUIRE(rig.yaw == controls::QUARTER);
    press_key(world, KEY_DELETE);
    world.frame(90);
    REQUIRE(rig.yaw == 0.0F);
    for (const int key : {KEY_Q, KEY_E}) {
        press_key(world, key);
    }
    world.frame(90);
    REQUIRE(rig.yaw == 0.0F);
    const auto focus = rig.focus;
    cactus_raylib_fake::set_key_down(KEY_LEFT_CONTROL, true);
    press_key(world, KEY_RIGHT);
    cactus_raylib_fake::set_key_down(KEY_LEFT_CONTROL, false);
    world.frame(90);
    REQUIRE(rig.yaw == controls::QUARTER);
    REQUIRE(rig.focus.x == focus.x);
    REQUIRE(rig.focus.z == focus.z);
}

TEST_CASE("Dungeon Home, End, Ctrl arrows and the wheel zoom within bounds", "[cactus-dungeon][controls][headless]") {
    World world(7, 0);
    world.frame(8);
    cactus_raylib_fake::set_mouse_position(Vector2{640.0F, 360.0F});
    auto& rig = world.registry.get<controls::Rig>(overview());
    const auto start = rig.zoom;
    cactus_raylib_fake::set_key_down(KEY_HOME, true);
    world.frame(5);
    REQUIRE(rig.zoom < start);
    world.frame(600);
    cactus_raylib_fake::set_key_down(KEY_HOME, false);
    REQUIRE(rig.zoom == controls::ZOOM_MIN);
    cactus_raylib_fake::set_key_down(KEY_END, true);
    world.frame(600);
    cactus_raylib_fake::set_key_down(KEY_END, false);
    REQUIRE(rig.zoom == controls::ZOOM_MAX);
    const auto focus = rig.focus;
    cactus_raylib_fake::set_key_down(KEY_LEFT_CONTROL, true);
    cactus_raylib_fake::set_key_down(KEY_UP, true);
    world.frame(5);
    cactus_raylib_fake::set_key_down(KEY_UP, false);
    cactus_raylib_fake::set_key_down(KEY_LEFT_CONTROL, false);
    REQUIRE(rig.zoom < controls::ZOOM_MAX);
    REQUIRE(rig.focus.z == focus.z);
    cactus_raylib_fake::set_mouse_wheel_move(100.0F);
    world.frame();
    REQUIRE(rig.zoom == controls::ZOOM_MIN);
    cactus_raylib_fake::set_mouse_wheel_move(-100.0F);
    world.frame();
    cactus_raylib_fake::set_mouse_wheel_move(0.0F);
    REQUIRE(rig.zoom == controls::ZOOM_MAX);
    const auto& pose = world.registry.get<Transform>(overview());
    const float dx   = pose.position.x - rig.focus.x;
    const float dz   = pose.position.z - rig.focus.z;
    REQUIRE(pose.position.y - rig.focus.y > 1.5F * std::sqrt(dx * dx + dz * dz));
}

TEST_CASE("Dungeon P pauses and resumes the game", "[cactus-dungeon][controls][headless]") {
    namespace session = cactus_gen::session;
    World world(7, 0);
    world.frame(8);
    const auto mode = [&] {
        return world.registry.get<session::Session>(cactus_gen::detail::generated_named_slots().session.Game).mode;
    };
    REQUIRE(mode() == session::SessionMode::Playing);
    press_key(world, KEY_P);
    world.frame();
    REQUIRE(mode() == session::SessionMode::Paused);
    press_key(world, KEY_P);
    world.frame();
    REQUIRE(mode() == session::SessionMode::Playing);
}

TEST_CASE("Dungeon visible floor surfaces follow room and bridge appearance", "[cactus-dungeon][controls][headless]") {
    namespace rooms = cactus_gen::rooms;
    World world(7, 0);
    world.frame(8);
    const auto room   = world.tile(3, 3);
    const auto bridge = world.tile(7, 4);
    const auto water  = world.tile(8, 4);
    for (const auto tile : {bridge, water}) {
        world.registry.patch<game::Tile>(tile, [&](game::Tile& cactus_value) { cactus_value.kind = game::Kind::Water; });
        world.registry.remove<Solid>(tile);
    }
    world.frame(3);
    auto& plans = backend::relation_store<rooms::RoomPlan>(world.registry);
    plans.add(world.human(), room, rooms::RoomPlan{.kind = rooms::RoomKind::Lair});
    plans.add(world.human(), bridge, rooms::RoomPlan{.kind = rooms::RoomKind::Bridge});
    world.frame(8);
    const auto room_texture   = world.registry.get<Cell>(room).texture;
    const auto bridge_texture = world.registry.get<Cell>(bridge).texture;
    REQUIRE(room_texture != world.registry.get<Cell>(world.tile(3, 4)).texture);
    REQUIRE(bridge_texture != world.registry.get<Cell>(water).texture);
    int surfaces = 0;
    for (const auto [entity, cell] : world.registry.view<Cell>().each()) {
        if (cell.y == 0 && cell.x == 3 && cell.z == 3) {
            REQUIRE(cell.texture == room_texture);
            ++surfaces;
        }
        if (cell.y == 0 && cell.x == 7 && cell.z == 4) {
            REQUIRE(cell.texture == bridge_texture);
            ++surfaces;
        }
    }
    REQUIRE(surfaces == 2);
    world.registry.patch<Cell>(room, [&](Cell& cactus_value) { cactus_value.texture = {}; });
    world.frame(2);
    REQUIRE(world.registry.get<Cell>(room).texture == room_texture);
}

namespace hud        = cactus_gen::hud;
namespace statistics = cactus_gen::statistics;
namespace pointer    = cactus_gen::stdlib::pointer;
namespace ui         = cactus_gen::stdlib::ui;
using Parent         = cactus_gen::stdlib::core::Parent;

entt::entity hud_caption(World& world, hud::CaptionKind kind) {
    for (const auto [entity, caption] : world.registry.view<hud::HudCaption>().each()) {
        if (caption.kind == kind) {
            return entity;
        }
    }
    return entt::null;
}

entt::entity hud_button(World& world, hud::Action action) {
    for (const auto [entity, button] : world.registry.view<hud::ActionButton>().each()) {
        if (button.action == action) {
            return entity;
        }
    }
    return entt::null;
}

entt::entity minimap(World& world) {
    const auto ports = world.registry.view<hud::MapPort>();
    REQUIRE(ports.size() == 1);
    return ports.front();
}

// One drawn map quad: the row record of DrawMapTiles and DrawMapUnits.
struct MapQuad {
    Vector3 at;
    CactusColor color;
};

// Draws keep their row records only while digests are on.
struct DrawnRecords {
    DrawnRecords() { backend::drawing_rule_digests() = true; }
    DrawnRecords(const DrawnRecords&)            = delete;
    DrawnRecords& operator=(const DrawnRecords&) = delete;
    DrawnRecords(DrawnRecords&&)                 = delete;
    DrawnRecords& operator=(DrawnRecords&&)      = delete;
    ~DrawnRecords() { backend::drawing_rule_digests() = false; }
};

std::vector<MapQuad> map_quads(std::string_view rule) {
    std::vector<MapQuad> quads;
    for (const auto& draw : backend::render_debug_state().drawing_rule_draws) {
        if (draw.rule != rule) {
            continue;
        }
        REQUIRE(draw.stride == static_cast<int>(sizeof(MapQuad)));
        for (std::size_t offset = 0; offset + sizeof(MapQuad) <= draw.records.size(); offset += sizeof(MapQuad)) {
            MapQuad quad{};
            std::memcpy(&quad, draw.records.data() + offset, sizeof(MapQuad));
            quads.push_back(quad);
        }
    }
    return quads;
}

const MapQuad* quad_at(const std::vector<MapQuad>& quads, float x, float z) {
    const auto found = std::ranges::find_if(
        quads, [&](const MapQuad& quad) { return std::abs(quad.at.x - x) < 0.01F && std::abs(quad.at.z - z) < 0.01F; });
    return found == quads.end() ? nullptr : &*found;
}

bool same_color(const CactusColor& left, const CactusColor& right) {
    return left.r == right.r && left.g == right.g && left.b == right.b && left.a == right.a;
}

CactusColor player_color(World& world, entt::entity player) {
    return world.registry.get<game::Player>(player).color;
}

void press(World& world, entt::entity button) {
    backend::generated_process_root_event(world.registry, pointer::ClickEvent{Vector2{}}, button);
}

TEST_CASE("Dungeon top bar reports the human economy and unit counts", "[cactus-dungeon][hud][headless]") {
    World world;
    world.frame(8);
    auto label = world.registry.get<ui::Text>(hud_caption(world, hud::CaptionKind::Top)).value;
    REQUIRE(label.find("Gold: 1000") != std::string::npos);
    REQUIRE(label.find("Robots: 4") != std::string::npos);
    REQUIRE(label.find("Knights: 0") != std::string::npos);
    REQUIRE(label.find("Hand: 0/8") != std::string::npos);
    world.registry.patch<game::Player>(world.human(), [&](game::Player& cactus_value) { cactus_value.gold = 777; });
    cactus_gen::detail::small_map::create_recruit(world.registry, Vector3{4.5F, 1.25F, 4.5F}, world.tile(3, 3));
    world.frame(8);
    label = world.registry.get<ui::Text>(hud_caption(world, hud::CaptionKind::Top)).value;
    REQUIRE(label.find("Gold: 777") != std::string::npos);
    REQUIRE(label.find("Knights: 1") != std::string::npos);
    REQUIRE(world.registry.get<statistics::UnitCounts>(world.human()).robots == 4);
}

TEST_CASE("Dungeon toolbar sends Hand, construction, sale and recruitment designations",
          "[cactus-dungeon][hud][headless]") {
    namespace rooms = cactus_gen::rooms;
    World world(7, 0);
    world.frame(8);
    const auto designate = [&](entt::entity tile) {
        auto& selector      = world.registry.get<controls::Selector>(overview());
        world.registry.patch<controls::Selector>(overview(), [&](auto& written) { written.start = screen_at(world, tile); });
        world.registry.patch<controls::Selector>(overview(), [&](auto& written) { written.point = selector.start; });
        const auto& cell    = world.registry.get<Cell>(tile);
        world.registry.patch<controls::Selector>(overview(), [&](auto& written) { written.cell_start = Vector2{static_cast<float>(cell.x), static_cast<float>(cell.z)}; });
        world.registry.patch<controls::Selector>(overview(), [&](auto& written) { written.cell_end = selector.cell_start; });
        world.registry.patch<controls::Selector>(overview(), [&](auto& written) { written.grounded = true; });
        backend::generated_process_root_event(world.registry, controls::DesignationCommitEvent{}, overview());
    };
    press(world, hud_button(world, hud::Action::Lair));
    REQUIRE(world.registry.all_of<controls::Tool::Build>(overview()));
    REQUIRE(world.registry.get<controls::Tool::Build>(overview()).kind == rooms::RoomKind::Lair);
    designate(world.tile(3, 3));
    world.frame(8);
    REQUIRE(world.registry.get<rooms::RoomTile>(world.tile(3, 3)).kind == rooms::RoomKind::Lair);
    press(world, hud_button(world, hud::Action::Hand));
    REQUIRE(world.registry.all_of<controls::Tool::Hand>(overview()));
    REQUIRE((hud_button(world, hud::Action::Hand) != entt::null));
    world.registry.patch<game::Tile>(world.tile(7, 4), [&](game::Tile& cactus_value) { cactus_value.kind = game::Kind::Earth; });
    designate(world.tile(7, 4));
    world.frame();
    REQUIRE(backend::relation_store<tasks::DigMark>(world.registry).contains(world.human(), world.tile(7, 4)));
    press(world, hud_button(world, hud::Action::Sell));
    designate(world.tile(3, 3));
    world.frame(4);
    REQUIRE_FALSE(world.registry.all_of<rooms::RoomTile>(world.tile(3, 3)));
    REQUIRE(world.registry.get<game::Player>(world.human()).gold == 975);
    press(world, hud_button(world, hud::Action::Recruit));
    REQUIRE(world.registry.get<cactus_gen::knights::Recruitment>(world.human()).requested);
}

TEST_CASE("Dungeon room panel steps through roots and shows capacity and occupancy",
          "[cactus-dungeon][hud][headless]") {
    namespace rooms = cactus_gen::rooms;
    World world(7, 0);
    world.frame(8);
    auto& plans       = backend::relation_store<rooms::RoomPlan>(world.registry);
    const auto first  = world.tile(3, 3);
    const auto second = world.tile(5, 3);
    for (const auto tile : {first, second}) {
        plans.add(world.human(), tile, rooms::RoomPlan{.kind = rooms::RoomKind::Lair});
    }
    world.frame(8);
    REQUIRE(world.registry.get<hud::RoomSelection::Selected>(cactus_gen::detail::generated_named_slots().hud.HudRoot)
                .target == first);
    auto info = world.registry.get<ui::Text>(hud_caption(world, hud::CaptionKind::Room)).value;
    REQUIRE(info.find("Capacity: 1") != std::string::npos);
    REQUIRE(info.find("Fill: 0") != std::string::npos);
    cactus_gen::detail::small_map::create_recruit(world.registry, Vector3{4.5F, 1.25F, 4.5F}, first);
    world.frame(8);
    REQUIRE(world.registry.get<ui::Text>(hud_caption(world, hud::CaptionKind::Room)).value.find("Fill: 1") !=
            std::string::npos);
    press(world, hud_button(world, hud::Action::Next));
    world.frame(4);
    REQUIRE(world.registry.get<hud::RoomSelection::Selected>(cactus_gen::detail::generated_named_slots().hud.HudRoot)
                .target == second);
    REQUIRE(world.registry.get<ui::Text>(hud_caption(world, hud::CaptionKind::Room)).value.find("Fill: 0") !=
            std::string::npos);
    press(world, hud_button(world, hud::Action::Previous));
    world.frame(4);
    REQUIRE(world.registry.get<hud::RoomSelection::Selected>(cactus_gen::detail::generated_named_slots().hud.HudRoot)
                .target == first);
}

TEST_CASE("Dungeon room browser pages by position and wraps past both ends", "[cactus-dungeon][hud][headless]") {
    namespace rooms = cactus_gen::rooms;
    World world(7, 0);
    world.frame(8);
    const auto root = cactus_gen::detail::generated_named_slots().hud.HudRoot;
    const auto shown = [&] { return world.registry.get<hud::RoomSelection::Selected>(root).target; };
    REQUIRE(world.registry.all_of<hud::RoomSelection::Empty>(root));
    press(world, hud_button(world, hud::Action::Next));
    world.frame(4);
    REQUIRE(world.registry.all_of<hud::RoomSelection::Empty>(root));
    REQUIRE(world.registry.get<ui::Text>(hud_caption(world, hud::CaptionKind::Room)).value == "No rooms of this type");
    press(world, hud_button(world, hud::Action::Lair));
    world.frame(4);

    auto& plans       = backend::relation_store<rooms::RoomPlan>(world.registry);
    const auto first  = world.tile(3, 5);
    const auto second = world.tile(5, 3);
    const auto third  = world.tile(5, 5);
    for (const auto tile : {third, second, first}) {
        plans.add(world.human(), tile, rooms::RoomPlan{.kind = rooms::RoomKind::Lair});
    }
    world.frame(8);
    REQUIRE(shown() == first);
    for (const auto next : {second, third, first}) {
        press(world, hud_button(world, hud::Action::Next));
        world.frame(4);
        REQUIRE(shown() == next);
    }
    press(world, hud_button(world, hud::Action::Previous));
    world.frame(4);
    REQUIRE(shown() == third);

    // The page falls back into range when the shown room goes away.
    world.registry.remove<rooms::RoomTile>(third);
    world.frame(4);
    REQUIRE(shown() == first);
}

TEST_CASE("Dungeon every unit gets its bars once", "[cactus-dungeon][hud][headless]") {
    World world(7, 0);
    world.frame(8);
    const auto robot = world.worker(4, 4);
    world.frame(8);
    int bars = 0;
    for (const auto [entity, bar, parent] : world.registry.view<hud::Bar, Parent>().each()) {
        bars += parent.parent == robot ? 1 : 0;
    }
    REQUIRE(bars == 4);
    REQUIRE(world.registry.view<hud::Bar>().size() == 4 * world.registry.view<units::Unit>().size());
}

TEST_CASE("Dungeon unit health, XP and level displays follow current stats", "[cactus-dungeon][hud][headless]") {
    World world(7, 0);
    world.frame(8);
    const auto robot = world.worker(4, 4);
    world.registry.patch<units::Unit>(robot, [&](auto& written) { written.xp = 150; });
    world.registry.patch<units::Unit>(robot, [&](auto& written) { written.health = 60.0F; });
    world.frame(8);
    using Draw        = cactus_gen::stdlib::render::models::ModelRenderer;
    using Local       = cactus_gen::stdlib::transform::volume::LocalTransform;
    using ScreenLabel = cactus_gen::stdlib::render::text::ScreenLabel;
    REQUIRE(world.registry.get<ScreenLabel>(robot).text.find("L2") != std::string::npos);
    bool health = false;
    bool xp     = false;
    for (const auto [entity, bar, parent, draw, local] : world.registry.view<hud::Bar, Parent, Draw, Local>().each()) {
        if (parent.parent != robot) {
            continue;
        }
        if (bar.kind == hud::BarKind::Health) {
            REQUIRE(local.scale.x == 0.4F);
            health = true;
        }
        if (bar.kind == hud::BarKind::XP) {
            REQUIRE(local.scale.x == 0.2F);
            xp = true;
        }
    }
    REQUIRE(health);
    REQUIRE(xp);
    world.registry.patch<units::Unit>(robot, [&](auto& written) { written.xp = 4500; });
    world.frame(2);
    REQUIRE(world.registry.get<ScreenLabel>(robot).text.find("L10") != std::string::npos);
}

TEST_CASE("Dungeon minimap draws the explored tiles once, in the map view", "[cactus-dungeon][hud][headless]") {
    const DrawnRecords drawn;
    World world(7, 0);
    world.frame(8);
    auto& explored = backend::relation_store<hud::Explored>(world.registry);
    REQUIRE(explored.size() == 0);
    REQUIRE(map_quads("DrawMapTiles").empty());
    world.worker(4, 4);
    world.frame(12);
    const auto quads = map_quads("DrawMapTiles");
    std::size_t known = 0;
    for (const auto [entity, cell, tile] : world.registry.view<Cell, game::Tile>().each()) {
        const auto* quad = quad_at(quads, static_cast<float>(cell.x) + 0.5F, static_cast<float>(cell.z) + 0.5F);
        REQUIRE((quad != nullptr) == explored.contains(world.human(), entity));
        known += quad != nullptr ? 1 : 0;
    }
    REQUIRE(known > 0);
    REQUIRE(quads.size() == known);
    REQUIRE(quad_at(quads, 4.5F, 4.5F) != nullptr);
    REQUIRE(quad_at(quads, kEnemy + 1.5F, kEnemy + 1.5F) == nullptr);
}

TEST_CASE("Dungeon minimap colors a tile by bridge, room, owner, then kind", "[cactus-dungeon][hud][headless]") {
    namespace rooms = cactus_gen::rooms;
    const DrawnRecords drawn;
    World world(7, 0);
    world.worker(4, 4);
    world.frame(12);
    const auto tile  = world.tile(3, 4);
    auto& owners     = backend::relation_store<game::OwnedBy>(world.registry);
    const auto color = [&] {
        world.frame();
        const auto quads = map_quads("DrawMapTiles");
        const auto* quad = quad_at(quads, 3.5F, 4.5F);
        REQUIRE(quad != nullptr);
        return quad->color;
    };
    REQUIRE(world.registry.get<game::Tile>(tile).kind == game::Kind::Floor);
    REQUIRE(owners.contains(tile, world.human()));
    CHECK(same_color(color(), player_color(world, world.human())));
    world.registry.emplace<rooms::RoomTile>(tile, rooms::RoomTile{.kind = rooms::RoomKind::Farm});
    CHECK(same_color(color(), hud::room_color(rooms::RoomKind::Farm)));
    world.registry.emplace<territory::Bridge>(tile);
    CHECK(same_color(color(), hud::room_color(rooms::RoomKind::Bridge)));
    world.registry.remove<territory::Bridge>(tile);
    world.registry.remove<rooms::RoomTile>(tile);
    CHECK(same_color(color(), player_color(world, world.human())));
    const auto quads = map_quads("DrawMapTiles");
    std::size_t plain = 0;
    for (const auto [entity, cell, data] : world.registry.view<Cell, game::Tile>().each()) {
        const auto* quad = quad_at(quads, static_cast<float>(cell.x) + 0.5F, static_cast<float>(cell.z) + 0.5F);
        if (quad == nullptr || owners.has_from(entity)) {
            continue;
        }
        CHECK(same_color(quad->color, hud::tile_color(data.kind)));
        ++plain;
    }
    CHECK(plain > 0);
}

TEST_CASE("Dungeon minimap shows only the units the human player knows", "[cactus-dungeon][hud][headless]") {
    const DrawnRecords drawn;
    World world(7, 0);
    world.frame(8);
    const auto robot = world.worker(4, 4);
    const auto enemy = world.worker(kEnemy + 1, kEnemy + 1);
    auto& commands   = backend::relation_store<tasks::Commands>(world.registry);
    commands.erase_from(enemy);
    commands.add(enemy, cactus_gen::detail::generated_named_slots().world.Enemy, {});
    world.frame(12);
    const auto quads   = map_quads("DrawMapUnits");
    const auto& friend_at = world.registry.get<Transform>(robot).position;
    const auto& enemy_at  = world.registry.get<Transform>(enemy).position;
    const auto* mine      = quad_at(quads, friend_at.x, friend_at.z);
    REQUIRE(mine != nullptr);
    CHECK(same_color(mine->color, player_color(world, world.human())));
    CHECK(quad_at(quads, enemy_at.x, enemy_at.z) == nullptr);
}

TEST_CASE("Dungeon minimap fits the board in its view and a click moves the focus", "[cactus-dungeon][hud][headless]") {
    using FlatCamera = cactus_gen::stdlib::camera::flat::Camera;
    using Viewport   = cactus_gen::stdlib::camera::viewport::Viewport;
    World world(7, 0);
    world.frame(8);
    const auto map     = minimap(world);
    const auto& cam    = world.registry.get<FlatCamera>(map);
    const auto& rect   = world.registry.get<Viewport>(map);
    const auto to_view = [&](float x, float z) {
        return Vector2{((x - cam.offset.x) * cam.zoom) + 640.0F, ((z - cam.offset.y) * cam.zoom) + 360.0F};
    };
    const auto side   = static_cast<float>(world.registry.get<Volume>(world.registry.view<game::WorldVolume>().front()).max_z + 1);
    const auto top    = to_view(side * 0.5F, 0.0F);
    const auto bottom = to_view(side * 0.5F, side);
    CHECK(std::abs(top.y - (rect.y * 720.0F)) < 0.5F);
    CHECK(std::abs(bottom.y - ((rect.y + rect.height) * 720.0F)) < 0.5F);
    CHECK(std::abs(top.x - ((rect.x + (rect.width * 0.5F)) * 1280.0F)) < 0.5F);
    backend::generated_process_root_event(
        world.registry, pointer::ClickEvent{to_view(12.5F, 12.5F)}, world.registry.view<hud::MapClick>().front());
    world.frame(2);
    const auto focus = world.registry.get<controls::Rig>(overview()).focus;
    REQUIRE(focus.x > 12.49F);
    REQUIRE(focus.x < 12.51F);
    REQUIRE(focus.z > 12.49F);
    REQUIRE(focus.z < 12.51F);
}

TEST_CASE("Dungeon full map with twenty working robots", "[.dungeon-performance]") {
    const KeepCheckOff timed;
    World world(7, 0, 85);
    const auto kind = GENERATE(game::Kind::Earth, game::Kind::InfiniteGold);
    for (int coordinate = 2; coordinate <= 6; ++coordinate) {
        world.worker(2, coordinate);
        world.mark(1, coordinate, kind);
        world.worker(6, coordinate);
        world.mark(7, coordinate, kind);
        world.worker(coordinate, 2);
        world.mark(coordinate, 1, kind);
        world.worker(coordinate, 6);
        world.mark(coordinate, 7, kind);
    }
    world.frame(8);
    REQUIRE(backend::relation_store<tasks::Claim>(world.registry).size() == 20);
    const int frames = kind == game::Kind::Earth ? 30 : 120;
    std::vector<double> milliseconds;
    for (int frame = 0; frame < frames; ++frame) {
        const auto start = std::chrono::steady_clock::now();
        world.frame();
        milliseconds.push_back(
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        cactus_raylib_fake::reset();
    }
    REQUIRE(backend::relation_store<tasks::Claim>(world.registry).size() == 20);
    const auto mean = std::accumulate(milliseconds.begin(), milliseconds.end(), 0.0) / static_cast<double>(frames);
    std::ranges::sort(milliseconds);
    const auto p95 = milliseconds[static_cast<std::size_t>(frames * 95 / 100)];
    std::cout << "map=85 robots=20 material=" << static_cast<int>(kind) << " samples=" << frames << " mean_ms=" << mean
              << " p95_ms=" << p95 << '\n';
}

namespace rooms = cactus_gen::rooms;
namespace ai    = cactus_gen::ai;

TEST_CASE("Dungeon AI decisions use explored frontier and shared plans", "[cactus-dungeon][ai][headless]") {
    World world;
    world.frame(12);
    const auto enemy = cactus_gen::detail::generated_named_slots().world.Enemy;
    world.registry.emplace<ai::Brain>(enemy);
    auto& explored = backend::relation_store<hud::Explored>(world.registry);
    explored.erase_from(enemy);
    backend::generated_process_root_event(world.registry, ai::DecisionEvent{enemy});
    REQUIRE(backend::relation_store<tasks::DigMark>(world.registry).size() == 0);
    REQUIRE(backend::relation_store<rooms::RoomPlan>(world.registry).size() == 0);
    explored.add(enemy, world.tile(kEnemy, kEnemy - 3), {});
    explored.add(enemy, world.tile(kEnemy - 1, kEnemy - 1), {});
    backend::generated_process_root_event(world.registry, ai::DecisionEvent{enemy});
    const auto& marks = backend::relation_store<tasks::DigMark>(world.registry);
    REQUIRE(marks.contains(enemy, world.tile(kEnemy, kEnemy - 3)));
    REQUIRE(backend::relation_store<rooms::RoomPlan>(world.registry).contains(enemy, world.tile(kEnemy - 1, kEnemy - 1)));
    REQUIRE_FALSE(world.registry.all_of<rooms::RoomTile>(world.tile(kEnemy - 1, kEnemy - 1)));
    world.frame(8);
    REQUIRE(world.registry.all_of<rooms::RoomTile>(world.tile(kEnemy - 1, kEnemy - 1)));
}

TEST_CASE("Dungeon AI attacks a discovered hostile heart above its army threshold", "[cactus-dungeon][ai][headless]") {
    World world(7, 0);
    world.frame(12);
    const auto enemy = cactus_gen::detail::generated_named_slots().world.Enemy;
    world.registry.emplace<ai::Brain>(enemy);
    std::vector<entt::entity> army;
    for (int i = 0; i < 5; ++i) {
        const auto knight = cactus_gen::detail::small_map::create_recruit(
            world.registry, Vector3{kEnemy + 0.5F, 1.25F, kEnemy + 0.5F}, world.tile(kEnemy - 1, kEnemy - 1));
        auto& commands = backend::relation_store<tasks::Commands>(world.registry);
        commands.add(knight, enemy, {});
        army.push_back(knight);
    }
    world.frame(8);
    const auto heart = world.tile(4, 4);
    backend::generated_process_root_event(world.registry, ai::DecisionEvent{enemy});
    for (const auto knight : army) {
        REQUIRE_FALSE(world.registry.all_of<units::OrderRequest::Attack>(knight));
    }
    backend::relation_store<hud::Explored>(world.registry).add(enemy, heart, {});
    backend::generated_process_root_event(world.registry, ai::DecisionEvent{enemy});
    for (const auto knight : army) {
        REQUIRE(world.registry.get<units::OrderRequest::Attack>(knight).target == heart);
    }
}

TEST_CASE("Dungeon AI grows over ten simulated minutes", "[.dungeon-long][cactus-dungeon][ai]") {
    World world(7, 4, 24);
    world.frame(12);
    const auto enemy = cactus_gen::detail::generated_named_slots().world.Enemy;
    world.registry.emplace<ai::Brain>(enemy);
    const auto initial = world.kinds();
    int peak_knights   = 0;
    bool lair          = false;
    bool farm          = false;
    for (int second = 0; second < 4500; ++second) {
        cactus_raylib_fake::clear_call_log();
        cactus_headless_test::drive_frame(world.registry, 8.0F / 60.0F);
        const auto* counts = world.registry.try_get<statistics::UnitCounts>(enemy);
        peak_knights       = std::max(peak_knights, counts ? counts->knights : 0);
        const auto* rooms  = world.registry.try_get<statistics::RoomCounts>(enemy);
        lair               = lair || (rooms && rooms->lairs > 0);
        farm               = farm || (rooms && rooms->farms > 0);
    }
    REQUIRE(world.kinds() != initial);
    REQUIRE(lair);
    REQUIRE(farm);
    REQUIRE(peak_knights > 0);
}

namespace flow    = cactus_gen::flow;
namespace session = cactus_gen::session;

TEST_CASE("Dungeon menu starts a fresh game and accepts game-over return", "[cactus-dungeon][flow][headless]") {
    World world;
    auto& state = world.registry.get<session::Session>(cactus_gen::detail::generated_named_slots().session.Game);
    backend::generated_process_root_event(world.registry, flow::MenuRequestedEvent{});
    REQUIRE(state.mode == session::SessionMode::Menu);
    backend::generated_process_root_event(world.registry, flow::NewGameRequestedEvent{});
    world.frame(16);
    REQUIRE(state.mode == session::SessionMode::Playing);
    REQUIRE(world.registry.view<game::Tile>().size() == kSize * kSize);
    REQUIRE(world.registry.view<game::Heart>().size() == 2);
    world.registry.patch<game::Heart>(world.tile(4, 4), [&](game::Heart& cactus_value) { cactus_value.health = 0.0F; });
    world.frame(4);
    REQUIRE(state.mode == session::SessionMode::GameOver);
    backend::generated_process_root_event(world.registry, flow::MenuRequestedEvent{});
    REQUIRE(state.mode == session::SessionMode::Menu);
}

TEST_CASE("Dungeon pause freezes game time, workers and AI", "[cactus-dungeon][flow][headless]") {
    World world(7, 0);
    world.frame(12);
    const auto worker = world.worker(6, 4);
    world.mark(7, 4, game::Kind::InfiniteGold);
    const auto enemy = cactus_gen::detail::generated_named_slots().world.Enemy;
    world.registry.emplace<ai::Brain>(enemy);
    world.frame(12);
    backend::generated_process_root_event(world.registry, hud::PauseRequestedEvent{});
    const auto position   = world.registry.get<Transform>(worker).position;
    const auto progress   = world.registry.get<tasks::Work>(world.tile(7, 4)).progress;
    const auto experience = world.registry.get<units::Unit>(worker).xp;
    REQUIRE(world.registry.all_of<Span>(enemy));
    const auto thought    = world.registry.get<Span>(enemy).elapsed;
    auto& state        = world.registry.get<session::Session>(cactus_gen::detail::generated_named_slots().session.Game);
    const auto played  = state.played;
    world.frame(120);
    REQUIRE(state.mode == session::SessionMode::Paused);
    REQUIRE(pace(world) == 0.0F);
    REQUIRE(state.played == played);
    REQUIRE(world.registry.get<Transform>(worker).position.x == position.x);
    REQUIRE(world.registry.get<Transform>(worker).position.z == position.z);
    REQUIRE(world.registry.get<tasks::Work>(world.tile(7, 4)).progress == progress);
    REQUIRE(glows(world, 7, 4));
    REQUIRE(world.registry.get<units::Unit>(worker).xp == experience);
    REQUIRE(world.registry.get<Span>(enemy).elapsed == thought);
    backend::generated_process_root_event(world.registry, hud::PauseRequestedEvent{});
    world.frame(8);
    REQUIRE(state.mode == session::SessionMode::Playing);
    REQUIRE(pace(world) == 1.0F);
    REQUIRE(state.played > played);
}

TEST_CASE("Dungeon save restores gameplay facts and rebuilds its views",
          "[cactus-dungeon][flow][persistence][headless]") {
    cactus_test::InMemoryPersistenceAdapter memory;
    auto adapter     = memory.as_adapter();
    const auto write = adapter.write;
    int writes       = 0;
    adapter.write    = [&](const std::string& slot,
                           const cactus::persistence::SchemaDescriptor& schema,
                           const cactus::persistence::Snapshot& snapshot) {
        ++writes;
        return write(slot, schema, snapshot);
    };
    cactus_test::ScopedPersistenceAdapter scoped(std::move(adapter));
    World world(7, 0);
    world.frame(12);
    const auto worker = world.worker(6, 4);
    const auto lifted = world.worker(5, 4);
    world.mark(7, 4, game::Kind::InfiniteGold);
    backend::relation_store<rooms::RoomPlan>(world.registry)
        .add(world.human(), world.tile(3, 3), rooms::RoomPlan{.kind = rooms::RoomKind::Lair});
    backend::relation_store<rooms::RoomPlan>(world.registry)
        .add(world.human(), world.tile(3, 4), rooms::RoomPlan{.kind = rooms::RoomKind::Farm});
    world.frame(12);
    const auto knight =
        cactus_gen::detail::small_map::create_recruit(world.registry, Vector3{4.5F, 1.25F, 4.5F}, world.tile(3, 3));
    world.frame(8);
    backend::generated_process_root_event(world.registry, units::PickedUpEvent{7}, lifted);
    world.frame(2);
    world.registry.patch<units::Unit>(lifted, [&](units::Unit& cactus_value) { cactus_value.xp = 222; });
    backend::generated_process_root_event(world.registry, hud::PauseRequestedEvent{});
    world.registry.patch<units::Unit>(worker, [&](units::Unit& cactus_value) { cactus_value.xp = 321; });
    world.registry.patch<units::Unit>(worker, [&](units::Unit& cactus_value) { cactus_value.health = 77.0F; });
    world.registry.patch<game::Player>(world.human(), [&](game::Player& cactus_value) { cactus_value.gold = 4321; });
    world.registry.patch<game::Heart>(world.tile(4, 4), [&](game::Heart& cactus_value) { cactus_value.health = 1777.0F; });
    const auto enemy                                         = cactus_gen::detail::generated_named_slots().world.Enemy;
    world.registry.emplace<ai::Brain>(enemy);
    auto& explored                                           = backend::relation_store<hud::Explored>(world.registry);
    explored.add(world.human(), world.tile(kEnemy + 1, kEnemy + 1), {});
    world.registry.patch<cactus_gen::knights::Knight>(knight, [&](auto& written) { written.hunger = cactus::duration_from_seconds(2.0F); });
    world.registry.patch<cactus_gen::knights::Knight>(knight, [&](auto& written) { written.fatigue = cactus::duration_from_seconds(3.0F); });
    world.registry.patch<cactus_gen::knights::Knight>(knight, [&](auto& written) { written.training = cactus::duration_from_seconds(0.4F); });
    world.registry.patch<cactus_gen::knights::Knight>(knight, [&](auto& written) { written.resting = true; });
    world.registry.patch<units::Unit>(knight, [&](units::Unit& cactus_value) { cactus_value.xp = 654; });
    world.registry.patch<units::Unit>(knight, [&](units::Unit& cactus_value) { cactus_value.health = 171.0F; });
    world.registry.patch<cactus_gen::knights::FarmStock>(world.tile(3, 4), [&](auto& written) { written.food = 3; });
    const auto played =
        world.registry.get<session::Session>(cactus_gen::detail::generated_named_slots().session.Game).played;
    const auto explored_count = explored.size();
    const auto kinds          = world.kinds();
    const auto progress       = world.registry.get<tasks::Work>(world.tile(7, 4)).progress;
    const auto food           = world.registry.get<cactus_gen::knights::FarmStock>(world.tile(3, 4));
    const auto ownership      = backend::relation_store<game::OwnedBy>(world.registry).size();
    const auto claims         = backend::relation_store<tasks::Claim>(world.registry).size();
    cactus_headless_test::dispatch_boundary_event(world.registry, hud::SaveRequestedEvent{});
    world.frame(2);
    REQUIRE(writes == 1);
    world.registry.patch<game::Player>(world.human(), [&](game::Player& cactus_value) { cactus_value.gold = 1; });
    world.registry.patch<units::Unit>(worker, [&](units::Unit& cactus_value) { cactus_value.xp = 0; });
    world.registry.patch<game::Tile>(world.tile(7, 4), [&](game::Tile& cactus_value) { cactus_value.kind = game::Kind::Earth; });
    world.registry.remove<rooms::RoomTile>(world.tile(3, 3));
    explored.erase_from(world.human());
    cactus_headless_test::dispatch_boundary_event(world.registry, hud::LoadRequestedEvent{});
    backend::generated_drain_external_events(world.registry);
    backend::generated_process_root_event(world.registry, hud::PauseRequestedEvent{});
    world.frame(8);
    REQUIRE(world.registry.get<session::Session>(cactus_gen::detail::generated_named_slots().session.Game).mode ==
            session::SessionMode::Paused);
    REQUIRE(world.registry.view<hud::Bar>().size() == 4 * world.registry.view<units::Unit>().size());
    REQUIRE(world.registry.get<session::Session>(cactus_gen::detail::generated_named_slots().session.Game).played ==
            played);
    REQUIRE(world.kinds() == kinds);
    REQUIRE(world.registry.get<game::Player>(world.human()).gold == 4321);
    REQUIRE(world.registry.get<game::Heart>(world.tile(4, 4)).health == 1777.0F);
    REQUIRE(world.registry.get<rooms::RoomTile>(world.tile(3, 3)).kind == rooms::RoomKind::Lair);
    REQUIRE(world.registry.get<cactus_gen::knights::FarmStock>(world.tile(3, 4)).food == food.food);
    REQUIRE(backend::relation_store<game::OwnedBy>(world.registry).size() == ownership);
    REQUIRE(backend::relation_store<tasks::Claim>(world.registry).size() == claims);
    REQUIRE(backend::relation_store<hud::Explored>(world.registry).size() == explored_count);
    REQUIRE(backend::relation_store<hud::Explored>(world.registry).contains(world.human(), world.tile(kEnemy + 1, kEnemy + 1)));
    REQUIRE(backend::relation_store<cactus_gen::knights::Sleeps>(world.registry).size() == 1);
    REQUIRE(world.registry.get<tasks::Work>(world.tile(7, 4)).progress == progress);
    bool restored_worker = false;
    for (const auto [entity, unit] : world.registry.view<game::Robot, units::Unit>().each()) {
        if (unit.xp >= 321 && unit.health == 77.0F) {
            restored_worker = true;
            REQUIRE(backend::relation_store<tasks::Located>(world.registry).contains(entity, world.tile(6, 4)));
            REQUIRE(backend::relation_store<tasks::Claim>(world.registry).contains(entity, world.tile(7, 4)));
        }
    }
    REQUIRE(restored_worker);
    bool restored_lifted = false;
    for (const auto [entity, unit, hold] : world.registry.view<units::Unit, units::Order::Held>().each()) {
        REQUIRE(unit.xp == 222);
        REQUIRE(hold.rank == 7);
        REQUIRE_FALSE(backend::relation_store<tasks::Located>(world.registry).has_from(entity));
        restored_lifted = true;
    }
    REQUIRE(restored_lifted);
    bool restored_knight = false;
    for (const auto [entity, needs, unit] : world.registry.view<cactus_gen::knights::Knight, units::Unit>().each()) {
        REQUIRE(needs.hunger == cactus::duration_from_seconds(2.0F));
        REQUIRE(needs.fatigue == cactus::duration_from_seconds(3.0F));
        REQUIRE(needs.training == cactus::duration_from_seconds(0.4F));
        REQUIRE(needs.resting);
        REQUIRE(unit.xp == 654);
        REQUIRE(unit.health == 171.0F);
        REQUIRE(
            backend::relation_store<cactus_gen::knights::Sleeps>(world.registry).contains(entity, world.tile(3, 3)));
        restored_knight = true;
    }
    REQUIRE(restored_knight);
    REQUIRE(world.registry.all_of<Span>(world.tile(3, 4)));
    REQUIRE(world.registry.all_of<Span>(cactus_gen::detail::generated_named_slots().world.Enemy));
    REQUIRE(world.registry.all_of<ai::Brain>(cactus_gen::detail::generated_named_slots().world.Enemy));
    REQUIRE(world.registry.view<ui::Button>().size() >= 16);
    REQUIRE(world.registry.view<camera::CameraView>().size() == 1);
    REQUIRE(world.registry.view<hud::MapPort>().size() == 1);
    REQUIRE(world.registry.view<game::WorldConfig>().size() == 1);
}

TEST_CASE("Dungeon load keeps unit sizes and redraws the minimap", "[cactus-dungeon][flow][persistence][headless]") {
    cactus_test::InMemoryPersistenceAdapter memory;
    cactus_test::ScopedPersistenceAdapter scoped(memory.as_adapter());
    const DrawnRecords drawn;
    World world(7, 0);
    world.frame(8);
    world.worker(4, 4);
    world.frame(12);
    const auto robot_scales = [&] {
        std::vector<float> scales;
        for (const auto [entity, transform] : world.registry.view<game::Robot, Transform>().each()) {
            scales.push_back(transform.scale.x);
        }
        return scales;
    };
    const auto scales = robot_scales();
    REQUIRE_FALSE(scales.empty());
    REQUIRE(std::ranges::all_of(scales, [](float scale) { return scale == 0.3F; }));
    const auto tiles = map_quads("DrawMapTiles").size();
    REQUIRE(tiles > 0);

    using FlatCamera = cactus_gen::stdlib::camera::flat::Camera;
    const auto map_camera = [&] {
        const auto ports = world.registry.view<FlatCamera, hud::MapPort>();
        REQUIRE(std::ranges::distance(ports) == 1);
        return world.registry.get<FlatCamera>(ports.front());
    };
    const auto camera = map_camera();
    cactus_headless_test::dispatch_boundary_event(world.registry, hud::SaveRequestedEvent{});
    world.frame(2);
    cactus_headless_test::dispatch_boundary_event(world.registry, hud::LoadRequestedEvent{});
    backend::generated_drain_external_events(world.registry);
    world.frame(8);

    REQUIRE(robot_scales() == scales);
    REQUIRE(map_quads("DrawMapTiles").size() == tiles);
    const auto reloaded = map_camera();
    REQUIRE(reloaded.zoom == camera.zoom);
    REQUIRE(reloaded.offset.x == camera.offset.x);
    REQUIRE(reloaded.offset.y == camera.offset.y);
}

entt::entity menu_button(World& world, flow::MenuAction action) {
    for (const auto [entity, button] : world.registry.view<flow::MenuButton>().each()) {
        if (button.action == action) {
            return entity;
        }
    }
    return entt::null;
}

TEST_CASE("Dungeon startup menu routes New, Options, Back and Exit", "[cactus-dungeon][flow][headless]") {
    World world(7, 4, kSize, false);
    auto& state = world.registry.get<session::Session>(cactus_gen::detail::generated_named_slots().session.Game);
    REQUIRE(state.mode == session::SessionMode::Menu);
    REQUIRE(world.registry.view<game::Tile>().size() == 0);
    for (const auto [entity, port] : world.registry.view<cactus_gen::stdlib::camera::viewport::Viewport>().each()) {
        REQUIRE_FALSE(port.active);
    }
    REQUIRE(world.registry.view<flow::MenuPanel>().size() == 1);
    const auto panel = world.registry.view<flow::MenuPanel>().front();
    REQUIRE(world.registry.get<ui::Node>(panel).visible);
    press(world, menu_button(world, flow::MenuAction::Options));
    REQUIRE(state.mode == session::SessionMode::Options);
    press(world, menu_button(world, flow::MenuAction::Options));
    REQUIRE(state.mode == session::SessionMode::Menu);
    press(world, menu_button(world, flow::MenuAction::New));
    world.frame(12);
    REQUIRE(state.mode == session::SessionMode::Playing);
    REQUIRE(world.registry.view<game::Tile>().size() == kSize * kSize);
    REQUIRE_FALSE(world.registry.get<ui::Node>(panel).visible);
    press(world, menu_button(world, flow::MenuAction::Exit));
    REQUIRE(backend::quit_requested());
}

TEST_CASE("Dungeon menu paints its UI while every viewport is inactive", "[cactus-dungeon][flow][headless]") {
    World world(7, 4, kSize, false);
    for (const auto [entity, port] : world.registry.view<cactus_gen::stdlib::camera::viewport::Viewport>().each()) {
        REQUIRE_FALSE(port.active);
    }
    backend::reset_render_debug_state();
    world.frame();
    CHECK(backend::render_debug_state().submitted_ui_primitives > 0);
}

TEST_CASE("Dungeon menu covers the window and its options button turns into Back", "[cactus-dungeon][flow][headless]") {
    World world(7, 4, kSize, false);
    const auto panel   = world.registry.view<flow::MenuPanel>().front();
    const auto& anchor = world.registry.get<ui::Anchors>(panel);
    CHECK(anchor.min.x == 0.0F);
    CHECK(anchor.min.y == 0.0F);
    CHECK(anchor.max.x == 1.0F);
    CHECK(anchor.max.y == 1.0F);
    CHECK(world.registry.get<ui::Panel>(panel).background.a == 1.0F);
    CHECK(world.registry.view<flow::MenuButton>().size() == 4);
    const auto options = menu_button(world, flow::MenuAction::Options);
    CHECK(world.registry.get<ui::Button>(options).label == "Options");
    press(world, options);
    world.frame();
    CHECK(world.registry.get<ui::Button>(options).label == "Back");
    press(world, options);
    world.frame();
    CHECK(world.registry.get<ui::Button>(options).label == "Options");
    for (const auto [entity, port] : world.registry
                                         .view<cactus_gen::stdlib::camera::viewport::Viewport, session::GameView>(
                                             entt::exclude<hud::MapPort>)
                                         .each()) {
        CHECK(port.y == 0.0F);
        CHECK(port.height == 1.0F);
    }
}

TEST_CASE("Dungeon missing save keeps the menu and its views", "[cactus-dungeon][flow][persistence][headless]") {
    cactus_test::InMemoryPersistenceAdapter memory;
    cactus_test::ScopedPersistenceAdapter scoped(memory.as_adapter());
    World world(7, 0, kSize, false);
    press(world, menu_button(world, flow::MenuAction::Load));
    world.frame(4);
    const auto& state = world.registry.get<session::Session>(cactus_gen::detail::generated_named_slots().session.Game);
    REQUIRE(state.mode == session::SessionMode::Menu);
    REQUIRE_FALSE(state.status.empty());
    REQUIRE(world.registry.view<game::Tile>().size() == 0);
    REQUIRE(world.registry.view<flow::MenuPanel>().size() == 1);
}

TEST_CASE("Dungeon failed save preserves paused gameplay", "[cactus-dungeon][flow][persistence][headless]") {
    cactus_test::InMemoryPersistenceAdapter memory;
    auto adapter = memory.as_adapter();
    adapter.write =
        [](const std::string&, const cactus::persistence::SchemaDescriptor&, const cactus::persistence::Snapshot&) {
            return backend::PersistenceWriteResult{.ok = false, .code = "disk_full", .message = "No space"};
        };
    cactus_test::ScopedPersistenceAdapter scoped(std::move(adapter));
    World world;
    world.frame(8);
    backend::generated_process_root_event(world.registry, hud::PauseRequestedEvent{});
    cactus_headless_test::dispatch_boundary_event(world.registry, hud::SaveRequestedEvent{});
    world.frame(3);
    const auto& state = world.registry.get<session::Session>(cactus_gen::detail::generated_named_slots().session.Game);
    REQUIRE(state.mode == session::SessionMode::Paused);
    REQUIRE(state.status == "No space");
    REQUIRE(world.registry.view<game::Tile>().size() == kSize * kSize);
}

Vector3 roof(World& world, int x, int z) {
    int top = 0;
    for (auto [entity, cell] : world.registry.view<Cell, Solid>().each()) {
        if (cell.x == x && cell.z == z) {
            top = std::max(top, cell.y);
        }
    }
    return Vector3{static_cast<float>(x) + 0.5F, static_cast<float>(top + 1), static_cast<float>(z) + 0.45F};
}

void click_world(World& world, Vector2 pixel, int button = MOUSE_BUTTON_LEFT) {
    cactus_raylib_fake::set_mouse_position(pixel);
    cactus_raylib_fake::set_mouse_button_down(button, true);
    cactus_raylib_fake::set_mouse_button_pressed_this_frame(button, true);
    world.frame();
    cactus_raylib_fake::set_mouse_button_pressed_this_frame(button, false);
    cactus_raylib_fake::set_mouse_button_down(button, false);
    cactus_raylib_fake::set_mouse_button_released_this_frame(button, true);
    world.frame();
    cactus_raylib_fake::set_mouse_button_released_this_frame(button, false);
}

bool held(World& world, entt::entity unit) {
    return world.registry.all_of<units::Order::Held>(unit);
}

void look_at_map(World& world) {
    world.registry.patch<controls::Rig>(overview(), [&](auto& written) { written.focus = Vector3{kMiddle - 0.5F, 0.0F, kMiddle - 0.5F}; });
    world.registry.patch<controls::Rig>(overview(), [&](auto& written) { written.zoom = 40.0F; });
    world.frame(8);
}

void make_enemy(World& world, entt::entity unit) {
    auto& commands = backend::relation_store<tasks::Commands>(world.registry);
    commands.erase_from(unit);
    commands.add(unit, cactus_gen::detail::generated_named_slots().world.Enemy, {});
}

void drag_world(World& world, Vector2 from, Vector2 to) {
    cactus_raylib_fake::set_mouse_position(from);
    cactus_raylib_fake::set_mouse_button_down(MOUSE_BUTTON_LEFT, true);
    cactus_raylib_fake::set_mouse_button_pressed_this_frame(MOUSE_BUTTON_LEFT, true);
    world.frame();
    cactus_raylib_fake::set_mouse_button_pressed_this_frame(MOUSE_BUTTON_LEFT, false);
    cactus_raylib_fake::set_mouse_position(to);
    world.frame();
    cactus_raylib_fake::set_mouse_button_down(MOUSE_BUTTON_LEFT, false);
    cactus_raylib_fake::set_mouse_button_released_this_frame(MOUSE_BUTTON_LEFT, true);
    world.frame();
    cactus_raylib_fake::set_mouse_button_released_this_frame(MOUSE_BUTTON_LEFT, false);
}

TEST_CASE("Dungeon the Hand picks up own units and drops the last one on own floor",
          "[cactus-dungeon][controls][headless][hand]") {
    World world(7, 0);
    world.frame(8);
    const auto robot = world.worker(3, 3);
    const auto knight =
        cactus_gen::detail::small_map::create_recruit(world.registry, Vector3{5.5F, 1.25F, 3.5F}, world.tile(2, 2));
    const auto enemy = world.worker(kEnemy + 1, kEnemy + 1);
    make_enemy(world, enemy);
    world.floor(kMiddle, kMiddle);
    look_at_map(world);
    REQUIRE(world.registry.all_of<controls::Tool::Hand>(overview()));
    click_world(world, screen_at(world, robot));
    click_world(world, screen_at(world, knight));
    click_world(world, screen_at(world, enemy));
    REQUIRE(held(world, robot));
    REQUIRE(held(world, knight));
    REQUIRE_FALSE(held(world, enemy));
    REQUIRE(world.registry.get<units::Order::Held>(knight).rank > world.registry.get<units::Order::Held>(robot).rank);
    auto& located = backend::relation_store<tasks::Located>(world.registry);
    REQUIRE_FALSE(located.has_from(robot));
    REQUIRE_FALSE(located.has_from(knight));
    world.frame(2);
    REQUIRE(static_cast<int>(world.registry.view<units::Order::Held>().size()) == 2);
    const auto drop = world.tile(3, 4);
    click_world(world, screen_at(world, drop), MOUSE_BUTTON_RIGHT);
    REQUIRE_FALSE(held(world, knight));
    REQUIRE(held(world, robot));
    REQUIRE(world.registry.all_of<units::Order::Auto>(knight));
    REQUIRE(located.contains(knight, drop));
    const auto& pose = world.registry.get<Transform>(knight).position;
    REQUIRE(std::abs(pose.x - 3.5F) < 0.01F);
    REQUIRE(std::abs(pose.z - 4.5F) < 0.01F);
    for (const auto refused : {world.tile(kEnemy + 1, kEnemy), world.tile(kMiddle, kMiddle)}) {
        click_world(world, screen_at(world, refused), MOUSE_BUTTON_RIGHT);
        REQUIRE(held(world, robot));
    }
    click_world(world, camera::to_screen(world.registry.get<camera::CameraView>(overview()), roof(world, 7, 4)).position,
                MOUSE_BUTTON_RIGHT);
    REQUIRE(held(world, robot));
    world.mark(7, 4, game::Kind::InfiniteGold);
    click_world(world, screen_at(world, world.tile(3, 3)), MOUSE_BUTTON_RIGHT);
    REQUIRE_FALSE(held(world, robot));
    REQUIRE(located.contains(robot, world.tile(3, 3)));
    world.frames_until(600, [&] {
        return backend::relation_store<tasks::Claim>(world.registry).contains(robot, world.tile(7, 4));
    });
    REQUIRE(backend::relation_store<tasks::Claim>(world.registry).contains(robot, world.tile(7, 4)));
}

TEST_CASE("Dungeon the Hand holds at most eight units", "[cactus-dungeon][controls][headless][hand]") {
    World world(7, 0);
    world.frame(8);
    for (int i = 0; i < 8; ++i) {
        backend::generated_process_root_event(world.registry, units::PickedUpEvent{i + 1}, world.worker(2, 2));
    }
    const auto robot = world.worker(5, 3);
    look_at_map(world);
    REQUIRE(static_cast<int>(world.registry.view<units::Order::Held>().size()) == 8);
    click_world(world, screen_at(world, robot));
    world.frame(2);
    REQUIRE_FALSE(held(world, robot));
    REQUIRE(static_cast<int>(world.registry.view<units::Order::Held>().size()) == 8);
}

TEST_CASE("Dungeon the Hand counts the pick of the click before", "[cactus-dungeon][controls][headless][hand]") {
    World world(7, 0);
    world.frame(8);
    for (int i = 0; i < 7; ++i) {
        backend::generated_process_root_event(world.registry, units::PickedUpEvent{i + 1}, world.worker(2, 2));
    }
    const auto eighth = world.worker(5, 3);
    const auto ninth  = world.worker(3, 5);
    look_at_map(world);
    click_world(world, screen_at(world, eighth));
    click_world(world, screen_at(world, ninth));
    REQUIRE(held(world, eighth));
    REQUIRE_FALSE(held(world, ninth));
    world.frame();
    REQUIRE(world.registry.get<ui::Text>(hud_caption(world, hud::CaptionKind::Top)).value.find("Hand: 8/8") !=
            std::string::npos);
}

TEST_CASE("Dungeon a held unit leaves the map", "[cactus-dungeon][controls][headless][hand]") {
    using ModelRenderer = cactus_gen::stdlib::render::models::ModelRenderer;
    World world(7, 0);
    world.frame(8);
    const auto robot = world.worker(6, 4);
    world.mark(7, 4, game::Kind::InfiniteGold);
    world.frame(12);
    const auto target = world.tile(7, 4);
    REQUIRE(backend::relation_store<tasks::Claim>(world.registry).contains(robot, target));
    look_at_map(world);
    const auto progress = world.registry.get<tasks::Work>(target).progress;
    const auto pixel    = screen_at(world, robot);
    cactus_raylib_fake::set_mouse_position(pixel);
    cactus_raylib_fake::set_mouse_button_down(MOUSE_BUTTON_LEFT, true);
    cactus_raylib_fake::set_mouse_button_pressed_this_frame(MOUSE_BUTTON_LEFT, true);
    world.frame();
    cactus_raylib_fake::set_mouse_button_pressed_this_frame(MOUSE_BUTTON_LEFT, false);
    cactus_raylib_fake::set_mouse_button_down(MOUSE_BUTTON_LEFT, false);
    cactus_raylib_fake::set_mouse_button_released_this_frame(MOUSE_BUTTON_LEFT, true);
    const auto before_release = world.registry.get<tasks::Work>(target).progress;
    world.frame();
    cactus_raylib_fake::set_mouse_button_released_this_frame(MOUSE_BUTTON_LEFT, false);
    REQUIRE(held(world, robot));
    REQUIRE(world.registry.get<tasks::Work>(target).progress == before_release);
    REQUIRE(before_release >= progress);
    const auto enemy = world.worker(6, 4);
    make_enemy(world, enemy);
    const auto health = world.registry.get<units::Unit>(robot).health;
    world.frame(60);
    REQUIRE(world.registry.get<tasks::Work>(target).progress == before_release);
    REQUIRE_FALSE(backend::relation_store<tasks::Claim>(world.registry).has_from(robot));
    REQUIRE_FALSE(backend::relation_store<tasks::Located>(world.registry).has_from(robot));
    REQUIRE(world.registry.get<units::Unit>(robot).health == health);
    REQUIRE(world.registry.get<units::Unit>(enemy).health == units::ROBOT_STATS.health);
    REQUIRE_FALSE(backend::relation_store<hud::Seen>(world.registry).has_from(robot));
    REQUIRE_FALSE(world.registry.get<ModelRenderer>(robot).visible);
    int bars = 0;
    for (const auto [entity, bar, link, draw] : world.registry.view<hud::Bar, Parent, ModelRenderer>().each()) {
        if (link.parent == robot) {
            REQUIRE_FALSE(draw.visible);
            ++bars;
        }
    }
    REQUIRE(bars == 4);
    REQUIRE_FALSE(world.registry.get<cactus_gen::stdlib::render::text::ScreenLabel>(robot).visible);
}

TEST_CASE("Dungeon a slap hurts a little and speeds an own unit up for a while",
          "[cactus-dungeon][controls][headless][slap]") {
    namespace animation = cactus_gen::animation;
    World world(7, 0);
    world.frame(8);
    const auto robot = world.worker(6, 4);
    world.mark(7, 4, game::Kind::InfiniteGold);
    const auto enemy = world.worker(3, 3);
    make_enemy(world, enemy);
    world.frame(12);
    look_at_map(world);
    const auto target  = world.tile(7, 4);
    const auto advance = [&] {
        const auto before = world.registry.get<tasks::Work>(target).progress;
        world.frame(6);
        return std::fmod(world.registry.get<tasks::Work>(target).progress - before + 2.0F, 2.0F);
    };
    const auto normal = advance();
    REQUIRE(normal > 0.0F);
    click_world(world, screen_at(world, robot), MOUSE_BUTTON_RIGHT);
    REQUIRE(world.registry.all_of<units::Slapped>(robot));
    REQUIRE(world.registry.get<units::Unit>(robot).health == units::ROBOT_STATS.health - units::SLAP_DAMAGE);
    world.frame();
    REQUIRE(world.registry.get<animation::Motion>(robot).pose == animation::Pose::Hit);
    const auto slapped = advance();
    REQUIRE(slapped > normal * 1.25F);
    click_world(world, screen_at(world, enemy), MOUSE_BUTTON_RIGHT);
    REQUIRE_FALSE(world.registry.all_of<units::Slapped>(enemy));
    REQUIRE(world.registry.get<units::Unit>(enemy).health == units::ROBOT_STATS.health);
    world.frames_until(1200, [&] { return !world.registry.all_of<units::Slapped>(robot); });
    REQUIRE_FALSE(world.registry.all_of<units::Slapped>(robot));
}

TEST_CASE("Dungeon a slapped unit walks faster", "[cactus-dungeon][controls][headless][slap]") {
    World world(7, 0);
    world.frame(8);
    const auto plain = world.worker(3, 3);
    const auto quick = world.worker(5, 3);
    world.frame(2);
    backend::generated_process_root_event(world.registry, units::SlapEvent{}, quick);
    world.frame();
    auto& headings = backend::relation_store<tasks::Heading>(world.registry);
    headings.add(plain, world.tile(3, 4), {});
    headings.add(quick, world.tile(5, 4), {});
    const auto plain_from = world.registry.get<Transform>(plain).position.z;
    const auto quick_from = world.registry.get<Transform>(quick).position.z;
    world.frame();
    const auto plain_step = world.registry.get<Transform>(plain).position.z - plain_from;
    const auto quick_step = world.registry.get<Transform>(quick).position.z - quick_from;
    REQUIRE(plain_step > 0.0F);
    REQUIRE(quick_step > plain_step * 1.25F);
}

TEST_CASE("Dungeon the Hand tags and untags walls by click", "[cactus-dungeon][controls][headless][tagging]") {
    World world(7, 0);
    world.frame(12);
    auto& marks        = backend::relation_store<tasks::DigMark>(world.registry);
    const auto& camera = world.registry.get<camera::CameraView>(overview());
    world.registry.patch<game::Tile>(world.tile(7, 4), [&](game::Tile& cactus_value) { cactus_value.kind = game::Kind::Earth; });
    click_world(world, camera::to_screen(camera, roof(world, 7, 4)).position);
    REQUIRE(marks.contains(world.human(), world.tile(7, 4)));
    world.frame(2);
    click_world(world, camera::to_screen(camera, roof(world, 7, 4)).position);
    REQUIRE_FALSE(marks.contains(world.human(), world.tile(7, 4)));
}

TEST_CASE("Dungeon a drag tags diggable walls or untags marked ones", "[cactus-dungeon][controls][headless][tagging]") {
    World world(7, 0);
    world.frame(12);
    auto& marks = backend::relation_store<tasks::DigMark>(world.registry);
    const auto set_kind = [&](int x, int z, game::Kind kind) {
        const auto tile = world.tile(x, z);
        world.registry.patch<game::Tile>(tile, [&](game::Tile& cactus_value) { cactus_value.kind = kind; });
        if (kind == game::Kind::Floor) {
            for (auto [entity, cell] : world.registry.view<Cell>().each()) {
                if (cell.y > 0 && cell.x == x && cell.z == z) {
                    world.registry.remove<Solid>(entity);
                }
            }
        } else {
            world.registry.emplace_or_replace<Solid>(tile);
        }
    };
    for (const auto [x, z] : {std::pair{7, 3}, std::pair{8, 3}, std::pair{9, 3}, std::pair{7, 4}}) {
        set_kind(x, z, game::Kind::Earth);
    }
    set_kind(8, 4, game::Kind::Rock);
    set_kind(9, 4, game::Kind::Floor);
    world.frame(2);
    const auto& camera = world.registry.get<camera::CameraView>(overview());
    const auto pixel   = [&](int x, int z) { return camera::to_screen(camera, roof(world, x, z)).position; };
    drag_world(world, pixel(9, 3), pixel(7, 4));
    for (const auto [x, z] : {std::pair{7, 3}, std::pair{8, 3}, std::pair{9, 3}, std::pair{7, 4}}) {
        INFO(x << "," << z);
        REQUIRE(marks.contains(world.human(), world.tile(x, z)));
    }
    REQUIRE_FALSE(marks.contains(world.human(), world.tile(8, 4)));
    REQUIRE_FALSE(marks.contains(world.human(), world.tile(9, 4)));
    world.frame(2);
    drag_world(world, pixel(9, 3), pixel(7, 4));
    for (const auto [x, z] : {std::pair{7, 3}, std::pair{8, 3}, std::pair{9, 3}, std::pair{7, 4}}) {
        INFO(x << "," << z);
        REQUIRE_FALSE(marks.contains(world.human(), world.tile(x, z)));
    }
}

TEST_CASE("Dungeon native construction picks the visible floor surface", "[cactus-dungeon][controls][headless]") {
    World world(7, 0);
    world.frame(12);
    press(world, hud_button(world, hud::Action::Lair));
    const auto& camera = world.registry.get<camera::CameraView>(overview());
    click_world(world, camera::to_screen(camera, Vector3{3.5F, 1.0F, 3.55F}).position);
    world.frame(8);
    REQUIRE(world.registry.all_of<rooms::RoomTile>(world.tile(3, 3)));
}

TEST_CASE("Dungeon native digging picks the visible wall roof", "[cactus-dungeon][controls][headless]") {
    World world(7, 0);
    world.frame(12);
    const auto& camera = world.registry.get<camera::CameraView>(overview());
    click_world(world, camera::to_screen(camera, roof(world, 7, 4)).position);
    REQUIRE(backend::relation_store<tasks::DigMark>(world.registry).contains(world.human(), world.tile(7, 4)));
}

TEST_CASE("Dungeon clicking a wall marks digging and right click returns to the Hand",
          "[cactus-dungeon][controls][headless]") {
    World world(7, 0);
    world.frame(12);
    auto& marks        = backend::relation_store<tasks::DigMark>(world.registry);
    const auto& camera = world.registry.get<camera::CameraView>(overview());
    click_world(world, camera::to_screen(camera, roof(world, 7, 4)).position);
    REQUIRE(marks.contains(world.human(), world.tile(7, 4)));
    press(world, hud_button(world, hud::Action::Lair));
    REQUIRE(world.registry.all_of<controls::Tool::Build>(overview()));
    click_world(world, Vector2{640.0F, 360.0F}, MOUSE_BUTTON_RIGHT);
    REQUIRE(world.registry.all_of<controls::Tool::Hand>(overview()));
}

TEST_CASE("Dungeon HUD blocks Hand drops under the minimap", "[cactus-dungeon][controls][headless]") {
    World world(7, 0);
    world.frame(12);
    const auto worker = world.worker(kMiddle - 1, kMiddle - 1);
    backend::generated_process_root_event(world.registry, units::PickedUpEvent{1}, worker);
    world.registry.patch<controls::Rig>(overview(), [&](auto& written) { written.focus = Vector3{kMiddle - 0.5F, 0.0F, kMiddle - 0.5F}; });
    world.registry.patch<controls::Rig>(overview(), [&](auto& written) { written.zoom = 8.0F; });
    world.frame(4);
    REQUIRE(held(world, worker));
    click_world(world, Vector2{1000.0F, 200.0F}, MOUSE_BUTTON_RIGHT);
    world.frame();
    REQUIRE(held(world, worker));
}

TEST_CASE("Dungeon rendering uses cameras declared by imported modules", "[cactus-dungeon][controls][headless]") {
    World world(7, 1);
    world.frame(8);
    world.registry.patch<controls::Rig>(overview(), [&](auto& written) { written.focus = Vector3{kMiddle - 0.5F, 0.0F, kMiddle - 0.5F}; });
    world.registry.patch<controls::Rig>(overview(), [&](auto& written) { written.zoom = 30.0F; });
    world.registry.patch<controls::Rig>(overview(), [&](auto& written) { written.yaw = 0.3F; });
    world.frame(3);
    const auto main_position = world.registry.get<Transform>(overview()).position;
    const auto& map          = world.registry.get<cactus_gen::stdlib::camera::flat::Camera>(minimap(world));
    bool main_camera         = false;
    bool map_camera          = false;
    for (const auto& call : cactus_raylib_fake::call_log()) {
        if (const auto* begin = std::get_if<cactus_raylib_fake::RecordedBeginMode3D>(&call)) {
            main_camera = main_camera || cactus_raylib_fake::approx_equal(begin->camera.position, main_position);
        }
        if (const auto* begin = std::get_if<cactus_raylib_fake::RecordedBeginMode2D>(&call)) {
            map_camera = map_camera || (cactus_raylib_fake::approx_equal(begin->camera.target, map.offset) &&
                                        std::abs(begin->camera.zoom - map.zoom) < 1e-4F);
        }
    }
    REQUIRE(main_camera);
    REQUIRE(map_camera);
}

TEST_CASE("Dungeon full-map AI versus AI for ten simulated minutes", "[.dungeon-ai-performance]") {
    const KeepCheckOff timed;
    cactus_test::ScopedPersistenceAdapter scoped(backend::make_example_file_adapter("build/dungeon-benchmark-saves"));
    World world(7, 4, 85);
    world.frame(12);
    const auto human = world.human();
    const auto enemy = cactus_gen::detail::generated_named_slots().world.Enemy;
    world.registry.emplace_or_replace<ai::Brain>(human);
    world.registry.emplace_or_replace<ai::Brain>(enemy);
    std::vector<double> milliseconds;
    milliseconds.reserve(36000);
    int matches = 1;
    // Full searches and repairs of both route caches so far.
    const auto route_work = [&] {
        auto& walk     = backend::derived_relation<territory::Route>(world.registry);
        auto& approach = backend::derived_relation<tasks::Route>(world.registry);
        return std::pair{walk.builds() + approach.builds(), walk.repairs() + approach.repairs()};
    };
    auto routes_before = route_work();
    while (milliseconds.size() < 36000) {
        const auto mode =
            world.registry.get<session::Session>(cactus_gen::detail::generated_named_slots().session.Game).mode;
        if (mode == session::SessionMode::GameOver) {
            backend::generated_process_root_event(world.registry, flow::NewGameRequestedEvent{});
            ++matches;
        }
        const auto start = std::chrono::steady_clock::now();
        world.frame();
        if (mode != session::SessionMode::Playing) {
            continue;
        }
        milliseconds.push_back(
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        if (milliseconds.size() % 3600 == 0) {
            const auto count = milliseconds.size();
            const auto sum   = std::accumulate(milliseconds.end() - 3600, milliseconds.end(), 0.0);
            std::vector<double> recent(milliseconds.end() - 3600, milliseconds.end());
            std::ranges::nth_element(recent, recent.begin() + 3420);
            const auto routes = route_work();
            std::cout << "active_seconds=" << count / 60 << " recent_mean_ms=" << sum / 3600.0
                      << " recent_p95_ms=" << recent[3420] << " matches=" << matches
                      << " route_builds=" << routes.first - routes_before.first
                      << " route_repairs=" << routes.second - routes_before.second
                      << " units=" << world.registry.view<units::Unit>().size()
                      << " explored=" << backend::relation_store<hud::Explored>(world.registry).size() << std::endl;
            routes_before = routes;
        }
    }
    if (world.registry.get<session::Session>(cactus_gen::detail::generated_named_slots().session.Game).mode !=
        session::SessionMode::Playing) {
        backend::generated_process_root_event(world.registry, flow::NewGameRequestedEvent{});
        world.frame(16);
    }
    cactus_headless_test::dispatch_boundary_event(world.registry, hud::SaveRequestedEvent{});
    world.frame(2);
    const auto& state = world.registry.get<session::Session>(cactus_gen::detail::generated_named_slots().session.Game);
    REQUIRE(state.status == "Game saved");
    REQUIRE(world.registry.view<game::Tile>().size() == 85 * 85);
    REQUIRE(milliseconds.size() == 36000);
    const auto mean =
        std::accumulate(milliseconds.begin(), milliseconds.end(), 0.0) / static_cast<double>(milliseconds.size());
    std::ranges::sort(milliseconds);
    const auto p95        = milliseconds[milliseconds.size() * 95 / 100];
    const auto save_bytes = std::filesystem::file_size("build/dungeon-benchmark-saves/cactus-dungeon.cactussave");
    std::cout << "map=85 ai_players=2 samples=" << milliseconds.size() << " matches=" << matches << " mean_ms=" << mean
              << " p95_ms=" << p95 << " save_bytes=" << save_bytes << std::endl;
}

}  // namespace
