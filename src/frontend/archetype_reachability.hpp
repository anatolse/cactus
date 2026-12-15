#pragma once

#include "common/error_reporter.hpp"
#include "frontend/semantic_analyzer.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace cactus {

// What one stdlib native function creates when a handler calls it.
struct NativeCreation {
    bool pub_templates = false;                        // any `pub template` of the program
    std::vector<std::vector<std::string>> trait_sets;  // canonical trait ids, one set per entity kind
};

// Null unless the function, by canonical id, creates entities.
[[nodiscard]] const NativeCreation* native_creation(std::string_view function);
// Canonical ids of every trait a stdlib native function may give a new entity.
[[nodiscard]] std::set<std::string> native_created_traits();

// How many entities can carry every required trait: 1 when one of them is
// `single`, else the count when only named entities can; nullopt when a
// template can, or when `facts` were not derived.
[[nodiscard]] std::optional<std::size_t> named_bound(const ReachabilityFacts& facts,
                                                     std::span<const SymbolId> required_traits);
[[nodiscard]] std::optional<std::size_t> named_bound(const ReachabilityFacts& facts, const RelationBinding& binding);

struct ReachabilityOptions {
    // Past this many abstract entities, the trait whose release merges the most entities of one origin
    // is made free in that origin.
    std::size_t widening_bound = 4096;
    // Traits free from the start, as an earlier run's `widened_traits` name them.
    std::vector<WidenedTrait> initially_free;
};

// The trait sets derive_archetype_reachability finds, with no reports and
// nothing stored. Scheduling uses it, since it runs before the whole-program passes.
[[nodiscard]] ReachabilityFacts reachable_trait_sets(const DecoratedProgram& program,
                                                     const ReachabilityOptions& options = {});

// One run of derive_archetype_reachability, split so the schedule can use its
// facts before the reports, which read the schedule's edges. `program` must
// outlive it and keep its handlers unchanged until finish().
class ArchetypeReachability {
public:
    explicit ArchetypeReachability(DecoratedProgram& program, const ReachabilityOptions& options = {});
    ArchetypeReachability(ArchetypeReachability&&) noexcept;
    ArchetypeReachability& operator=(ArchetypeReachability&&) noexcept;
    ArchetypeReachability(const ArchetypeReachability&)            = delete;
    ArchetypeReachability& operator=(const ArchetypeReachability&) = delete;
    ~ArchetypeReachability();

    [[nodiscard]] const ReachabilityFacts& facts() const;
    // Reports declarations that can never act, moves the facts into the
    // program and derives its hierarchy.
    void finish(ErrorReporter& errors);

private:
    struct State;
    std::unique_ptr<State> state_;
};

// Computes which trait sets entities of the whole program can carry, stores
// them in `program.reachability`, and reports declarations that can never act.
// Then derives `program.hierarchy` from the reachable handlers.
void derive_archetype_reachability(DecoratedProgram& program,
                                   ErrorReporter& errors,
                                   const ReachabilityOptions& options = {});

}  // namespace cactus
