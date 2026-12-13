// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access,readability-function-cognitive-complexity)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "backends/cpp-entt/keep_versions.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <utility>
#include <vector>

using namespace cactus::runtime::entt_backend;

namespace {

constexpr std::uint32_t kReader = 0;
constexpr std::uint32_t kWriter = 1;
constexpr std::uint32_t kWhole  = 2;

using Rows = std::vector<std::pair<entt::entity, entt::entity>>;

// Slot 0 is read by the reader and written by the writer; the whole reader reads it too.
// Every reader has run once, so each starts with no change.
void start_three_readers(ChangeFeeds& feeds) {
    feeds.read(0, kReader);
    feeds.read(0, kWriter);
    feeds.read_whole(0, kWhole);
    for (const auto reader : {kReader, kWriter, kWhole}) {
        (void)feeds.take(reader);
    }
}

std::vector<entt::entity> sorted(std::vector<entt::entity> entities) {
    std::ranges::sort(entities);
    return entities;
}

}  // namespace

TEST_CASE("change feeds: a reader that never ran learns everything", "[change-feeds]") {
    ChangeFeeds feeds(1, 1);
    feeds.read(0, kReader);
    CHECK(feeds.take(kReader).all);
    const auto next = feeds.take(kReader);
    CHECK_FALSE(next.all);
    CHECK(next.empty());
}

TEST_CASE("change feeds: a reader's own write leaves it clean", "[change-feeds]") {
    ChangeFeeds feeds(1, 3);
    start_three_readers(feeds);
    entt::registry registry;
    const auto entity = registry.create();
    feeds.touch(0, entity, kWriter);
    CHECK(feeds.take(kWriter).empty());
    CHECK(feeds.take(kReader).entities == std::vector<entt::entity>{entity});
    CHECK(feeds.take(kWhole).all);
}

TEST_CASE("change feeds: a touch without an entity tells every reader everything", "[change-feeds]") {
    ChangeFeeds feeds(1, 3);
    start_three_readers(feeds);
    entt::registry registry;
    const auto entity = registry.create();
    feeds.touch(0, entity);
    CHECK(feeds.take(kWriter).entities == std::vector<entt::entity>{entity});
    feeds.touch(0);
    CHECK(feeds.take(kReader).all);
}

TEST_CASE("change feeds: ten writes of one entity give one key", "[change-feeds]") {
    ChangeFeeds feeds(1, 3);
    start_three_readers(feeds);
    entt::registry registry;
    const auto first  = registry.create();
    const auto second = registry.create();
    for (int write = 0; write < 10; ++write) {
        feeds.touch(0, first);
    }
    feeds.touch(0, second);
    CHECK(sorted(feeds.take(kReader).entities) == sorted({first, second}));
    CHECK(feeds.take(kReader).empty());
}

TEST_CASE("change feeds: more keys than the cap turn into everything", "[change-feeds]") {
    ChangeFeeds feeds(1, 3);
    start_three_readers(feeds);
    entt::registry registry;
    // A domain of 400 allows 100 keys.
    feeds.limit(kReader, 400);
    std::vector<entt::entity> entities;
    entities.reserve(101);
    for (int index = 0; index < 101; ++index) {
        entities.push_back(registry.create());
    }
    for (int index = 0; index < 100; ++index) {
        feeds.touch(0, entities[static_cast<std::size_t>(index)]);
    }
    CHECK(feeds.take(kReader).entities.size() == 100);
    for (const auto entity : entities) {
        feeds.touch(0, entity);
    }
    const auto taken = feeds.take(kReader);
    CHECK(taken.all);
    CHECK(taken.entities.empty());
    // The writer's domain was never told, so it keeps the smallest cap.
    CHECK(feeds.take(kWriter).all);
}

TEST_CASE("change feeds: a small domain still allows the smallest cap", "[change-feeds]") {
    ChangeFeeds feeds(1, 3);
    start_three_readers(feeds);
    entt::registry registry;
    feeds.limit(kReader, 8);
    for (std::size_t index = 0; index < ChangeFeeds::kMinCap; ++index) {
        feeds.touch(0, registry.create());
    }
    CHECK(feeds.take(kReader).entities.size() == ChangeFeeds::kMinCap);
}

TEST_CASE("change feeds: a reset tells every reader everything", "[change-feeds]") {
    ChangeFeeds feeds(1, 3);
    start_three_readers(feeds);
    feeds.reset();
    CHECK(feeds.take(kReader).all);
    CHECK(feeds.take(kWriter).all);
    CHECK(feeds.take(kWhole).all);
    CHECK(feeds.take(kReader).empty());
}

