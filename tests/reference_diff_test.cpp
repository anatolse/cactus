// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.

// Added to every headless-behavior executable: runs its fixture natively and in the
// reference interpreter with one scenario and seeded host edits, and compares the worlds
// after each step.

#include "backends/cpp-entt/host_edit.hpp"
#include "backends/cpp-entt/world_dump.hpp"
#include "backends/cpp-entt/runtime.hpp"
#include "backends/interp/interpreter.hpp"
#include "fake_raylib/fake_raylib.hpp"
#include "linked_program.hpp"
#include "reference_diff_host.hpp"
#include "reference_diff_known.hpp"

#include <catch2/catch_test_macros.hpp>

#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace cactus::runtime::entt_backend {
void reference_diff_start(entt::registry& registry);
void reference_diff_frame(entt::registry& registry, float dt);
void reference_diff_unload(entt::registry& registry);
std::string reference_diff_dump(entt::registry& registry, const EntityRanks& ranks);
void reference_diff_host_edit(entt::registry& registry, const EntityRanks& ranks, const std::vector<HostCommand>& commands);
}  // namespace cactus::runtime::entt_backend

namespace {

namespace backend = cactus::runtime::entt_backend;
namespace diff    = cactus_test::reference_diff;

constexpr int kFrames  = 120;
constexpr float kFrame = 1.0F / 60.0F;

// The window and mouse of one run: free of what earlier tests scripted, not at their defaults, and
// changed half-way.
class Window {
public:
    explicit Window(cactus::interp::Interpreter& interpreter) : interpreter_(&interpreter) {
        cactus_raylib_fake::reset();
        resize(1024, 577);
        move_mouse(Vector2{.x = 300.0F, .y = 200.0F});
    }
    ~Window() {
        cactus_raylib_fake::reset();
    }
    Window(const Window&)            = delete;
    Window& operator=(const Window&) = delete;
    Window(Window&&)                 = delete;
    Window& operator=(Window&&)      = delete;

    void before_frame(int frame) {
        if (frame == kFrames / 2) {
            resize(641, 480);
            move_mouse(Vector2{.x = 35.5F, .y = 410.0F});
        }
        interpreter_->set_screen_size(backend::screen_size());
    }

private:
    void resize(int width, int height) {
        cactus_raylib_fake::set_screen_size(width, height);
        interpreter_->set_screen_size(backend::screen_size());
    }

    void move_mouse(Vector2 position) {
        cactus_raylib_fake::set_mouse_position(position);
        interpreter_->set_mouse_position(position);
    }

