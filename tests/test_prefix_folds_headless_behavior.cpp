#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <vector>

namespace {
namespace game = cactus_gen::prefix_folds_runtime;
namespace rt   = cactus::runtime::entt_backend;

struct World {
    entt::registry registry;
    std::vector<entt::entity> units;  // oldest first

    World() {
        cactus_headless_test::init_and_load(registry);
    }

    void tick() {
        cactus_headless_test::drive_frame(registry);
        units = rt::creation_ordered(registry, registry.view<const game::Unit>());
    }

    [[nodiscard]] const game::Unit& unit(entt::entity entity) const {
        return registry.get<const game::Unit>(entity);
    }

    // The units of `rows` that `keep` accepts.
    template <typename Keep>
    [[nodiscard]] std::vector<entt::entity> among(std::vector<entt::entity> rows, const Keep& keep) const {
        std::erase_if(rows, [&](entt::entity entity) { return !keep(unit(entity)); });
        return rows;
    }

    [[nodiscard]] int total(const std::vector<entt::entity>& rows) const {
        int sum = 0;
        for (const auto row : rows) {
            sum += unit(row).power;
        }
        return sum;
    }

    [[nodiscard]] int wrapped(const std::vector<entt::entity>& rows) const {
        unsigned product = 1;
        for (const auto row : rows) {
            product *= static_cast<unsigned>(unit(row).power);
        }
        return static_cast<int>(product);
    }

    template <typename Result>
    void check_common(const Result& result, const std::vector<entt::entity>& rows) const {
        int low    = rows.empty() ? 99 : unit(rows.front()).power;
        int high   = rows.empty() ? -99 : low;
        bool heavy = false;
        for (const auto row : rows) {
            low   = std::min(low, unit(row).power);
            high  = std::max(high, unit(row).power);
            heavy = heavy || unit(row).weight > 0.9F;
        }
        CHECK(result.count == static_cast<int>(rows.size()));
        CHECK(result.total == total(rows));
        CHECK(result.low == low);
        CHECK(result.high == high);
        CHECK(result.heavy == heavy);
        CHECK(result.wrapped == wrapped(rows));
    }

    void check_older(const game::Older& result, const std::vector<entt::entity>& rows) const {
        check_common(result, rows);
        float product           = 1.0F;
        entt::entity strongest  = entt::null;
        for (const auto row : rows) {
            product *= unit(row).weight;
            if (strongest == entt::null || unit(row).power > unit(strongest).power) {
                strongest = row;
            }
        }
        CHECK(result.product == product);
        CHECK(registry.valid(result.best) == !rows.empty());
        if (!rows.empty()) {
            CHECK(result.best == strongest);
        }
    }

    void check() const {
        for (std::size_t index = 0; index < units.size(); ++index) {
            INFO("unit " << index << " of " << units.size());
            const auto at     = units.begin() + static_cast<std::ptrdiff_t>(index);
            const auto& self  = unit(*at);
            const std::vector<entt::entity> older(units.begin(), at);
            const std::vector<entt::entity> newer(at + 1, units.end());

            check_older(registry.get<const game::Older>(*at), among(older, [&](const game::Unit& other) {
                            return other.team == self.team && other.lane == self.lane && !other.muted;
                        }));
            check_common(registry.get<const game::Newer>(*at),
                         among(newer, [&](const game::Unit& other) { return other.team == self.team; }));

            const auto& loose  = registry.get<const game::Loose>(*at);
            const auto counted = among(older, [&](const game::Unit& other) { return self.counts && other.counts; });
            CHECK(loose.rank == static_cast<int>(older.size()));
            CHECK(loose.live_older == static_cast<int>(counted.size()));
            if (!self.muted) {
                CHECK(loose.by_expression ==
                      total(among(older, [&](const game::Unit& other) { return other.lane == 1 - self.lane; })));
            }
        }
    }
};
}  // namespace

TEST_CASE("Folds over older and newer matches equal separate folds", "[runtime][prefix-fold]") {
    World world;
    for (int frame = 0; frame < 30; ++frame) {
        INFO("frame " << frame);
        world.tick();
        world.check();
    }
    CHECK(world.units.size() > 12);
}
