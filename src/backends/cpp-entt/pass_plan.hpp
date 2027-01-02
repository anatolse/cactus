#pragma once

#include "frontend/semantic_analyzer.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace cactus {

// How the cpp-entt backend runs one handler's pass, chosen from the analysis facts
// before any code is printed. The AST stays the source of expressions; a plan holds
// only the backend's choices.

// Where a pass's rows come from.
enum class PassRows : std::uint8_t {
    Selectionless,   // one run, no rows
    Lifecycle,       // the trigger's entity only
    View,            // the domain's view, in storage order
    CreationView,    // the domain's view, sorted into creation order
    StorageWalk,     // one storage kept in creation order, the other traits tested per row
    Maintained,      // the rows a fixed-end relation test admits, held in creation order from run to run
    Sorted,          // the domain's view, sorted by `order by:`
    SortedSnapshot,  // the sorted rows copied first, so the pass's projections cannot change them
    Fused,           // the sources of the fused projections the pass reads
    EntityScan,      // every entity
    PairSnapshots,   // both pair bindings snapshotted, then joined
    RelationRows,    // a relation's rows, with at most one entity binding
    JoinedRows,      // two relation-row bindings joined by their ends
    Cells,           // a dimensioned trait's cells, per carrier
    TreeWalk,        // the targets of one step of a walk along `Parent`, handed in by the walk
};

// How a pair pass finds its tuples.
enum class JoinMethod : std::uint8_t {
    None,          // not a pair pass
    NestedLoop,    // every tuple of the two snapshots
    Sap,           // sweep and prune over both bindings' bounds
    StaticStore,   // a spatial index whose static members live in a static store
    DenseIndex,    // an equality index addressed directly
    HashedIndex,   // an equality index whose key is hashed
    Identity,      // the key names the member itself
    RelationRows,  // a relation's rows from each left entity
    Union,         // the union of identity and relation-row branches
    GridRegion,    // a dense index visited over each left entity's region
    RowScan,       // a relation's rows, tested against every entity
    RowEndLookup,  // a relation's rows, looked up by an end
    PrefixFold,    // one walk per key over the older or newer members, shared by its items
    SiblingFold,   // a PrefixFold whose members are the children of each item's parent
    RowJoin,       // two relations' rows, looked up through each other's ends
    Children,      // the children of each entity of the other binding
};

enum class PassOrder : std::uint8_t { Free, Creation, Sorted };

// What a pass runs for.
enum class PassSink : std::uint8_t { Body, Keep, KeepRelation, Reduce };

// A spatial pass keeps one binding in a SpatialBindingIndex3D across passes; each entity of
// the other binding looks up the members its bounds overlap, oldest first.
struct SpatialIndexPlan {
    std::size_t indexed               = 0;  // the binding kept in the index
    const SpatialShape* indexed_shape = nullptr;
    const SpatialShape* query_shape   = nullptr;
    std::vector<SymbolId> watched;   // traits whose construction or destruction can change a member
    std::vector<SymbolId> required;  // traits every member carries
    TraitWriters writers;            // who may move a member after construction
};

struct EqualityKeyPart {
    const ExprNode* member     = nullptr;
    const EqualityJoinKey* key = nullptr;
};

// One query expression per key part.
using EqualityLookup = std::vector<const ExprNode*>;

// A dense index's key: the parts addressed within a block, in key order, and what names
// each member's block: an entity part, or the container field the ranged parts read through.
// Neither means one block for every member.
struct DenseKeyShape {
    std::vector<std::size_t> values;
    std::optional<std::size_t> block_part;
    const EqualityJoinKey* ranged = nullptr;
};

// An equality pass keeps the `indexed` binding's members by key; each entity of the other
// binding visits exactly the members with its key, oldest first.
struct EqualityIndexPlan {
    std::size_t indexed = 0;
    std::vector<EqualityKeyPart> parts;
    std::vector<EqualityLookup> lookups;  // one per branch, or one without branches
    std::optional<std::size_t> identity;  // the part naming the member itself
    std::optional<DenseKeyShape> dense;
};

// A top-level `where:` conjunct `R(n, self)` or `R(self, n)`, `n` a named entity: the
// rows of a Maintained pass are exactly the domain entities it admits.
struct HeldConjunct {
    std::size_t predicate          = 0;
    ExprPath path;                         // within the predicate
    const RelationTestExpr* test   = nullptr;
    const ExprNode* fixed          = nullptr;  // n
    bool fixed_from                = true;     // n is the `from` end
};

struct PassPlan {
    PassRows rows   = PassRows::Selectionless;
    JoinMethod join = JoinMethod::None;
    PassOrder order = PassOrder::Free;
    bool limited    = false;
    PassSink sink   = PassSink::Body;
    std::optional<SpatialIndexPlan> spatial;    // join StaticStore
    std::optional<EqualityIndexPlan> equality;  // join DenseIndex, HashedIndex, Identity, SiblingFold or keyed PrefixFold
    const PairPlan* pair_plan  = nullptr;       // join RelationRows or Union
    const GridRegionPlan* grid = nullptr;       // join GridRegion; a recipient's partners too
    std::optional<SymbolId> walked;             // rows StorageWalk: the walked trait
    std::vector<const FusionPlan*> fused;       // the fused projections the rows compute
    std::optional<HeldConjunct> held;           // rows Maintained
};

// Advice the plan gives the author: a choice they could improve by stating a fact.
struct PassAdvice {
    SourceLocation location;
    std::string message;
};

// The plan of `handler` of `rule`. Throws CodegenError naming the rule when the facts ask
// for a combination the backend cannot print.
[[nodiscard]] PassPlan plan_pass(const RuleNode& rule,
                                 const EventHandlerNode& handler,
                                 const HandlerContract* contract,
                                 const DecoratedProgram& program);

// The rows of a drawing rule's domain: a storage walk, fused projections, or its view.
[[nodiscard]] PassPlan plan_drawn_rows(const RuleNode& rule, const DecoratedProgram& program);

// Advice for `plan`: each hashed key part a declared range would let the index address densely.
[[nodiscard]] std::vector<PassAdvice> pass_advice(const RuleNode& rule, const PassPlan& plan);

// The method text the reports print: the join method of a pair pass, else how its rows are found.
[[nodiscard]] std::string method_text(const PassPlan& plan);

}  // namespace cactus
