// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access,readability-function-cognitive-complexity)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "backends/cpp-entt/keep_versions.hpp"

#include <catch2/catch_test_macros.hpp>

#include <vector>

using namespace cactus::runtime::entt_backend;

namespace {

constexpr std::uint32_t kReader = 0;
constexpr std::uint32_t kWriter = 1;
constexpr std::uint32_t kWhole  = 2;

// Slot 0 is read by the reader and written by the writer; the whole subscriber reads it too.
KeepVersions three_units() {
    KeepVersions versions(1, 3);
    versions.subscribe(0, kReader);
    versions.subscribe(0, kWriter);
    versions.subscribe(0, kWhole, true);
    return versions;
}

}  // namespace

TEST_CASE("keep versions: a unit's own write leaves it clean", "[keep-versions]") {
    auto versions     = three_units();
    entt::registry registry;
    const auto entity = registry.create();
    versions.touch(0, entity, kWriter);
    CHECK(versions.take_dirty(kWriter) == std::vector<entt::entity>{});
    CHECK(versions.take_dirty(kReader) == std::vector<entt::entity>{entity});
    CHECK_FALSE(versions.take_dirty(kWhole).has_value());
}

TEST_CASE("keep versions: a touch without a writer marks every subscriber", "[keep-versions]") {
    auto versions     = three_units();
    entt::registry registry;
    const auto entity = registry.create();
    versions.touch(0, entity);
    CHECK(versions.take_dirty(kWriter) == std::vector<entt::entity>{entity});
    versions.touch(0);
    CHECK_FALSE(versions.take_dirty(kReader).has_value());
}

TEST_CASE("keep versions: an equal write changes nothing", "[keep-versions]") {
    int field = 4;
    CHECK_FALSE(assign_changed(field, 4));
    CHECK(assign_changed(field, 5));
    CHECK(field == 5);
    // A type without `==`, such as raylib's Color, compares its bytes.
    struct Rgba {
        unsigned char r, g, b, a;
    };
    Rgba color{.r = 1, .g = 2, .b = 3, .a = 4};
    CHECK_FALSE(assign_changed(color, Rgba{.r = 1, .g = 2, .b = 3, .a = 4}));
    CHECK(assign_changed(color, Rgba{.r = 9, .g = 2, .b = 3, .a = 4}));
    CHECK(color.r == 9);
}

TEST_CASE("keep versions: a handler run takes its changes and starts the next", "[keep-versions]") {
    auto versions = three_units();
    entt::registry registry;
    const auto entity = registry.create();
    // The first run is whole; then nothing changed.
    CHECK_FALSE(start_handler_run<>(registry, versions, kReader, true, false).dirty.has_value());
    CHECK(start_handler_run<>(registry, versions, kReader, true, false).unchanged);
    touch_changed_field(versions, 0, entity, kWriter, "T.f");
    const auto delta = start_handler_run<>(registry, versions, kReader, true, false);
    CHECK_FALSE(delta.unchanged);
    CHECK(delta.dirty == std::vector<entt::entity>{entity});
    // A full unit runs whole after any change, and a check run keeps no books.
    CHECK_FALSE(start_handler_run<>(registry, versions, kWhole, false, false).unchanged);
    touch_changed_field(versions, 0, entity, std::nullopt, "T.f");
    CHECK_FALSE(start_handler_run<>(registry, versions, kWhole, false, true).unchanged);
    CHECK_FALSE(start_handler_run<>(registry, versions, kWhole, false, false).unchanged);
    CHECK(start_handler_run<>(registry, versions, kWhole, false, false).unchanged);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access,readability-function-cognitive-complexity)
