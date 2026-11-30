// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#if !defined(CACTUS_WALKED_EXE) || !defined(CACTUS_SORTED_EXE)
#error "CACTUS_WALKED_EXE and CACTUS_SORTED_EXE must name the two builds of the fixture"
#endif

#include "subprocess_command.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

std::vector<std::string> played(const std::string& executable, const fs::path& file) {
    REQUIRE(cactus_test::run_quoted(executable, {file.string()}) == 0);
    std::ifstream in(file);
    std::vector<std::string> lines;
    for (std::string line; std::getline(in, line);) {
        lines.push_back(line);
    }
    return lines;
}

// The `<rule> order` line of `frame`.
std::string order_of(const std::vector<std::string>& lines, int frame, const std::string& rule) {
    const auto start = std::ranges::find_if(
        lines, [&](const std::string& line) { return line.starts_with("frame " + std::to_string(frame) + " "); });
    REQUIRE(start != lines.end());
    const auto found = std::find_if(std::next(start), lines.end(), [&](const std::string& line) {
        return line.starts_with("frame ") || line.starts_with("  " + rule + " order");
    });
    REQUIRE(found != lines.end());
    REQUIRE(found->starts_with("  " + rule + " order"));
    return found->substr(rule.size() + 8);
}

struct Expected {
    int frame;
    const char* in_order;
    const char* by_layer;
};

}  // namespace

TEST_CASE("sprites drawn from storage order keep creation order and layer order, frame by frame",
          "[storage-order][subprocess]") {
    const auto root = fs::temp_directory_path() / "cactus_storage_order";
    fs::remove_all(root);
    fs::create_directories(root);
    const auto walked = played(CACTUS_WALKED_EXE, root / "walked.txt");
    const auto sorted = played(CACTUS_SORTED_EXE, root / "sorted.txt");

    // Sprite n sits at x = 10 n; 21, 23 and 25 are spawned on ticks 1, 3 and 5. Tick 2 destroys 3 and
    // gives 0, the oldest, a sprite on layer 1; tick 3 moves 6 to layer 0; 5 is hidden on odd ticks.
    const std::vector<Expected> expected{
        {.frame = 1, .in_order = " 1 2 3 4 6 21", .by_layer = " 2 4 1 3 21 6"},
        {.frame = 2, .in_order = " 0 1 2 4 5 6 21", .by_layer = " 2 4 0 1 21 5 6"},
        {.frame = 3, .in_order = " 0 1 2 4 6 21 23", .by_layer = " 2 4 6 23 0 1 21"},
        {.frame = 4, .in_order = " 0 1 2 4 5 6 21 23", .by_layer = " 2 4 6 23 0 1 21 5"},
        {.frame = 5, .in_order = " 0 1 2 4 6 21 23 25", .by_layer = " 2 4 6 23 0 1 21 25"},
    };
    for (const auto& frame : expected) {
        INFO("frame " << frame.frame);
        CHECK(order_of(walked, frame.frame, "DrawInOrder") == frame.in_order);
        CHECK(order_of(walked, frame.frame, "DrawByLayer") == frame.by_layer);
    }
    CHECK(std::ranges::any_of(walked, [](const std::string& line) {
        return line.contains("DrawSprites rows ") && !line.contains(" rows 0 ");
    }));

    REQUIRE(walked.size() == sorted.size());
    for (std::size_t line = 0; line < sorted.size(); ++line) {
        INFO("line " << line);
        CHECK(walked[line] == sorted[line]);
    }
    fs::remove_all(root);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity)
