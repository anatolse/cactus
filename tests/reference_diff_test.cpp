// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.

// Added to every headless-behavior executable: runs its fixture natively and in the
// reference interpreter with one scenario and compares the worlds after each step.

#include "backends/cpp-entt/world_dump.hpp"
#include "backends/interp/interpreter.hpp"
#include "linked_program.hpp"
#include "reference_diff_known.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>

namespace cactus::runtime::entt_backend {
void reference_diff_start(entt::registry& registry);
void reference_diff_frame(entt::registry& registry, float dt);
void reference_diff_unload(entt::registry& registry);
std::string reference_diff_dump(entt::registry& registry, const EntityRanks& ranks);
}  // namespace cactus::runtime::entt_backend

namespace {

namespace backend = cactus::runtime::entt_backend;
namespace diff    = cactus_test::reference_diff;

constexpr int kFrames  = 120;
constexpr float kFrame = 1.0F / 60.0F;

std::string known_list_text() {
    std::ifstream in(std::filesystem::path(CACTUS_TEST_SOURCE_DIR) / "tests" / "reference_diff_known.txt");
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

class Comparison {
public:
    Comparison(cactus::interp::Interpreter& interpreter, entt::registry& registry, const backend::EntityRanks& ranks)
        : interpreter_(&interpreter), registry_(&registry), ranks_(&ranks) {}

    // False once the worlds have differed; later steps are not compared.
    bool compare(const std::string& step) {
        native_      = backend::reference_diff_dump(*registry_, *ranks_);
        interpreted_ = interpreter_->dump(cactus::interp::Consumers::Hidden);
        difference_  = diff::first_difference(step, native_, interpreted_);
        if (!difference_.has_value()) {
            previous_ = step;
        }
        return !difference_.has_value();
    }

    [[nodiscard]] const std::optional<diff::Difference>& difference() const {
        return difference_;
    }
    [[nodiscard]] std::string context() const {
        return "last equal step: " + previous_ + "\n--- native\n" + native_ + "--- interpreter\n" + interpreted_;
    }

private:
    cactus::interp::Interpreter* interpreter_;
    entt::registry* registry_;
    const backend::EntityRanks* ranks_;
    std::string native_;
    std::string interpreted_;
    std::string previous_ = "none";
    std::optional<diff::Difference> difference_;
};

void run_scenario(Comparison& comparison, cactus::interp::Interpreter& interpreter, entt::registry& registry) {
    backend::reference_diff_start(registry);
    interpreter.start();
    if (!comparison.compare("load")) {
        return;
    }
    const auto dt = cactus::runtime::clean_frame_dt(kFrame);
    const cactus::interp::Fields frame{{"dt", cactus::interp::Value{dt}},
                                       {"delta", cactus::interp::Value{cactus::duration_from_seconds(dt)}}};
    for (int index = 1; index <= kFrames; ++index) {
        backend::reference_diff_frame(registry, kFrame);
        interpreter.frame(frame);
        if (!comparison.compare("frame " + std::to_string(index))) {
            return;
        }
    }
    backend::reference_diff_unload(registry);
    interpreter.stop();
    comparison.compare("unload");
}

}  // namespace

TEST_CASE("The native build agrees with the reference interpreter", "[reference-diff]") {
    const std::filesystem::path source = CACTUS_REFERENCE_DIFF_SOURCE;
    cactus_test::ProgramPipeline pipeline(std::filesystem::path(CACTUS_TEST_BINARY_DIR) / "reference_diff" /
                                          CACTUS_REFERENCE_DIFF_TARGET);
    const auto linked = pipeline.build(source, {source.parent_path()});
    INFO(linked.describe());
    REQUIRE(linked.program.has_value());
    REQUIRE_FALSE(linked.has_errors());

    cactus::ErrorReporter errors;
    const auto interpreter = cactus::interp::Interpreter::load(*linked.program, errors);
    if (interpreter == nullptr) {
        const auto& first = errors.diagnostics().front();
        SKIP(first.location.filename + ":" + std::to_string(first.location.line) + ": " + first.message);
    }

    entt::registry registry;
    const backend::EntityRanks ranks(registry);
    Comparison comparison(*interpreter, registry, ranks);
    run_scenario(comparison, *interpreter, registry);

    const auto verdict = diff::judge(CACTUS_REFERENCE_DIFF_TARGET, comparison.difference(), diff::parse_known(known_list_text()));
    INFO(comparison.context());
    if (!verdict.passes) {
        FAIL(verdict.message);
    }
    SUCCEED(verdict.message);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
