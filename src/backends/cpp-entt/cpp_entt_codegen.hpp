#pragma once

#include "backends/cpp-entt/pass_plan.hpp"
#include "frontend/cost_report.hpp"
#include "frontend/semantic_analyzer.hpp"

#include <string>
#include <vector>

namespace cactus {

// Every handler's pass plan, made without printing code.
struct PlannedPasses {
    PassMethods methods;              // the text the reports print, by handler canonical id
    std::vector<PassAdvice> advice;   // in source order
};

class CppEnttCodegen {
public:
    // With `printed`, records the method of each pass it prints, by handler canonical id.
    static std::string generate(const DecoratedProgram& program, PassMethods* printed = nullptr);
    // Throws CodegenError when a pass asks for a combination the backend cannot print.
    static PlannedPasses plan(const DecoratedProgram& program);
};

}  // namespace cactus
