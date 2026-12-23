#pragma once

// One program run natively and in the reference interpreter, for tests that give both the same host
// edits. Include it after the generated translation unit.

#include "backends/cpp-entt/host_edit.hpp"
#include "backends/interp/interpreter.hpp"
#include "linked_program.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace cactus_test {

// One host edit given to the native build and to the reference interpreter in the same terms.
struct BothEdits {
    std::vector<cactus::runtime::entt_backend::HostCommand> native;
    cactus::interp::HostEdit interpreted;
};

class Sides {
public:
    Sides()
        : pipeline_(std::filesystem::path(CACTUS_TEST_BINARY_DIR) / "interp_sides" /
                    std::filesystem::path(CACTUS_REFERENCE_DIFF_SOURCE).stem())
        , linked_(pipeline_.build(CACTUS_REFERENCE_DIFF_SOURCE,
                                  {std::filesystem::path(CACTUS_REFERENCE_DIFF_SOURCE).parent_path()}))
        , ranks_(registry_) {
        REQUIRE(linked_.program.has_value());
        cactus::ErrorReporter errors;
        interpreter_ = cactus::interp::Interpreter::load(*linked_.program, errors);
        REQUIRE(interpreter_ != nullptr);
        cactus::runtime::entt_backend::reference_diff_start(registry_);
        interpreter_->start();
    }

    void apply(const BothEdits& edit) {
        cactus::runtime::entt_backend::reference_diff_host_edit(registry_, ranks_, edit.native);
        interpreter_->submit(edit.interpreted);
        interpreter_->drain_host();
    }

    [[nodiscard]] std::string native_dump() {
        return cactus::runtime::entt_backend::reference_diff_dump(registry_, ranks_);
    }
    [[nodiscard]] std::string interpreted_dump() const {
        return interpreter_->dump(cactus::interp::Consumers::Hidden);
    }
    [[nodiscard]] std::uint64_t rank(entt::entity entity) const {
        return ranks_.rank(entity);
    }
    [[nodiscard]] entt::registry& registry() {
        return registry_;
    }
    [[nodiscard]] cactus::interp::Interpreter& interpreter() {
        return *interpreter_;
    }

private:
    ProgramPipeline pipeline_;
    LinkedProgram linked_;
    entt::registry registry_;
    cactus::runtime::entt_backend::EntityRanks ranks_;
    std::unique_ptr<cactus::interp::Interpreter> interpreter_;
};

}  // namespace cactus_test
