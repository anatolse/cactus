#pragma once

#include "backends/interp/value.hpp"
#include "common/error_reporter.hpp"
#include "frontend/semantic_analyzer.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cactus::interp {

class Machine;
struct ButtonState;

using Fields = std::vector<std::pair<std::string, Value>>;

// Runs a linked program by the rules of spec/activation_semantics.md, with no C++ build.
// The program must outlive the interpreter. Names are canonical ids or unique local names.
class Interpreter {
public:
    // Null, with each construct outside the fragment reported, when the program leaves it.
    [[nodiscard]] static std::unique_ptr<Interpreter> load(const DecoratedProgram& program, ErrorReporter& errors);

    explicit Interpreter(const DecoratedProgram& program);
    ~Interpreter();
    Interpreter(const Interpreter&)            = delete;
    Interpreter& operator=(const Interpreter&) = delete;
    Interpreter(Interpreter&&)                 = delete;
    Interpreter& operator=(Interpreter&&)      = delete;

    // Startup arrival, then the `load` boundary.
    void start();
    // The `unload` boundary, then the delayed queues are discarded.
    void stop();
    // One activation of a phase, with the payload fields the host gives it.
    void activate(std::string_view phase, const Fields& fields = {});
    // A host event waiting for the next drain; recipient 0 broadcasts.
    void post(std::string_view event, const Fields& fields = {}, std::uint64_t recipient = 0);
    void drain_host();
    void set_button(std::string_view input, bool pressed, bool down, bool released);

    [[nodiscard]] std::uint64_t entity(std::string_view name) const;
    // Live entities that carry the trait, in creation order.
    [[nodiscard]] std::vector<std::uint64_t> carriers(std::string_view trait) const;
    [[nodiscard]] bool has(std::uint64_t entity, std::string_view trait) const;
    [[nodiscard]] Value field(std::uint64_t entity, std::string_view trait, std::string_view field) const;
    [[nodiscard]] Value field(std::string_view entity, std::string_view trait, std::string_view field) const;
    [[nodiscard]] std::size_t delayed(std::string_view clock) const;
    // The world, one line per fact, in creation order then canonical trait order.
    [[nodiscard]] std::string dump() const;

private:
    std::unique_ptr<Machine> machine_;
};

}  // namespace cactus::interp
