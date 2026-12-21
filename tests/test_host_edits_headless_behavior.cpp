// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP

#include "backends/cpp-entt/host_edit.hpp"
#include "backends/interp/interpreter.hpp"
#include "linked_program.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>

namespace game    = cactus_gen::host_edits;
namespace backend = cactus::runtime::entt_backend;
namespace interp  = cactus::interp;

namespace {

// One host edit given to the native build and to the reference interpreter in the same terms.
struct Both {
    std::vector<backend::HostCommand> native;
    interp::HostEdit interpreted;
};

class Sides {
public:
    Sides()
        : pipeline_(std::filesystem::path(CACTUS_TEST_BINARY_DIR) / "host_edits")
        , linked_(pipeline_.build(CACTUS_REFERENCE_DIFF_SOURCE,
                                  {std::filesystem::path(CACTUS_REFERENCE_DIFF_SOURCE).parent_path()}))
        , ranks_(registry_) {
        REQUIRE(linked_.program.has_value());
        cactus::ErrorReporter errors;
        interpreter_ = interp::Interpreter::load(*linked_.program, errors);
        REQUIRE(interpreter_ != nullptr);
        backend::reference_diff_start(registry_);
        interpreter_->start();
    }

    void apply(const Both& edit) {
        backend::reference_diff_host_edit(registry_, ranks_, edit.native);
        interpreter_->submit(edit.interpreted);
        interpreter_->drain_host();
    }

    [[nodiscard]] std::string native_dump() {
        return backend::reference_diff_dump(registry_, ranks_);
    }
    [[nodiscard]] std::string interpreted_dump() const {
        return interpreter_->dump(interp::Consumers::Hidden);
    }
    [[nodiscard]] std::uint64_t rank(entt::entity entity) const {
        return ranks_.rank(entity);
    }
    [[nodiscard]] entt::registry& registry() {
        return registry_;
    }
    [[nodiscard]] interp::Interpreter& interpreter() {
        return *interpreter_;
    }

private:
    cactus_test::ProgramPipeline pipeline_;
    cactus_test::LinkedProgram linked_;
    entt::registry registry_;
    backend::EntityRanks ranks_;
    std::unique_ptr<interp::Interpreter> interpreter_;
};

const auto& slots() {
    return cactus_gen::detail::generated_named_slots().host_edits;
}

}  // namespace

TEST_CASE("A host edit runs natively as a host-clock activation, like the interpreter's", "[runtime][host-edit]") {
    Sides sides;
    REQUIRE(sides.native_dump() == sides.interpreted_dump());
    const auto torch = sides.rank(slots().Torch);
    const auto stone = sides.rank(slots().Stone);
    using Kind       = backend::HostCommand::Kind;
    using IKind      = interp::HostCommandKind;

    sides.apply({.native      = {{.kind = Kind::Add, .rank = torch, .trait = "host_edits.Burning"}},
                 .interpreted = {{.kind = IKind::Add, .rank = torch, .trait = "host_edits.Burning"}}});
    CHECK(sides.registry().all_of<game::Burning>(slots().Torch));
    CHECK(sides.registry().get<game::Log>(slots().Journal).seq == 1);  // on added Burning, then its cascade
    CHECK(sides.native_dump() == sides.interpreted_dump());

    const auto added = sides.registry().get<game::Log>(slots().Journal).added;
    sides.apply({.native = {{.kind   = Kind::Add,
                             .rank   = torch,
                             .trait  = "host_edits.Tile",
                             .fields = {{"kind", std::int64_t{7}}, {"weight", std::int64_t{4}}}}},
                 .interpreted = {{.kind   = IKind::Add,
                                  .rank   = torch,
                                  .trait  = "host_edits.Tile",
                                  .fields = {{"kind", interp::Value{7}}, {"weight", interp::Value{4}}}}}});
    CHECK(sides.registry().get<game::Tile>(slots().Torch).kind == 7);
    CHECK(sides.registry().get<game::Log>(slots().Journal).added == added);  // a replace fires nothing
    CHECK(sides.native_dump() == sides.interpreted_dump());

    sides.apply({.native      = {{.kind   = Kind::Set,
                                  .rank   = stone,
                                  .trait  = "host_edits.Tile",
                                  .fields = {{"weight", std::int64_t{9}}}}},
                 .interpreted = {{.kind   = IKind::Set,
                                  .rank   = stone,
                                  .trait  = "host_edits.Tile",
                                  .fields = {{"weight", interp::Value{9}}}}}});
    CHECK(sides.registry().get<game::Tile>(slots().Stone).weight == 9);
    CHECK(sides.native_dump() == sides.interpreted_dump());

    sides.apply({.native      = {{.kind     = Kind::AddRow,
                                  .rank     = torch,
                                  .fields   = {{"w", std::int64_t{3}}},
                                  .relation = "host_edits.Link",
                                  .to_rank  = stone}},
                 .interpreted = {{.kind     = IKind::AddRow,
                                  .rank     = torch,
                                  .fields   = {{"w", interp::Value{3}}},
                                  .relation = "host_edits.Link",
                                  .to_rank  = stone}}});
    CHECK(sides.native_dump().contains("host_edits.Link("));
    CHECK(sides.native_dump() == sides.interpreted_dump());

    sides.apply(
        {.native = {{.kind = Kind::RemoveRow, .rank = torch, .relation = "host_edits.Link", .to_rank = stone}},
         .interpreted = {{.kind = IKind::RemoveRow, .rank = torch, .relation = "host_edits.Link", .to_rank = stone}}});
    CHECK_FALSE(sides.native_dump().contains("host_edits.Link("));
    CHECK(sides.native_dump() == sides.interpreted_dump());

    sides.apply({.native      = {{.kind = Kind::Remove, .rank = stone, .trait = "host_edits.Tile"}},
                 .interpreted = {{.kind = IKind::Remove, .rank = stone, .trait = "host_edits.Tile"}}});
    CHECK(sides.registry().get<game::Log>(slots().Journal).removed == 1);
    CHECK(sides.native_dump() == sides.interpreted_dump());
}

TEST_CASE("A host edit resolves a stale rank to a stale handle", "[runtime][host-edit]") {
    Sides sides;
    const auto ember   = sides.rank(slots().Ember);
    const auto journal = sides.rank(slots().Journal);
    sides.interpreter().post("Cull");
    sides.interpreter().drain_host();
    cactus::runtime::entt_backend::generated_inject_external_event(game::CullEvent{});
    cactus::runtime::entt_backend::generated_drain_external_events(sides.registry());
    REQUIRE_FALSE(sides.registry().valid(slots().Ember));

    const auto ember_identity = sides.interpreter().identity(ember);
    sides.apply({.native      = {{.kind   = backend::HostCommand::Kind::Set,
                                  .rank   = journal,
                                  .trait  = "host_edits.Aim",
                                  .fields = {{"target", backend::EntityRank{ember}}}}},
                 .interpreted = {{.kind   = interp::HostCommandKind::Set,
                                  .rank   = journal,
                                  .trait  = "host_edits.Aim",
                                  .fields = {{"target", interp::Value{interp::EntityValue{.issue = ember_identity}}}}}}});
    const auto target = sides.registry().get<game::Aim>(slots().Journal).target;
    CHECK(target != entt::entity{entt::null});
    CHECK_FALSE(sides.registry().valid(target));
    CHECK(sides.native_dump().contains("host_edits.Aim.target = #" + std::to_string(ember) + " stale"));
    CHECK(sides.native_dump() == sides.interpreted_dump());
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
