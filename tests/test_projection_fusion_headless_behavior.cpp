// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#if !defined(CACTUS_FUSED_EXE) || !defined(CACTUS_STORED_EXE)
#error "CACTUS_FUSED_EXE and CACTUS_STORED_EXE must name the two builds of the fixture"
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

}  // namespace

TEST_CASE("a fused build draws the same rows and keeps the same world as a stored build, frame by frame",
          "[projection-fusion][subprocess]") {
    const auto root = fs::temp_directory_path() / "cactus_projection_fusion";
    fs::remove_all(root);
    fs::create_directories(root);
    const auto stored = played(CACTUS_STORED_EXE, root / "stored.txt");
    const auto fused  = played(CACTUS_FUSED_EXE, root / "fused.txt");
    REQUIRE(stored.size() > 10);
    for (const auto* const rule : {"DrawSprites", "DrawShapes", "DrawLines", "DrawDots"}) {
        INFO(rule);
        CHECK(std::ranges::any_of(stored, [&](const std::string& line) {
            return line.contains(rule) && !line.contains(" rows 0 ");
        }));
    }
    CHECK(std::ranges::any_of(stored, [](const std::string& line) { return line.contains("text plain at"); }));
    CHECK(std::ranges::any_of(stored, [](const std::string& line) { return line.contains("text shaken at"); }));
    REQUIRE(fused.size() == stored.size());
    for (std::size_t line = 0; line < stored.size(); ++line) {
        INFO("line " << line);
        CHECK(fused[line] == stored[line]);
    }
    fs::remove_all(root);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity)
