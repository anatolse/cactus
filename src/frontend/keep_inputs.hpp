#pragma once

#include "frontend/semantic_analyzer.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cactus {

// What a keep rule's rows depend on. A run whose inputs did not change since
// the rule's last run gives the same rows, so the backend may skip it.
struct KeepInputs {
    // Traits whose membership or fields it reads; a change of membership changes every field.
    std::vector<SymbolId> traits;
    // `var` fields it reads; `let` fields change only with membership.
    std::vector<TraitFieldRef> fields;
    // Stored relations whose rows or values it reads, derived relations replaced by their sources.
    std::vector<SymbolId> relations;

    friend bool operator==(const KeepInputs&, const KeepInputs&) = default;
};

using TraitLookup    = std::function<const ResolvedTrait*(const SymbolId&)>;
using RelationLookup = std::function<const ResolvedRelation*(const SymbolId&)>;

// Every list is sorted by canonical id and holds no duplicates.
[[nodiscard]] KeepInputs keep_inputs(const HandlerContract& contract,
                                     const TraitLookup& find_trait,
                                     const RelationLookup& find_relation);

// The `var` fields `contract` writes.
[[nodiscard]] std::vector<TraitFieldRef> written_fields(const HandlerContract& contract, const TraitLookup& find_trait);

// Orders and identifies a field input: canonical trait id, field name.
[[nodiscard]] std::pair<std::string, std::string> keep_field_key(const TraitFieldRef& ref);

// `Trait.field` for a message, or `Trait` without a field.
[[nodiscard]] std::string field_spelling(const SymbolId& trait, const std::optional<std::string>& field);

// How a backend may evaluate a keep rule; either level skips a run whose inputs did not change.
// Delta: rows read only their own bindings, and the pair plan can look up from both ends,
// so a run evaluates only the rows of changed entities. Full: any input change evaluates every row.
enum class KeepLevel : std::uint8_t { Delta, Full };

struct KeepEvaluation {
    KeepLevel level = KeepLevel::Delta;
    std::string reason;  // full only: the first construct that forces it
    SourceLocation location;
};

// Every rule of the program's AST by its resolved identity; empty without an AST.
[[nodiscard]] std::unordered_map<SymbolId, const RuleNode*> rules_by_id(const ProgramNode* ast);

[[nodiscard]] KeepEvaluation classify_keep(const RuleNode& rule,
                                           const HandlerContract& contract,
                                           const RelationLookup& find_relation);

// How a backend may evaluate a handler that a frame phase activates.
// Delta: it runs only for the entities whose inputs changed since its last run.
// Full: it runs whole when any input changed, and not at all otherwise.
// EveryActivation: it runs whole on every activation.
enum class HandlerLevel : std::uint8_t { Delta, Full, EveryActivation };

struct HandlerEvaluation {
    HandlerLevel level = HandlerLevel::Delta;
    std::string reason;  // full and every activation: the first construct that forces it
    SourceLocation location;
    std::optional<std::size_t> written_binding;  // a pair pass: the one binding whose fields it writes
};

using FuncLookup = std::function<const ResolvedFunc*(const SymbolId&)>;

// What classifying a phase handler looks up in its program.
struct HandlerLookups {
    RelationLookup find_relation;
    FuncLookup find_func;
    // Traits user extern rules write without reporting the change, by canonical id: the first such rule.
    std::map<std::string, std::string> external_writers;
};

[[nodiscard]] std::map<std::string, std::string> external_writers(const ExecutionGraph& graph);

// The lookups over `program`, which must outlive them.
[[nodiscard]] HandlerLookups handler_lookups(const DecoratedProgram& program, RelationLookup find_relation);

// Nullopt unless a frame phase activates `handler` of `rule`, `rule` keeps nothing, and the handler assigns a field.
[[nodiscard]] std::optional<HandlerEvaluation> classify_phase_handler(const RuleNode& rule,
                                                                      const EventHandlerNode& handler,
                                                                      const HandlerContract& contract,
                                                                      const HandlerLookups& lookups);

// A stored relation a delta unit tests with an end bound to its row, and which ends its tests bind.
struct RelationEnds {
    SymbolId relation;
    bool from = false;
    bool to   = false;
};

// The relations a keep rule's tests read through its row's bindings, by canonical id.
[[nodiscard]] std::vector<RelationEnds> keep_relation_ends(const RuleNode& rule,
                                                           const HandlerContract& contract,
                                                           const RelationLookup& find_relation);

// An end of a pair keep's element: the entity of an entity binding, or an end of a row binding's row.
struct KeepElementEnd {
    std::size_t binding = 0;
    std::optional<RelationEndpoint> end;

    friend auto operator<=>(const KeepElementEnd&, const KeepElementEnd&) = default;
};

// A `where:` conjunct that links the two bindings: `R(from, to)` of a stored or kept relation, or `from == to`.
struct KeepJoinLink {
    std::optional<SymbolId> relation;
    KeepElementEnd from;
    KeepElementEnd to;
};

// A test of a stored or kept relation with at least one end bound to an element.
struct KeepTestEnds {
    SymbolId relation;
    std::optional<KeepElementEnd> from;
    std::optional<KeepElementEnd> to;
};

// How a pair keep evaluated by changes finds the partners of an element through relations:
// one link per `or` branch of `where:`, or one link of its `and` parts; and the tests whose
// row changes reach an element. Sorted tests, each once.
struct KeepJoinPlan {
    std::vector<KeepJoinLink> branches;
    std::vector<KeepTestEnds> tests;
};

// Set for a pair keep that relation rows bind or that relations join, unless an equality join of
// entities plans it; the backend evaluates it by changes through these links.
[[nodiscard]] std::optional<KeepJoinPlan> keep_join_plan(const RuleNode& rule,
                                                         const HandlerContract& contract,
                                                         const RelationLookup& find_relation);

// The same for a phase handler.
[[nodiscard]] std::vector<RelationEnds> handler_relation_ends(const RuleNode& rule,
                                                              const EventHandlerNode& handler,
                                                              const HandlerContract& contract,
                                                              const RelationLookup& find_relation);

// The same for a graph handler and its rule; nullopt for an extern handler or a missing rule.
[[nodiscard]] std::optional<HandlerEvaluation> classify_phase_handler(const HandlerNode& handler,
                                                                      const RuleNode* rule,
                                                                      const HandlerLookups& lookups);

// A trait of `program` by canonical id or, in a program without module metadata, by its name.
[[nodiscard]] const ResolvedTrait* find_program_trait(const DecoratedProgram& program, const std::string& name);

// A function of `program` by its identity.
[[nodiscard]] const ResolvedFunc* find_program_func(const DecoratedProgram& program, const SymbolId& symbol);

// The handler of `rule` that `trigger` activates, if any.
[[nodiscard]] const EventHandlerNode* rule_handler(const RuleNode& rule, const ResolvedHandlerTrigger& trigger);

}  // namespace cactus