TEST_CASE("change feeds: a relation row reaches each reader through its end", "[change-feeds]") {
    constexpr std::uint32_t kFrom = 0;
    constexpr std::uint32_t kTo   = 1;
    constexpr std::uint32_t kBoth = 2;
    constexpr std::uint32_t kRows = 3;
    ChangeFeeds feeds(1, 4);
    feeds.read(0, kFrom, FeedEnd::From);
    feeds.read(0, kTo, FeedEnd::To);
    feeds.read(0, kBoth, FeedEnd::BothEnds);
    feeds.read(0, kRows, FeedEnd::Row);
    for (const auto reader : {kFrom, kTo, kBoth, kRows}) {
        (void)feeds.take(reader);
    }
    entt::registry registry;
    const auto a = registry.create();
    const auto b = registry.create();
    feeds.touch_row(0, a, b);
    feeds.touch_row(0, a, b);
    CHECK(feeds.take(kFrom).entities == std::vector<entt::entity>{a});
    CHECK(feeds.take(kTo).entities == std::vector<entt::entity>{b});
    CHECK(sorted(feeds.take(kBoth).entities) == sorted({a, b}));
    const auto rows = feeds.take(kRows);
    CHECK(rows.entities.empty());
    CHECK(rows.rows == Rows{{a, b}});
}

TEST_CASE("change feeds: an equal write changes nothing", "[change-feeds]") {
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

TEST_CASE("change feeds: a unit run takes its changes and starts the next", "[change-feeds]") {
    ChangeFeeds feeds(1, 3);
    feeds.read(0, kReader);
    feeds.read(0, kWriter);
    feeds.read_whole(0, kWhole);
    entt::registry registry;
    const auto entity = registry.create();
    // The first run is whole; then nothing changed.
    CHECK_FALSE(start_unit_run(feeds, kReader, {.delta = true, .full_check = false}).dirty.has_value());
    CHECK(start_unit_run(feeds, kReader, {.delta = true, .full_check = false}).unchanged);
    touch_changed_field(feeds, 0, entity, kWriter, "T.f");
    const auto delta = start_unit_run(feeds, kReader, {.delta = true, .full_check = false});
    CHECK_FALSE(delta.unchanged);
    CHECK(delta.dirty == std::vector<entt::entity>{entity});
    // A full unit runs whole after any change, and a check run keeps no books.
    CHECK_FALSE(start_unit_run(feeds, kWhole, {.delta = false, .full_check = false}).unchanged);
    touch_changed_field(feeds, 0, entity, std::nullopt, "T.f");
    CHECK_FALSE(start_unit_run(feeds, kWhole, {.delta = false, .full_check = true}).unchanged);
    CHECK_FALSE(start_unit_run(feeds, kWhole, {.delta = false, .full_check = false}).unchanged);
    CHECK(start_unit_run(feeds, kWhole, {.delta = false, .full_check = false}).unchanged);
}

TEST_CASE("change feeds: a keep run is whole when something else changed what it keeps", "[change-feeds]") {
    ChangeFeeds feeds(1, 1);
    feeds.read(0, kReader);
    const auto keep = [&](std::uint64_t output) {
        return start_unit_run(feeds, kReader, {.delta = true, .full_check = false, .output = output});
    };
    CHECK(keep(1).whole);
    CHECK(keep(1).unchanged);
    const auto other = keep(2);
    CHECK(other.whole);
    CHECK_FALSE(other.dirty.has_value());
    CHECK(keep(2).unchanged);

    // Off, every run is whole and keeps no books.
    auto& enabled = incremental_runs_enabled();
    enabled       = false;
    CHECK(keep(2).whole);
    enabled = true;
    CHECK(keep(2).unchanged);
}

namespace {

std::vector<HostCheckPoint>& host_points() {
    static std::vector<HostCheckPoint> points;
    return points;
}

}  // namespace

// Persistence outcomes are drained inside an outer drain; its copies are taken only at its end.
TEST_CASE("change feeds: only the outermost host boundary checks host writes", "[change-feeds]") {
    entt::registry registry;
    auto& built       = incremental_check_built();
    const auto before = std::exchange(built, true);
    const auto check  = std::exchange(host_write_check(), [](entt::registry&, HostCheckPoint point) {
        host_points().push_back(point);
    });
    host_points().clear();
    check_host_writes(registry, HostCheckPoint::Start);
    check_host_writes(registry, HostCheckPoint::Start);
    check_host_writes(registry, HostCheckPoint::End);
    check_host_writes(registry, HostCheckPoint::End);
    check_host_writes(registry, HostCheckPoint::Start);
    CHECK(host_points() == std::vector{HostCheckPoint::Start, HostCheckPoint::End, HostCheckPoint::Start});
    host_write_check() = check;
    built              = before;
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,bugprone-unchecked-optional-access,readability-function-cognitive-complexity)
