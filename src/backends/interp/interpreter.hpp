#pragma once

#include "backends/interp/value.hpp"
#include "common/error_reporter.hpp"
#include "frontend/semantic_analyzer.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cactus::interp {

class Machine;
struct ButtonState;

using Fields = std::vector<std::pair<std::string, Value>>;

enum class HostCommandKind : std::uint8_t { Set, Add, Remove, AddRow, RemoveRow };

// One command of a host edit. Entities are named by creation rank; names are canonical ids or
// unique local names. An `entity_id` value in `fields` is an identity, as `field` returns it.
struct HostCommand {
    HostCommandKind kind = HostCommandKind::Set;
    std::uint64_t rank   = 0;  // the entity, or the row's from end
    std::string trait;         // Set, Add, Remove
    Fields fields;             // Set: the fields written; Add, AddRow: the values given
    std::string relation;      // AddRow, RemoveRow
    std::uint64_t to_rank = 0;
};

using HostEdit = std::vector<HostCommand>;

struct EntityView {
    std::uint64_t rank     = 0;
    std::uint64_t identity = 0;
    std::string origin;               // the canonical node string of the declaration or template node
    std::vector<std::string> traits;  // canonical ids, in canonical order
};

struct RowView {
    std::uint64_t from = 0;  // identities
    std::uint64_t to   = 0;
    Fields values;
};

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
    // One root `std.core.frame` with the given fields: the phases it reaches, by their cadence,
    // then one host drain.
    void frame(const Fields& root);
    // A host event waiting for the next drain; recipient 0 broadcasts.
    void post(std::string_view event, const Fields& fields = {}, std::uint64_t recipient = 0);
    // Queues a host edit behind the requests already waiting; throws std::invalid_argument, and
    // queues nothing, when a command is one no rule of the program could issue.
    void submit(const HostEdit& edit);
    void drain_host();
    void set_button(std::string_view input, bool pressed, bool down, bool released);
    // What `MeasureScreen` reads, in pixels, until the next call.
    void set_screen_size(Vector2 size);
    // What `std.input.mouse_position` answers, in pixels, until the next call.
    void set_mouse_position(Vector2 position);

    [[nodiscard]] std::uint64_t entity(std::string_view name) const;
    // Live entities that carry the trait, in creation order.
    [[nodiscard]] std::vector<std::uint64_t> carriers(std::string_view trait) const;
    [[nodiscard]] bool has(std::uint64_t entity, std::string_view trait) const;
    [[nodiscard]] Value field(std::uint64_t entity, std::string_view trait, std::string_view field) const;
    [[nodiscard]] Value field(std::string_view entity, std::string_view trait, std::string_view field) const;
    [[nodiscard]] std::size_t delayed(std::string_view clock) const;
    // Live entities in creation order.
    [[nodiscard]] std::vector<EntityView> entities() const;
    // A stored or kept relation's rows in position order.
    [[nodiscard]] std::vector<RowView> rows(std::string_view relation) const;
    // The identity of a creation rank, also once destroyed; 0 for a rank never given.
    [[nodiscard]] std::uint64_t identity(std::uint64_t rank) const;
    // The creation rank of an identity, also once destroyed; 0 for the null handle.
    [[nodiscard]] std::uint64_t rank(std::uint64_t identity) const;
    // The world, one line per fact, in creation order then canonical trait order.
    [[nodiscard]] std::string dump(Consumers consumers = Consumers::Shown) const;

private:
    struct Cadence {
        double accumulator = 0.0;
        double alpha       = 0.0;
    };

    [[nodiscard]] Fields bound_fields(const PhasePlan& plan, const Fields& root) const;
    void run_periodic(const PhasePlan& plan, float dt);
    [[nodiscard]] double rate_of(const PhasePlan& plan) const;

    std::unique_ptr<Machine> machine_;
    std::map<std::string, Cadence> cadences_;  // by periodic phase canonical id
};

}  // namespace cactus::interp