    cactus::interp::Interpreter* interpreter_;
};

std::string known_list_text() {
    std::ifstream in(std::filesystem::path(CACTUS_TEST_SOURCE_DIR) / "tests" / "reference_diff_known.txt");
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

class Comparison {
public:
    Comparison(cactus::interp::Interpreter& interpreter,
               entt::registry& registry,
               const backend::EntityRanks& ranks,
               const cactus::DecoratedProgram& program)
        : interpreter_(&interpreter), registry_(&registry), ranks_(&ranks) {
        for (const auto& plan : program.fusable) {
            fused_.insert(cactus::make_canonical_id(plan.trait));
        }
    }

    // False once the worlds have differed; later steps are not compared.
    bool compare(const std::string& step) {
        native_      = backend::reference_diff_dump(*registry_, *ranks_);
        interpreted_ = interpreter_->dump(cactus::interp::Consumers::Hidden);
        return compare_dumps(step);
    }

    // For a step that runs no phase. The native build stores no fused projection: its dump computes
    // one from the current inputs, which is its value only right after the projector's phase.
    bool compare_without_fused(const std::string& step) {
        native_      = diff::without_traits(backend::reference_diff_dump(*registry_, *ranks_), fused_);
        interpreted_ = diff::without_traits(interpreter_->dump(cactus::interp::Consumers::Hidden), fused_);
        return compare_dumps(step);
    }

    [[nodiscard]] const std::optional<diff::Difference>& difference() const {
        return difference_;
    }
    [[nodiscard]] std::string context() const {
        return "last equal step: " + previous_ + "\n--- native\n" + native_ + "--- interpreter\n" + interpreted_;
    }

private:
    bool compare_dumps(const std::string& step) {
        difference_  = diff::first_difference(step, native_, interpreted_);
        if (!difference_.has_value()) {
            previous_ = step;
        }
        return !difference_.has_value();
    }

    cactus::interp::Interpreter* interpreter_;
    entt::registry* registry_;
    const backend::EntityRanks* ranks_;
    std::set<std::string> fused_;  // canonical ids
    std::string native_;
    std::string interpreted_;
    std::string previous_ = "none";
    std::optional<diff::Difference> difference_;
};

// The interpreter's value as the native entry point takes it; an `entity_id` by creation rank.
backend::HostValue native_value(const cactus::interp::Value& value, const cactus::interp::Interpreter& interpreter) {
    return std::visit(
        [&]<typename T>(const T& held) -> backend::HostValue {
            if constexpr (std::is_same_v<T, int>) {
                return std::int64_t{held};
            } else if constexpr (std::is_same_v<T, float>) {
                return double{held};
            } else if constexpr (std::is_same_v<T, cactus::interp::EntityValue>) {
                return backend::EntityRank{.rank = interpreter.rank(held.issue)};
            } else if constexpr (std::is_same_v<T, cactus::interp::EnumValue>) {
                return backend::EnumMember{.name = held.member};
            } else if constexpr (std::is_constructible_v<backend::HostValue, T>) {
                return held;
            } else {
                throw std::invalid_argument("a host edit value of a type the native entry point does not take");
            }
        },
        value.data);
}

std::vector<backend::HostCommand> native_edit(const cactus::interp::HostEdit& edit,
                                              const cactus::interp::Interpreter& interpreter) {
    std::vector<backend::HostCommand> commands;
    for (const auto& command : edit) {
        backend::HostCommand native{.kind     = static_cast<backend::HostCommand::Kind>(command.kind),
                                    .rank     = command.rank,
                                    .trait    = command.trait,
                                    .fields   = {},
                                    .relation = command.relation,
                                    .to_rank  = command.to_rank};
        for (const auto& [name, value] : command.fields) {
            native.fields.emplace_back(name, native_value(value, interpreter));
        }
        commands.push_back(std::move(native));
    }
    return commands;
}

// The seeded host edits of one run, and what they were, for a failure report.
class HostEdits {
public:
    HostEdits(const cactus::DecoratedProgram& program, std::uint64_t seed)
        : generator_(diff::host_facts(program), seed) {}

    // Submits the frame's edit, possibly empty, to both sides, then drains the host on both.
    void before_frame(int frame,
                      cactus::interp::Interpreter& interpreter,
                      entt::registry& registry,
                      const backend::EntityRanks& ranks) {
        cactus::interp::HostEdit edit;
        if (generator_.edits_before(frame)) {
            edit = generator_.edit(diff::view_of(interpreter, generator_.facts()));
        }
        if (!edit.empty()) {
            ++count_;
            log_ += "before frame " + std::to_string(frame) + ":\n" +
                    diff::describe(edit, [&](std::uint64_t id) { return "#" + std::to_string(interpreter.rank(id)); });
        }
        backend::reference_diff_host_edit(registry, ranks, native_edit(edit, interpreter));
        if (!edit.empty()) {
            interpreter.submit(edit);
        }
        interpreter.drain_host();
    }

    [[nodiscard]] std::size_t count() const {
        return count_;
    }
    [[nodiscard]] std::string report() const {
        const auto seed = std::to_string(generator_.seed());
        return "host edit seed " + seed + " (replay with " + diff::kSeedVariable + "=" + seed + "), " +
               std::to_string(count_) + " edits\n" + log_;
    }

private:
    diff::HostEditGenerator generator_;
    std::size_t count_ = 0;
    std::string log_;
};

void run_scenario(Comparison& comparison,
                  cactus::interp::Interpreter& interpreter,
                  entt::registry& registry,
                  const backend::EntityRanks& ranks,
                  HostEdits& edits) {
    Window window(interpreter);
    backend::reference_diff_start(registry);
    interpreter.start();
    if (!comparison.compare_without_fused("load")) {
        return;
    }
    const auto dt = cactus::runtime::clean_frame_dt(kFrame);
    const cactus::interp::Fields frame{{"dt", cactus::interp::Value{dt}},
                                       {"delta", cactus::interp::Value{cactus::duration_from_seconds(dt)}}};
    for (int index = 1; index <= kFrames; ++index) {
        window.before_frame(index);
        if (index >= diff::HostEditGenerator::kFirstEditFrame) {
            edits.before_frame(index, interpreter, registry, ranks);
        }
        backend::reference_diff_frame(registry, kFrame);
        interpreter.frame(frame);
        if (!comparison.compare("frame " + std::to_string(index))) {
            return;
        }
    }
    backend::reference_diff_unload(registry);
    interpreter.stop();
    comparison.compare_without_fused("unload");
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
        SKIP(diff::skip_message(errors.diagnostics()));
    }

    entt::registry registry;
    const backend::EntityRanks ranks(registry);
    Comparison comparison(*interpreter, registry, ranks, *linked.program);
    HostEdits edits(*linked.program, diff::seed_for(CACTUS_REFERENCE_DIFF_TARGET));
    try {
        run_scenario(comparison, *interpreter, registry, ranks, edits);
    } catch (const std::exception& error) {
        FAIL(std::string(error.what()) + "\n" + edits.report());
    }
    std::cout << CACTUS_REFERENCE_DIFF_TARGET << ": " << edits.count() << " host edits\n";

    const auto verdict = diff::judge(CACTUS_REFERENCE_DIFF_TARGET, comparison.difference(), diff::parse_known(known_list_text()));
    INFO(comparison.context());
    if (!verdict.passes) {
        FAIL(verdict.message + "\n" + edits.report());
    }
    SUCCEED(verdict.message);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
