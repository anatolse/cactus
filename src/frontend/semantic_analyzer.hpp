#pragma once

#include "common/error_reporter.hpp"
#include "common/persistence_metadata.hpp"
#include "common/string_pool.hpp"
#include "common/types.hpp"
#include "frontend/ast.hpp"
#include "frontend/symbol_identity.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cactus {

struct StageTranslationLookups;

// Marks a handler local in a set of shadowed names; no source name contains a space.
[[nodiscard]] inline std::string local_shadow_key(const std::string& name) {
    return "local " + name;
}

// ── Decorated AST (resolved output of the semantic analyzer) ───────────────

// Resolved binding for a declared phase field's initializer (e.g. `dt: float = frame.dt`).
// Records where codegen should read the value from at runtime, without re-resolving
// the original member-chain expression.
struct PhaseFieldSource {
    enum class Kind : std::uint8_t { RootEvent, UpstreamPhase };
    Kind kind = Kind::RootEvent;
    SymbolId source;     // the runtime root event or upstream phase this field reads from
    std::string member;  // field name on that source
};

// A ranged `let int` field's half-open bounds and the container traits they read.
struct ResolvedFieldRange {
    std::shared_ptr<const ExprNode> lo;
    std::shared_ptr<const ExprNode> hi;
    std::vector<SymbolId> containers;  // first-read order, no duplicates
};

// One side of a clamped field: a `let` field of the same trait, or a constant expression.
struct ResolvedClampBound {
    std::shared_ptr<const ExprNode> expr;
    std::string let_field;  // set when the bound reads a `let` field of the same trait
};

// `clamped(min = a, max = b)` on a `var` field; a missing side is the type's own limit.
struct ResolvedFieldClamp {
    std::optional<ResolvedClampBound> min;
    std::optional<ResolvedClampBound> max;
};

struct ResolvedField {
    std::string name;
    TypeInfo type;
    bool is_let             = false;
    bool is_var             = false;
    bool is_persist         = false;
    bool is_pub             = false;
    bool has_default        = false;
    bool is_synthesized     = false;
    bool is_completion_only = false;
    bool is_cell            = false;  // a `var` field of a dimensioned trait: one value per cell
    std::optional<PhaseFieldSource> source_binding;
    std::optional<ResolvedFieldRange> range;
    std::optional<ResolvedFieldClamp> clamp;
};

[[nodiscard]] inline const ResolvedField* find_field(const std::vector<ResolvedField>& fields, std::string_view name) {
    const auto found = std::ranges::find(fields, name, &ResolvedField::name);
    return found == fields.end() ? nullptr : &*found;
}

// Canonical identity mixin — present on all module-scope resolved declarations.
struct CanonicalIdentity {
    std::string module_name;   // declaring module path
    std::string canonical_id;  // "<module_name>.<local_name>"
    std::optional<SymbolId> symbol_id;
};

struct FieldAccess {
    bool all = false;
    std::set<std::string> fields;  // ignored when `all`

    [[nodiscard]] bool covers(const std::string& field) const {
        return all || fields.contains(field);
    }

    friend bool operator==(const FieldAccess&, const FieldAccess&) = default;
};

struct ResolvedParam {
    std::string name;
    TypeInfo type;
    FieldAccess reads;  // a trait parameter: the fields the func may read through it
};

struct ResolvedFunc : CanonicalIdentity {
    std::string name;
    bool is_pub    = false;
    bool is_extern = false;
    bool is_stdlib = false;
    // nullopt means an extern binding has no known summary and must be treated
    // conservatively as `external`; an empty set is an explicitly pure binding.
    std::optional<std::unordered_set<std::string>> effect_summary;
    std::vector<ResolvedParam> params;
    std::optional<TypeInfo> return_type;
    // A stage handler may call it (a non-extern func); otherwise `stage_blocker` says why not.
    bool stage_translatable = false;
    std::string stage_blocker;
    // The fragment-only extern it calls, directly or through funcs; empty when none.
    std::string fragment_only_call;
};

inline bool has_reference_params(const ResolvedFunc& func) {
    return std::ranges::any_of(func.params, [](const ResolvedParam& param) { return is_reference_type(param.type); });
}

// The link a lost marker stands for: field `field` of trait or variant `holder`.
struct LostLink {
    SymbolId holder;
    std::string field;

    friend bool operator==(const LostLink&, const LostLink&) = default;
};

// A required link field (`let target: Unit`) and the marker its holder carries while the link is lost.
struct LinkField {
    SymbolId holder;
    std::string field;
    SymbolId target;
    SymbolId marker;
};

// The internal marker trait a holder carries from the commit position that loses
// its link `holder.field` until a resolving command applies; `on lost` is its `on added`.
[[nodiscard]] inline SymbolId lost_marker_symbol(const SymbolId& holder, const std::string& field) {
    std::string name = holder.local_name;
    std::ranges::replace(name, '.', '_');
    return make_symbol_id(SymbolKind::Trait, holder.module.name, name + "_" + field + "_lost");
}

// A deep copy of an expression with its semantic annotations.
std::unique_ptr<ExprNode> clone_expression(const ExprNode& expr);

// `dim name: type` in a trait body; `range` is set on an `int` dimension.
struct ResolvedDimension {
    std::string name;
    TypeInfo type;
    std::optional<ResolvedFieldRange> range;
};

struct ResolvedTrait : CanonicalIdentity {
    std::string name;
    std::vector<ResolvedField> fields;
    std::vector<ResolvedDimension> dimensions;
    bool is_pub    = false;
    bool is_stdlib = false;
    bool is_single = false;
    std::optional<std::string> kept_by;  // the rule whose keep clause owns this trait
    std::optional<SymbolId> state;       // set on a state's variant traits and its slot
    std::optional<LostLink> lost_link;   // set on a link's lost marker

    [[nodiscard]] bool is_state_slot() const {
        return state.has_value() && state->local_name == name;
    }
    [[nodiscard]] bool is_dimensioned() const {
        return !dimensions.empty();
    }
    // A `var` field of a dimensioned trait holds one value per cell.
    [[nodiscard]] bool is_cell_field(const ResolvedField& field) const {
        return is_dimensioned() && field.is_var;
    }
    [[nodiscard]] const ResolvedField* find_cell_field(const std::string& field) const {
        const auto found = std::ranges::find(fields, field, &ResolvedField::name);
        return found != fields.end() && is_cell_field(*found) ? &*found : nullptr;
    }
    [[nodiscard]] const ResolvedDimension* find_dimension(const std::string& dimension) const {
        const auto found = std::ranges::find(dimensions, dimension, &ResolvedDimension::name);
        return found == dimensions.end() ? nullptr : &*found;
    }
    // Every dimension is an enum: a closed, small set of cells by declaration.
    [[nodiscard]] bool has_only_enum_dimensions() const {
        return std::ranges::all_of(dimensions, [](const ResolvedDimension& d) { return d.type.kind == TypeKind::Enum; });
    }
};

struct ResolvedRelationEnd {
    SymbolId trait;
    bool one = false;

    friend bool operator==(const ResolvedRelationEnd&, const ResolvedRelationEnd&) = default;
};

struct ResolvedDerivation {
    DerivationKind kind = DerivationKind::Closure;
    SymbolId source;
    std::optional<std::string> cost_field;

    friend bool operator==(const ResolvedDerivation&, const ResolvedDerivation&) = default;
};

struct ResolvedRelation : CanonicalIdentity {
    std::string name;
    bool is_pub = false;
    ResolvedRelationEnd from;
    ResolvedRelationEnd to;
    std::vector<ResolvedField> fields;
    std::optional<std::string> kept_by;  // the rule whose keep clause owns this relation
    std::optional<ResolvedDerivation> derivation;

    // `closure` and `shortest` rows are computed per fixed end, never listed whole.
    [[nodiscard]] bool derived_by_key() const {
        return derivation.has_value() && derivation->kind != DerivationKind::Components;
    }

    [[nodiscard]] const ResolvedField* find_field(const std::string& field) const {
        return cactus::find_field(fields, field);
    }
};

struct ResolvedStateVariant {
    std::string name;
    bool is_final = false;
    std::vector<StateExit> exits;
    SourceLocation location;
};

struct ResolvedState : CanonicalIdentity {
    std::string name;
    bool is_pub = false;
    std::vector<ResolvedStateVariant> variants;

    // A state with arrows allows only the transitions they declare.
    [[nodiscard]] bool has_arrows() const {
        return std::ranges::any_of(variants, [](const ResolvedStateVariant& variant) { return !variant.exits.empty(); });
    }

    [[nodiscard]] std::optional<std::size_t> variant_index(const std::string& variant) const {
        for (std::size_t index = 0; index < variants.size(); ++index) {
            if (variants[index].name == variant) {
                return index;
            }
        }
        return std::nullopt;
    }
};

struct ResolvedStruct : CanonicalIdentity {
    std::string name;
    std::vector<ResolvedField> fields;
};

struct ResolvedConst : CanonicalIdentity {
    std::string name;
    TypeInfo type;
    bool glsl_portable = false;  // a stage handler may inline it
};

struct ResolvedEnum : CanonicalIdentity {
    std::string name;
    std::vector<std::string> variants;
};

struct ResolvedEvent : CanonicalIdentity {
    std::string name;
    std::vector<ResolvedField> fields;
    bool is_pub      = false;
    bool is_external = false;
};

// The `rate:` source of a periodic phase: one `float` field of a named entity's trait.
struct PhaseRate {
    SymbolId entity;
    SymbolId trait;
    std::string field;

    friend bool operator==(const PhaseRate&, const PhaseRate&) = default;
};

struct ResolvedPhase : CanonicalIdentity {
    std::string name;
    std::vector<ResolvedField> fields;
    std::vector<ResolvedHandlerTrigger> from_sources;
    std::vector<ResolvedHandlerTrigger> after_phases;
    std::vector<SymbolId> upstream_phases;
    std::optional<SymbolId> runtime_root;
    std::optional<double> every_seconds;
    std::optional<std::int64_t> every_units;  // the period as a duration
    std::optional<std::int64_t> max_repetitions;
    std::optional<PhaseRate> rate;
    bool is_pub    = false;
    bool has_every = false;
    bool has_max   = false;
};

/// Codegen-facing source module view. The AST remains the parsed syntax tree,
/// but semantic analysis mutates its module-scope reference sites with resolved
/// SymbolIds. Linkers preserve these per-module views instead of fabricating a
/// combined raw AST.
struct ResolvedSourceModule {
    std::string module_name;
    ProgramNode* ast = nullptr;  // non-owning; owned by the CLI/test pipeline
};

struct RuleDependency {
    std::string rule_name;
    std::optional<SymbolId> rule_id;  // resolved rule identity
    std::unordered_set<std::string> reads;
    std::unordered_set<std::string> writes;
    std::unordered_set<std::string> emits;
    std::vector<std::string> after_rules;           // explicit ordering: this rule runs after these (source)
    std::vector<SymbolId> resolved_after_rule_ids;  // resolved after: rule identities
};

// Which fields of one trait a contract touches.
// Serialized by numeric value: append new kinds, never reorder.
enum class EntityTargetKind : std::uint8_t { Self, PairBinding, Named, Spawned, Unknown };

// Which entity a structural command or projection acts on.
struct EntityTarget {
    EntityTargetKind kind = EntityTargetKind::Unknown;
    std::size_t binding_index = 0;   // PairBinding
    std::optional<SymbolId> symbol;  // Named: the entity; Spawned: the template

    friend bool operator==(const EntityTarget&, const EntityTarget&) = default;
};

// A variant an `add` of a state variant can move its entity out of, and the first `add` that can.
struct TransitionSource {
    std::string variant;
    SourceLocation location;

    friend bool operator==(const TransitionSource&, const TransitionSource&) = default;
};

// The ends of an added row that carry the relation's end trait whenever the handler runs.
struct SureEnds {
    bool from = false;
    bool to   = false;

    friend bool operator==(const SureEnds&, const SureEnds&) = default;
};

struct InferredHandlerCommand {
    HandlerCommandKind kind = HandlerCommandKind::Destroy;
    std::optional<SymbolId> target;
    std::optional<FieldAccess> patched;  // Add and Set: the fields it assigns (none for a marker trait)
    std::vector<EntityTarget> entities;  // every entity class it acts on; empty for Spawn
    std::vector<TransitionSource> sources;  // Add of a state variant: possible sources, in declaration order
    std::vector<SourceLocation> sites;      // Spawn: every `spawn` of the template, in source order
    bool attaches = false;                  // Spawn: some `spawn` block names the hierarchy parent trait
    SureEnds sure_ends;                     // Add of relation rows

    friend bool operator==(const InferredHandlerCommand&, const InferredHandlerCommand&) = default;
};

// The `project` blocks of one trait: the entity classes they target and the fields they name.
struct InferredProjection {
    SymbolId trait;
    std::vector<EntityTarget> entities;
    FieldAccess fields;

    friend bool operator==(const InferredProjection&, const InferredProjection&) = default;
};

/// Canonical identity of one executable handler. A handler is identified by
/// its owning rule and resolved trigger rather than by source spelling.
struct HandlerIdentity {
    SymbolId rule;
    ResolvedHandlerTrigger trigger;

    [[nodiscard]] std::string canonical_id() const {
        return make_canonical_id(rule) + "/on " + trigger.source_spelling();
    }

    friend bool operator==(const HandlerIdentity&, const HandlerIdentity&) = default;
};

struct HandlerIdentityHash {
    [[nodiscard]] std::size_t operator()(const HandlerIdentity& handler) const noexcept {
        std::size_t seed = SymbolIdHash{}(handler.rule);
        seed ^= SymbolIdHash{}(handler.trigger.symbol) + 0x9E3779B9U + (seed << 6U) + (seed >> 2U);
        seed ^= std::hash<std::uint8_t>{}(static_cast<std::uint8_t>(handler.trigger.kind)) + 0x9E3779B9U +
                (seed << 6U) + (seed >> 2U);
        return seed;
    }
};

/// Stable source/link order. ProgramLinker assigns module_index while the
/// frontend records declaration and handler indices from source order.
struct DeclarationOrder {
    std::uint64_t module_index      = 0;
    std::uint64_t declaration_index = 0;
    std::uint64_t handler_index     = 0;

    friend bool operator==(const DeclarationOrder&, const DeclarationOrder&) = default;
};

// ── Pair relations (dsl-pair-relations) ─────────────────────────────────────

// Serialized by numeric value: append new kinds, never reorder. Rows runs over
// relation rows (`each: R as r`).
enum class HandlerDomainKind : std::uint8_t { Selectionless, Unary, Pair, Rows };

// `Creation` when permuting a pass's rows can change its result, so it must
// visit them in creation order; `Free` leaves the order to the backend.
// SelfCommands: only self `add`/`remove` observe the order; the linked program resolves it to Free or Creation.
enum class IterationOrder : std::uint8_t { Free, Creation, SelfCommands };

// One named, ordered binding within a pair handler's relation, carrying the
// canonical identities of the traits it requires.
struct RelationBinding {
    std::string name;
    std::vector<SymbolId> required_traits;
    std::vector<SymbolId> excluded_traits;
    std::optional<SymbolId> relation;  // a row binding's relation; it requires no traits

    friend bool operator==(const RelationBinding&, const RelationBinding&) = default;
};

// A single trait read qualified by which pair binding it was read through
// (e.g. `body.Collider` vs `wall.Collider` both read canonical Collider, but
// remain distinguishable for future relation-aware scheduling).
struct BoundTraitAccess {
    std::size_t binding_index = 0;
    SymbolId trait;

    friend bool operator==(const BoundTraitAccess&, const BoundTraitAccess&) = default;
};

// ── Collider queries (std.physics.volume) ───────────────────────────────────

inline constexpr std::string_view kPhysicsVolumeModule   = "std.physics.volume";
inline constexpr std::string_view kTransformVolumeModule = "std.transform.volume";
inline constexpr std::string_view kSweepHitCanonical     = "std.physics.volume.SweepHit";
inline constexpr std::array<std::string_view, 3> kColliderShapeTraits{"BoxCollider", "SphereCollider", "CapsuleCollider"};

enum class ColliderQueryKind : std::uint8_t { Sweep, Touching, PushOut };

// `std.physics.volume.sweep`, `touching` or `push_out`, by canonical identity.
[[nodiscard]] std::optional<ColliderQueryKind> collider_query_kind(const CallExpr& call);
[[nodiscard]] std::string_view collider_query_name(ColliderQueryKind kind);
// The argument positions naming the two colliders, subject first.
[[nodiscard]] std::array<std::size_t, 2> collider_query_entity_args(ColliderQueryKind kind);
[[nodiscard]] bool is_sweep_hit_type(const TypeInfo& type);
// The collider shape trait `trait` names, if it names one.
[[nodiscard]] std::optional<std::string_view> collider_shape_trait(const std::optional<SymbolId>& trait);
// Every collider shape trait, by canonical identity.
[[nodiscard]] std::vector<SymbolId> collider_shape_traits();

// ── Spatial join recognition (spatial-broadphase-runtime, dsl-where-clause) ──

enum class SpatialJoinDimension : std::uint8_t { Flat2D, Volume3D };

// Collider shapes come from the entity's own collider; a SweptCollider also
// covers its motion over the sweep's delta. A RaySegment is an origin, a
// direction and a length; an AlignedBox an unrotated centre and size.
// Serialized by numeric value: append new kinds, never reorder.
enum class SpatialShapeKind : std::uint8_t { Sphere, Box, Collider, SweptCollider, RaySegment, AlignedBox };

// Where the recognized query sits: a `where:` predicate or a `reduce:` aggregate.
enum class SpatialJoinSource : std::uint8_t { Where, Reduce };

// One pair binding's shape in a recognized overlap predicate. `slots` locate
// its arguments in the matched predicate: a sphere has center and radius, a
// box has center, size and rotation, a swept collider has its delta, and a
// collider has none. Each slot reads only this binding.
struct SpatialShape {
    std::size_t binding_index = 0;
    SpatialShapeKind kind     = SpatialShapeKind::Sphere;
    std::vector<ExprPath> slots;

    friend bool operator==(const SpatialShape&, const SpatialShape&) = default;
};

// Set when a pair rule has a broad-phase-eligible overlap predicate in
// `where:` or a sole `first_hit` sweep in `reduce:`. `left` and `right` are
// the query's two shapes in argument order; `binding_index` says which pair
// binding each reads.
struct SpatialJoinPlan {
    SpatialJoinDimension dimension = SpatialJoinDimension::Flat2D;
    SpatialShape left;
    SpatialShape right;
    // Index in `where_clause->predicates`, or in `reduce->reducers` whose
    // input is the matched sweep call.
    std::size_t matched_predicate_index = 0;
    SpatialJoinSource source             = SpatialJoinSource::Where;

    friend bool operator==(const SpatialJoinPlan&, const SpatialJoinPlan&) = default;
};

// The values an equality key part can take. A backend picks how to address the
// key from it. Serialized by numeric value: append new domains, never reorder.
enum class KeyDomain : std::uint8_t {
    Unbounded,          // an int whose range neither constants nor one container fix
    Finite,             // an enum or bool, or an int ranged by constants
    Entity,             // an entity_id field, or the member itself
    RangedByContainer,  // an int ranged by fields read through the `container` field
};

// One key of an equality join, as paths from `where_clause->predicates[predicate_index]`:
// `member` is the looked-up `binding` itself or one of its `let` fields of a type
// compared by value, and `query` reads nothing of that binding. A field key names
// its trait and field.
struct EqualityJoinKey {
    std::size_t predicate_index = 0;
    std::size_t binding         = 1;
    ExprPath member;
    ExprPath query;
    KeyDomain domain = KeyDomain::Entity;
    std::optional<SymbolId> trait;
    std::string field;
    std::string container;

    friend bool operator==(const EqualityJoinKey&, const EqualityJoinKey&) = default;
};

// Set when a pair rule equates, inside the `and` chains of its `where:`
// predicates, values a binding's members never change with values of the other
// binding. `lookup_sides` are the bindings a backend may look up that way and
// still keep the pass's order: the one `reduce per` does not group by, else the
// right binding. Every key must hold for a row. `branches` come from one `or` of
// `and` chains: a row matches `keys` plus any one branch. Every branch keys the
// same fields, in the first branch's order, and none a field of `keys`.
struct EqualityJoinPlan {
    std::vector<std::size_t> lookup_sides;
    std::vector<EqualityJoinKey> keys;
    std::vector<std::vector<EqualityJoinKey>> branches;

    friend bool operator==(const EqualityJoinPlan&, const EqualityJoinPlan&) = default;
};

// Set when a rule declares `reduce:`: the handler runs once per group of the
// pair binding at `group_binding`, or once in total when that is unset.
struct ReductionPlan {
    std::optional<std::size_t> group_binding;
    std::vector<ReducerKind> reducers;

    friend bool operator==(const ReductionPlan&, const ReductionPlan&) = default;
};

// Set when a `reduce per item` rule calls `older` in its `where:`. With no `blocker`, one walk
// over the other binding's members, in creation order, answers every item of a key.
struct PrefixFold {
    SourceLocation older;
    bool newest_first = false;  // the call is `older(item, other)`
    std::string blocker;        // what keeps the ordinary pass
    SourceLocation blocker_location;

    friend bool operator==(const PrefixFold&, const PrefixFold&) = default;
};

// From the target of a pair rule's projections to its other binding, as `where:` joins them.
// Serialized by numeric value: append new kinds, never reorder.
enum class TreeStep : std::uint8_t { None, Parent, Child };

struct TreeRead {
    SymbolId trait;
    std::optional<std::size_t> binding;  // none for a read through no binding
    SourceLocation location;
    bool kept = false;  // the target requires the trait, and the rule projects it only there

    friend bool operator==(const TreeRead&, const TreeRead&) = default;
};

struct WalkBlocker {
    std::string reason;
    SourceLocation location;

    friend bool operator==(const WalkBlocker&, const WalkBlocker&) = default;
};

// How a pair rule that projects reads traits. The scheduler makes a tree walk of rules that read
// each other's projections one `Parent` step away.
struct TreeAccess {
    std::optional<std::size_t> target;
    TreeStep step = TreeStep::None;
    SourceLocation join;                // the operand that equates `Parent.parent`
    std::vector<TreeRead> reads;        // one per trait and binding
    std::vector<WalkBlocker> blockers;  // what a rule of a walk cannot have

    friend bool operator==(const TreeAccess&, const TreeAccess&) = default;
};

// Which bindings of a pair or row domain show their order in the rule's result.
struct BindingOrder {
    std::array<bool, 2> seen{};
    std::array<bool, 2> by_commands{};  // only through trait changes; resolved on the linked program
    std::array<bool, 2> kept_rows{};    // through the order of the relation rows the rule keeps

    friend bool operator==(const BindingOrder&, const BindingOrder&) = default;
};

// The earliest point of a pass at which a clause expression's value is fixed.
// Serialized by numeric value: append new stages, never reorder.
enum class ClauseStage : std::uint8_t { Row, Activation, BindingLeft, BindingRight };

// One stage per `where:` predicate, `order by:` key and reducer, indexed like
// the rule's clauses. A missing entry is row stage.
struct RuleStaging {
    std::vector<ClauseStage> where;
    std::vector<ClauseStage> order_by;
    std::vector<ClauseStage> reducers;

    friend bool operator==(const RuleStaging&, const RuleStaging&) = default;
};

[[nodiscard]] inline ClauseStage stage_at(const std::vector<ClauseStage>& stages, std::size_t index) {
    return index < stages.size() ? stages[index] : ClauseStage::Row;
}

// Serialized by numeric value: append new kinds, never reorder.
enum class WriteKind : std::uint8_t { Assign, Accum, Join, General };
enum class JoinOp : std::uint8_t { Max, Min, Or, And };

// How a handler writes one trait field; `op` is Max unless `kind` is Join.
struct FieldWriteKind {
    WriteKind kind = WriteKind::General;
    JoinOp op      = JoinOp::Max;

    friend bool operator==(const FieldWriteKind&, const FieldWriteKind&) = default;
};

[[nodiscard]] bool module_name_is_stdlib(const std::string& module_name);

// Adds `target` to `targets`, which stays sorted and free of duplicates.
void insert_entity_target(std::vector<EntityTarget>& targets, EntityTarget target);

// "Assign", "Accum", "Join max", ... or "General".
[[nodiscard]] std::string write_kind_name(const FieldWriteKind& kind);

// The kind of write one assignment statement makes on its own.
[[nodiscard]] FieldWriteKind assignment_write_kind(const VarAssign& assign);

// Two writes to one field commute: both Accum, or both Join with one operator.
[[nodiscard]] bool writes_commute(const FieldWriteKind& left, const FieldWriteKind& right);

// A handler pass runs only while `entity` is alive and carries `trait`.
struct NamedRequirement {
    SymbolId entity;
    SymbolId trait;

    friend bool operator==(const NamedRequirement&, const NamedRequirement&) = default;
};

// entity -> trait -> accessed fields.
using NamedFieldTable = std::unordered_map<SymbolId, std::unordered_map<SymbolId, FieldAccess>>;

[[nodiscard]] const FieldAccess& all_fields();
// Every field of the trait; all fields when the declaration is unknown.
[[nodiscard]] FieldAccess declared_fields(const ResolvedTrait* declaration);
[[nodiscard]] FieldAccess declared_fields(const ResolvedRelation* relation);
// A trait with no entry in `table` counts as all fields.
[[nodiscard]] const FieldAccess& field_access(const std::unordered_map<SymbolId, FieldAccess>& table, const SymbolId& trait);
[[nodiscard]] std::optional<FieldAccess> overlapping_fields(const FieldAccess& left, const FieldAccess& right);
void merge_field_access(FieldAccess& into, const FieldAccess& from);
// Whether a pass's field writes touch any field a clause expression reads.
[[nodiscard]] bool clause_reads_written(const std::unordered_map<SymbolId, FieldAccess>& reads,
                                        const std::unordered_map<SymbolId, FieldAccess>& writes);

// How a pair pass finds its tuples. Serialized by numeric value: append new kinds, never reorder.
enum class PairPlanKind : std::uint8_t { Product, Spatial, Equality, RelationRows, Union, GridRegion, BoundedProduct };

// A row-stage `R(x, y)` test at `test` in `where_clause->predicates[predicate_index]`
// whose ends are the two entity bindings.
struct RelationRowsPlan {
    std::size_t predicate_index = 0;
    ExprPath test;
    bool left_is_from = true;
};

// One `or` branch of a union: the right binding is a value of the left (`identity`), or a relation test.
struct UnionBranch {
    std::optional<EqualityJoinKey> identity;
    std::optional<RelationRowsPlan> rows;
};

// A ranged `let` int field of the region binding. A box axis keeps `lo` and
// `hi`, either may be null; a disk axis keeps `center`. Bounds read only the
// other binding.
struct GridRegionAxis {
    std::string field;
    KeyDomain domain = KeyDomain::Finite;  // RangedByContainer when its range reads the container
    std::shared_ptr<const ExprNode> lo;
    std::shared_ptr<const ExprNode> hi;
    std::shared_ptr<const ExprNode> center;
};

// Members of `region_binding` whose ranged `trait` fields lie inside the
// bounds: one axis per ranged field, in declaration order. With `radius_sq`,
// the disk axes' squared distances from their centers sum to at most it.
// `container` names the entity field the Ranged axes read their ranges through.
struct GridRegionPlan {
    std::size_t region_binding = 1;
    SymbolId trait;
    std::string container;
    std::vector<GridRegionAxis> axes;
    std::shared_ptr<const ExprNode> radius_sq;
};

// Only named entities can fill `binding`, so it has at most `bound` members.
struct BoundedProductPlan {
    std::size_t binding = 0;
    std::size_t bound   = 0;
};

struct PairPlan {
    PairPlanKind kind = PairPlanKind::Product;
    std::optional<RelationRowsPlan> rows;  // unset for a row binding's end join
    std::vector<UnionBranch> union_branches;
    std::optional<GridRegionPlan> grid;
    std::optional<BoundedProductPlan> bounded;
    SourceLocation location;  // the `pairs:` block
    bool warned = false;      // a more specific warning already covers a product
};

// A call whose cost grows with the entities its filter can match.
struct WorldScan {
    SymbolId callee;
    std::vector<SymbolId> filter;  // positive traits; empty when the native takes no filter
    SourceLocation location;
    std::optional<std::size_t> enclosing;  // the scan a surrounding `for` iterates, by index

    friend bool operator==(const WorldScan&, const WorldScan&) = default;
};

// A call of a native function whose result depends on the order its matches were created in.
struct OrderedQuery {
    SymbolId callee;
    std::vector<SymbolId> required;  // empty with `excluded` when the native takes no filter
    std::vector<SymbolId> excluded;

    friend bool operator==(const OrderedQuery&, const OrderedQuery&) = default;
};

// A unary `where:` conjunct that tests `key` against a value the row does not decide.
struct KeyLookup {
    std::string key;
    SourceLocation location;

    friend bool operator==(const KeyLookup&, const KeyLookup&) = default;
};

// Serialized by numeric value: append new kinds, never reorder.
enum class FeedKind : std::uint8_t { Seq, Alt, Many, Emit, Command, NativeSpawn };

// What one run of a handler can deliver, shaped by its control flow with guards ignored.
struct FeedNode {
    FeedKind kind = FeedKind::Seq;
    std::vector<FeedNode> children;                            // Seq, Alt, Many
    std::optional<SymbolId> symbol;                            // the event, command target or native function
    HandlerCommandKind command = HandlerCommandKind::Destroy;  // Command
    bool targeted              = false;                        // Emit: `emit E to x`
    bool returns               = false;                        // an Alt branch that always ends the run

    friend bool operator==(const FeedNode&, const FeedNode&) = default;
};

// Which entities the program may change some traits of after construction.
// An entity that carries every trait of one of `target_sets`, or is one of
// `named_entities`, may be written; any other entity keeps the values it was
// constructed with. Adding or removing a trait is not a write: it constructs
// or destroys the trait.
struct TraitWriters {
    std::vector<std::vector<SymbolId>> target_sets;  // sorted, unique, each sorted
    std::vector<SymbolId> named_entities;            // sorted, unique

    friend bool operator==(const TraitWriters&, const TraitWriters&) = default;
};

// A spatial join binding whose bounds read only its own traits and constants:
// the traits they read, and who may change those after construction.
struct MemberWriters {
    std::vector<SymbolId> bound_traits;
    TraitWriters writers;

    friend bool operator==(const MemberWriters&, const MemberWriters&) = default;
};

struct HandlerContract {
    HandlerDomainKind domain_kind = HandlerDomainKind::Selectionless;
    std::vector<SymbolId> selection;             // Unary domain: positive traits
    std::vector<SymbolId> exclusion;             // Unary domain: excluded traits
    std::vector<RelationBinding> pair_bindings;  // Pair domain: exactly two, source order
    // Pair domain only: set when a recognized, SAP-eligible spatial predicate
    // was found in the rule's `where:` clause (spatial-broadphase-runtime).
    std::optional<SpatialJoinPlan> spatial_join;
    // Pair domain only, and only without a spatial join.
    std::optional<EqualityJoinPlan> equality_join;
    PairPlan pair_plan;  // pair domain only
    std::optional<PrefixFold> prefix_fold;
    std::optional<TreeAccess> tree_access;  // only a pair rule that projects
    // Per pair binding of a spatial join; set on the whole program, never stored.
    std::array<std::optional<MemberWriters>, 2> member_writers;
    std::optional<ReductionPlan> reduction;
    RuleStaging staging;

    [[nodiscard]] bool is_selectionless() const {
        return domain_kind == HandlerDomainKind::Selectionless;
    }

    std::unordered_set<SymbolId> reads;         // conservative canonical read union
    std::vector<BoundTraitAccess> bound_reads;  // precise pair binding + trait reads
    std::unordered_set<SymbolId> writes;        // durable trait writes
    // The `writes` a state transition makes; storage signals name each changed entity.
    std::unordered_set<SymbolId> storage_writes;
    // Keyed exactly like `reads`/`writes`; a trait with no entry counts as all fields.
    std::unordered_map<SymbolId, FieldAccess> read_fields;
    std::unordered_map<SymbolId, FieldAccess> write_fields;
    // Kinds of the named fields in `write_fields`; read through write_kind().
    std::unordered_map<SymbolId, std::map<std::string, FieldWriteKind>> write_kinds;
    // Inference only: reads other than a write's own read of its target, and the
    // field assignments seen. finalize_write_kinds() uses and clears both.
    std::unordered_map<SymbolId, FieldAccess> observed_reads;
    std::vector<std::pair<const VarAssign*, AccumulationTarget>> assignment_sites;
    // Inference only: field accesses with no field_read or field_write site in the AST.
    std::vector<TraitFieldRef> untracked_accesses;
    std::unordered_set<SymbolId> projects;  // projected (transient) trait outputs
    std::vector<InferredProjection> projections;  // `projects` with their targets, first-use order
    std::unordered_set<SymbolId> observed_membership;  // traits named by query filters, positive or negated
    // Traits read or written only through the handler's own row: `self` or an `each:` alias.
    std::unordered_set<SymbolId> own_row_traits;
    // Inference only: traits read or written another way; finalize_own_row_traits() uses and clears it.
    std::unordered_set<SymbolId> other_row_traits;
    // Named-entity access (`Game.Match.over`); every entry is also in reads/writes above.
    NamedFieldTable named_reads;
    NamedFieldTable named_writes;
    std::vector<NamedRequirement> named_requirements;  // first-use order, no duplicates
    std::unordered_set<SymbolId> emits;
    std::vector<InferredHandlerCommand> commands;
    // Lost markers of the links its commands may lose; derived before scheduling, never stored.
    std::vector<SymbolId> lost_markers;
    std::vector<SymbolId> native_spawns;  // called stdlib functions that create entities, sorted
    FeedNode feed;                        // not counted for an extern rule
    // Inference only: how many nodes of `feed` are open; each is the last child of the one before.
    std::size_t open_feed_depth = 0;
    std::unordered_set<std::string> effects;
    std::unordered_set<std::string> effect_acts;  // the domains in `effects` it acts on, not only observes
    IterationOrder iteration_order = IterationOrder::Free;
    BindingOrder binding_order;
    std::vector<SourceLocation> older_calls;  // source order
    std::vector<WorldScan> world_scans;  // source order
    std::vector<OrderedQuery> ordered_queries;  // source order, no duplicates
    std::vector<KeyLookup> key_lookups;

    // A handler that writes a named entity runs as one sequential pass.
    [[nodiscard]] bool splittable_per_entity() const {
        return named_writes.empty();
    }

    // Whether the handler's result can depend on which entities carry `trait`; this is not a read.
    [[nodiscard]] bool observes_membership(const SymbolId& trait) const {
        const auto decided_by = [&](const RelationBinding& binding) {
            return std::ranges::contains(binding.required_traits, trait) ||
                   std::ranges::contains(binding.excluded_traits, trait);
        };
        return std::ranges::contains(selection, trait) || std::ranges::contains(exclusion, trait) ||
               observed_membership.contains(trait) || std::ranges::any_of(pair_bindings, decided_by);
    }

    [[nodiscard]] bool observes_projection_of(const HandlerContract& producer) const {
        return std::ranges::any_of(producer.projects, [&](const SymbolId& trait) { return observes_membership(trait); });
    }

    // The fields its `project` blocks of `trait` name; every field when the contract does not say.
    [[nodiscard]] const FieldAccess& projected_fields(const SymbolId& trait) const {
        const auto found = std::ranges::find(projections, trait, &InferredProjection::trait);
        return found == projections.end() ? all_fields() : found->fields;
    }

    [[nodiscard]] bool observes_own_projection() const { return observes_projection_of(*this); }

    // Conflict detection treats a projected trait as production of that trait
    // for ordering purposes, same as a durable write, without collapsing the
    // distinct `writes`/`projects` contract capabilities themselves.
    [[nodiscard]] std::unordered_set<SymbolId> produced_traits() const {
        std::unordered_set<SymbolId> produced = writes;
        produced.insert(projects.begin(), projects.end());
        return produced;
    }
};

// The only way inference adds a trait read or write, so the trait sets and
// field tables stay in step. `field` covers all fields when it is nullopt or
// names no field of `declaration` (null when the trait is not resolvable).
// A write also records the same read, which doesn't count against its kind.
// A read of one field at `site` tags it; any other read is untracked.
void record_read(HandlerContract& contract,
                 const SymbolId& trait,
                 const std::optional<std::string>& field,
                 const ResolvedTrait* declaration,
                 const ExprNode* site = nullptr,
                 bool own_row         = false);
// A relation read: its rows' existence, plus `field` when one is read.
void record_relation_read(HandlerContract& contract, const SymbolId& relation, const std::optional<std::string>& field);
void record_write(HandlerContract& contract,
                  const SymbolId& trait,
                  const std::optional<std::string>& field,
                  const ResolvedTrait* declaration,
                  FieldWriteKind kind,
                  bool own_row = false);
// Named access: records the requirement, the named table entry, and the
// ordinary trait read/write.
void record_named_read(HandlerContract& contract,
                       const NamedTraitRef& ref,
                       const std::optional<std::string>& field,
                       const ResolvedTrait* declaration,
                       const ExprNode* site = nullptr);
void record_named_write(HandlerContract& contract,
                        const NamedTraitRef& ref,
                        const std::optional<std::string>& field,
                        const ResolvedTrait* declaration,
                        FieldWriteKind kind);
// Notes `assign` as a write of `trait.field`; finalize_write_kinds() tags it.
void record_assignment(HandlerContract& contract,
                       const VarAssign& assign,
                       const SymbolId& trait,
                       const std::optional<std::string>& field,
                       bool own_row);
// Feed tree construction during inference: a site goes into the innermost open node.
void add_feed_site(HandlerContract& contract, FeedNode site);
void begin_feed(HandlerContract& contract, FeedKind kind);
void end_feed(HandlerContract& contract, bool returns = false);
// Records that the contract projects `trait` onto `entity`.
void add_projection(HandlerContract& contract, const SymbolId& trait, EntityTarget entity, const FieldAccess& fields);
// A field read outside its own updates becomes General; an assignment keeps its
// AccumulationTarget only while its field stays Accum, and otherwise gets a field_write.
void finalize_write_kinds(HandlerContract& contract);
// Drops from own_row_traits every projected trait and every trait the handler also touches another way.
void finalize_own_row_traits(HandlerContract& contract);
// General for a field the contract doesn't write by name.
[[nodiscard]] FieldWriteKind write_kind(const HandlerContract& contract, const SymbolId& trait, const std::string& field);

// Whether a call to this stdlib extern function changes the state of its
// effect domains instead of only observing it.
[[nodiscard]] const std::unordered_set<std::string>& acting_stdlib_functions();
[[nodiscard]] bool stdlib_function_acts(const SymbolId& function);

struct CallEffects {
    std::unordered_set<std::string> observes;
    std::unordered_set<std::string> acts;
};

// The effect domains a call to an extern function adds to its caller's contract;
// "external" for both when the function declares no summary.
[[nodiscard]] CallEffects extern_call_effects(const SymbolId& callee, const ResolvedFunc& function);

// Whether a pass with this contract can observe its row order; `unordered_limit`
// is a `limit:` without `order by:`.
[[nodiscard]] IterationOrder derive_iteration_order(const HandlerContract& contract, bool unordered_limit);
// A command that acts only on the row entity.
[[nodiscard]] bool own_row_command(const InferredHandlerCommand& command);
// An `add` or `remove` of a trait, state variant or state that acts only on the row entity.
[[nodiscard]] bool changes_own_row_trait(const InferredHandlerCommand& command);

// The pair binding a trait match names directly, as in `match item:`.
[[nodiscard]] std::optional<std::size_t> matched_binding(const HandlerContract& contract, const MatchStmt& match);

/// Transitional inference result retained for focused semantic tests and old
/// consumers while HandlerNode becomes the authoritative execution record.
struct InferredHandlerContract : HandlerContract {
    SymbolId rule;
    ResolvedHandlerTrigger trigger;
    // Inference only: the fields each streaming `where:` predicate reads, for staging.
    std::unordered_map<const ExprNode*, std::unordered_map<SymbolId, FieldAccess>> clause_reads;
    // Inference only: per state, the variants the enclosing state `match` arms leave the row's entity in.
    std::unordered_map<SymbolId, std::vector<std::string>> arm_variants;
};

enum class HandlerImplementationKind : std::uint8_t { Cactus, External };

struct HandlerNode {
    HandlerIdentity identity;
    HandlerImplementationKind implementation = HandlerImplementationKind::Cactus;
    HandlerContract contract;
    std::vector<HandlerIdentity> explicit_after;
    std::optional<SymbolId> group;  // set when this handler is its rule group's member handler
    std::optional<TableRef> kept;   // the trait or relation a keep rule keeps
    DeclarationOrder declaration_order;
    SourceLocation location;
};

// Every table a handler's domain and clauses depend on.
[[nodiscard]] std::unordered_set<TableRef> tables_read_by(const HandlerContract& contract);

// Precomputes each handler's produced_traits() once, indexed the same as
// `handlers`, so O(handlers^2) conflict-detection passes don't recompute it
// per pair.
[[nodiscard]] inline std::vector<std::unordered_set<SymbolId>> precompute_produced_by_handler(
    const std::vector<HandlerNode>& handlers) {
    std::vector<std::unordered_set<SymbolId>> produced_by_handler;
    produced_by_handler.reserve(handlers.size());
    for (const auto& handler : handlers) {
        produced_by_handler.push_back(handler.contract.produced_traits());
    }
    return produced_by_handler;
}

struct PhasePlan {
    SymbolId phase;
    std::vector<ResolvedHandlerTrigger> source_dependencies;
    std::vector<SymbolId> completion_dependencies;
    std::vector<ResolvedField> fields;
    std::optional<SymbolId> runtime_root;
    std::optional<double> every_seconds;
    std::optional<std::int64_t> every_units;  // the period as a duration
    std::optional<std::int64_t> max_repetitions;
    std::optional<PhaseRate> rate;
    DeclarationOrder declaration_order;
};

// Serialized by numeric value: append new kinds, never reorder.
enum class ScheduleEdgeKind : std::uint8_t {
    ExplicitHandler,
    ExplicitRule,
    DataConflict,
    EffectConflict,
    ExplicitGroup,
    ChannelConflict,
    TreeWalk
};
// Serialized by numeric value; 2 was the removed declaration-order tie-break.
enum class ScheduleEdgeOrientation : std::uint8_t {
    Explicit                  = 0,
    WriterBeforeReader        = 1,
    ImporterBeforePublicGroup = 3,
    DerivationAfterWriters    = 4
};

// The fields of one trait that made a data conflict.
struct FieldProvenance {
    SymbolId trait;
    FieldAccess access;

    friend bool operator==(const FieldProvenance&, const FieldProvenance&) = default;
};

struct ScheduleEdge {
    HandlerIdentity before;
    HandlerIdentity after;
    ScheduleEdgeKind kind               = ScheduleEdgeKind::DataConflict;
    ScheduleEdgeOrientation orientation;
    std::vector<SymbolId> trait_provenance;
    std::vector<FieldProvenance> field_provenance;  // one per `trait_provenance` entry, same order
    std::vector<std::string> effect_provenance;
    std::vector<std::string> channel_provenance;  // the commands or event that conflict
};

struct PhaseBarrierEdge {
    SymbolId upstream_phase;
    HandlerIdentity downstream_handler;
};

// `delayed`: producer and consumer share a delivery cycle, so the occurrence
// waits for the next activation of the producing clock.
struct EventFlowEdge {
    HandlerIdentity producer;
    SymbolId event;
    HandlerIdentity consumer;
    bool delayed = false;
};

// A commit of the producer's command may deliver `on added`/`on removed` `trait`.
struct LifecycleFlowEdge {
    HandlerIdentity producer;
    SymbolId trait;
    bool added = true;
    HandlerIdentity consumer;
    bool delayed = false;
};

// Serialized by numeric value: append new kinds, never reorder.
enum class ActivationRootKind : std::uint8_t { Phase, Event, StartupArrival };

// The longest chain of immediate edges one activation of this root can run.
struct ActivationDepth {
    ActivationRootKind kind = ActivationRootKind::Phase;
    std::optional<SymbolId> symbol;  // the phase or event; none for startup arrival
    std::uint32_t depth  = 0;
    bool produces_delays = false;  // some delayed edge can fire in this activation

    friend bool operator==(const ActivationDepth&, const ActivationDepth&) = default;
};

// Keep rules of one phase that run in commit round `depth` of its activation:
// each reads a keep rule of that phase, and the longest such chain below it has `depth` links.
struct KeepRound {
    SymbolId phase;
    std::uint32_t depth = 1;
    std::vector<HandlerIdentity> handlers;  // by canonical id

    friend bool operator==(const KeepRound&, const KeepRound&) = default;
};

// Rules that read each other's projections along `Parent`, in the order of their rows at each target.
// They run as one pass at the place of the first one.
struct TreeWalk {
    std::vector<HandlerIdentity> handlers;
    bool parents_first = false;

    friend bool operator==(const TreeWalk&, const TreeWalk&) = default;
};

struct DependencyLevel {
    ResolvedHandlerTrigger activation;
    std::uint64_t index = 0;
    std::vector<HandlerIdentity> handlers;
};

// Handlers that may run at the same moment: none reads or writes a field another writes.
struct ParallelBatch {
    std::vector<HandlerIdentity> handlers;
};

// One phase dependency level split into batches that run one after another.
struct ParallelLevel {
    std::uint64_t index = 0;
    std::vector<ParallelBatch> batches;
};

struct ParallelPlan {
    // Handlers that may run on a worker thread; every other handler runs on the main thread.
    std::unordered_set<HandlerIdentity, HandlerIdentityHash> eligible;
    // Only levels where some batch runs a worker handler next to another handler.
    std::vector<ParallelLevel> levels;

    [[nodiscard]] const ParallelLevel* level_of(const HandlerIdentity& handler) const;
};

// Rasterization between the two stages is a fixed data flow, never a schedule edge.
struct DrawingRulePlan {
    SymbolId rule;
    HandlerIdentity vertex_handler;
    HandlerIdentity fragment_handler;
};

// The trigger of a drawing rule's vertex or fragment stage handler.
[[nodiscard]] inline ResolvedHandlerTrigger drawing_stage_trigger(bool vertex) {
    return ResolvedHandlerTrigger{
        .kind   = HandlerTriggerKind::RenderStage,
        .symbol = make_symbol_id(SymbolKind::Phase, "std.core", vertex ? "render__vertex" : "render__fragment")};
}

// A drawing rule is drawn at the place of this graph node on `render`.
[[nodiscard]] inline ResolvedHandlerTrigger drawing_rule_trigger() {
    return ResolvedHandlerTrigger{.kind   = HandlerTriggerKind::Phase,
                                  .symbol = make_symbol_id(SymbolKind::Phase, "std.core", "render")};
}

[[nodiscard]] inline bool is_stage_handler(const EventHandlerNode& handler) {
    return handler.resolved_trigger.has_value() && handler.resolved_trigger->kind == HandlerTriggerKind::RenderStage;
}

[[nodiscard]] inline const EventHandlerNode* find_stage_handler(const RuleNode& rule, bool vertex) {
    const auto trigger = drawing_stage_trigger(vertex);
    const auto found   = std::ranges::find(rule.handlers, std::optional(trigger), &EventHandlerNode::resolved_trigger);
    return found == rule.handlers.end() ? nullptr : &*found;
}

[[nodiscard]] inline bool is_drawing_rule(const RuleNode& rule) {
    return std::ranges::any_of(rule.handlers, is_stage_handler);
}

// `module` has a `use` of `imported`. The linker merges every module's list.
struct ModuleImport {
    std::string module;
    std::string imported;

    friend bool operator==(const ModuleImport&, const ModuleImport&) = default;
};

// A `group` declaration: a named ordering anchor inside one phase.
struct GroupDeclaration {
    SymbolId group;
    SymbolId phase;
    bool is_pub = false;
    SourceLocation location;
    std::vector<SymbolId> after_groups;  // every member runs after every member of these
};

enum class GroupOrderingDirection : std::uint8_t { Before, After };

// `handler` runs before/after every member handler of `group`; expanded into
// ExplicitGroup edges once all members are known.
struct GroupOrdering {
    HandlerIdentity handler;
    SymbolId group;
    GroupOrderingDirection direction = GroupOrderingDirection::After;
    SourceLocation location;
};

struct ExecutionGraph {
    std::vector<PhasePlan> phases;
    std::vector<HandlerNode> handlers;
    std::vector<DrawingRulePlan> drawing_rules;
    std::vector<ScheduleEdge> schedule_edges;
    std::vector<PhaseBarrierEdge> phase_barriers;
    std::vector<EventFlowEdge> event_flows;
    std::vector<LifecycleFlowEdge> lifecycle_flows;
    std::vector<ActivationDepth> activation_depths;
    std::vector<KeepRound> keep_rounds;  // by phase canonical id, then depth
    std::vector<HandlerIdentity> stable_topological_order;
    std::vector<DependencyLevel> dependency_levels;
    std::vector<TreeWalk> tree_walks;
    std::vector<GroupDeclaration> group_declarations;
    std::vector<GroupOrdering> group_orderings;
    std::vector<ModuleImport> module_imports;
};

// The deepest commit round that runs keep rules of `phase`, or 0 when none does.
[[nodiscard]] std::uint32_t deepest_keep_round(const ExecutionGraph& graph, const SymbolId& phase);
[[nodiscard]] std::unordered_set<HandlerIdentity, HandlerIdentityHash> keep_round_handlers(const ExecutionGraph& graph);

struct ResolvedTemplateParameter {
    std::string name;
    TypeInfo type;
    std::shared_ptr<ExprNode> default_value;
    SourceLocation location;
};

/// Canonical identity and composed trait set of a declared entity.
struct ImportedEntity {
    std::string name;
    std::string module_name;
    SymbolId symbol_id;
    std::vector<SymbolId> traits;

    friend bool operator==(const ImportedEntity&, const ImportedEntity&) = default;
};

// The traits an entity class carries, and the free traits it may carry or lack. Both are
// sorted by canonical id; `traits` leaves out the free ones.
struct ReachableTraitSet {
    std::vector<SymbolId> traits;
    std::vector<SymbolId> free;

    // An entity of this set may carry `trait`: the set has it, or the trait is free in it.
    [[nodiscard]] bool may_carry(const SymbolId& trait) const {
        return std::ranges::contains(traits, trait) || std::ranges::contains(free, trait);
    }
    // An entity of this set may match a domain that requires `required` and excludes `excluded`.
    [[nodiscard]] bool may_match(std::span<const SymbolId> required, std::span<const SymbolId> excluded) const {
        return std::ranges::all_of(required, [&](const SymbolId& trait) { return may_carry(trait); }) &&
               std::ranges::none_of(excluded, [&](const SymbolId& trait) { return std::ranges::contains(traits, trait); });
    }

    friend bool operator==(const ReachableTraitSet&, const ReachableTraitSet&) = default;
};

struct OriginReachability {
    ArchetypeNodeId node;
    std::vector<ReachableTraitSet> trait_sets;  // sorted

    friend bool operator==(const OriginReachability&, const OriginReachability&) = default;
};

// A trait made free in one origin only to bound the analysis.
struct WidenedTrait {
    ArchetypeNodeId origin;
    SymbolId trait;

    friend bool operator==(const WidenedTrait&, const WidenedTrait&) = default;
};

// What the linked program can create: every trait set an entity can carry.
struct ReachabilityFacts {
    std::vector<ReachableTraitSet> trait_sets;  // union over origins, sorted
    std::vector<OriginReachability> origins;    // sorted by canonical node string
    // Traits free in some origin: some entity may carry or lack them.
    std::vector<SymbolId> free_traits;
    std::vector<WidenedTrait> widened_traits;           // in the order the analysis freed them
    std::size_t peak_entities = 0;                      // the most entity classes the analysis held at once
    std::vector<SymbolId> single_traits;                // at most one live entity carries each
    std::vector<HandlerIdentity> unreachable_handlers;  // sorted by canonical id
    // Traits an entity of a template warned as never destroyed may carry, sorted by canonical id.
    std::vector<SymbolId> never_destroyed_traits;
    bool derived = false;                               // the pass ran on this program

    friend bool operator==(const ReachabilityFacts&, const ReachabilityFacts&) = default;
};

// How a `Parent` value comes to exist. Sorted by this order, then by site.
enum class ParentSourceKind : std::uint8_t { Structural, Attached, Detach, Reparent };

struct ParentSource {
    ParentSourceKind kind = ParentSourceKind::Structural;
    std::string site;  // canonical node string, or canonical handler id for a command

    friend bool operator==(const ParentSource&, const ParentSource&)  = default;
    friend auto operator<=>(const ParentSource&, const ParentSource&) = default;
};

struct HierarchyFacts {
    std::vector<ParentSource> sources;  // reachable sources, sorted, unique
    bool has_reparent = false;
    // Greatest `children:` nesting depth when every source is Structural or
    // Detach; otherwise a chain can grow without bound.
    std::optional<std::uint32_t> depth_bound;
    bool derived = false;  // the pass ran on this program

    friend bool operator==(const HierarchyFacts&, const HierarchyFacts&) = default;
};

// A projection whose readers may compute it from the row instead of reading it stored.
struct FusionPlan {
    SymbolId trait;
    HandlerIdentity projector;
    const RuleNode* rule                = nullptr;  // the projector's rule, in the program's AST
    const ProjectTraitStmt* statement   = nullptr;  // its one `project` statement
    std::vector<SymbolId> selection;
    std::vector<SymbolId> exclusion;
    std::vector<HandlerIdentity> readers;  // the readers that may compute it, by canonical id
};

struct InputAction {
    TypeKind type = TypeKind::Unknown;  // InputButton or InputAxis
    bool is_pub   = false;
};

struct DecoratedProgram {
    std::string module_name;  // this program's explicit declaring module name
    // Map key: simple local declaration name. Each declaration still carries a non-empty
    // module_name and canonical_id; later linker/codegen migration tasks will move more
    // consumers to canonical keys while preserving local lookup during semantic analysis.
    std::unordered_map<std::string, ResolvedTrait> traits;
    std::unordered_map<std::string, ResolvedState> states;
    std::unordered_map<std::string, ResolvedRelation> relations;
    // Imported relations this module keeps: canonical relation id -> keep rule.
    std::map<std::string, SymbolId> imported_keepers;
    std::unordered_map<std::string, ResolvedStruct> structs;
    std::unordered_map<std::string, ResolvedEnum> enums;
    std::unordered_map<std::string, ResolvedFunc> funcs;
    std::unordered_map<std::string, ResolvedEvent> events;
    std::unordered_map<std::string, ResolvedPhase> phases;
    std::unordered_set<std::string> pub_templates;
    std::unordered_set<std::string> non_pub_templates;
    std::unordered_map<std::string, std::vector<ResolvedTemplateParameter>> template_parameters;
    std::unordered_map<std::string, std::shared_ptr<TemplateNode>> template_blueprints;
    std::unordered_set<std::string> pub_events;  // pub event names (for ImportedSymbols export)
    std::unordered_map<std::string, ImportedEntity> pub_entities;  // for ImportedSymbols export
    std::vector<RuleDependency> dependency_graph;
    std::vector<InferredHandlerContract> handler_contracts;
    ExecutionGraph execution_graph;
    ReachabilityFacts reachability;  // set on the whole program, never stored in module artifacts
    // The links the reachable program can lose, sorted by marker; set on the whole program, never stored.
    std::vector<LinkField> losable_links;
    std::map<std::string, TypeKind> pub_assets;  // this module's pub assets and their handle types
    std::map<std::string, InputAction> inputs;   // this module's input actions
    // Codegen may keep pair-binding indexes across passes; tests turn it off to
    // compare against the full product.
    bool index_pair_joins = true;
    // Test only: override the index structures codegen chooses.
    bool force_hashed_keys  = false;
    bool share_static_stores = true;
    std::optional<float> grid_cell_size;
    // Test only: keep every construction copy, written or not.
    bool retain_all_construction = false;
    // Test only: check every access a handler makes against its contract.
    bool contract_audit = false;
    // Test only: sort every creation-ordered and `order by:` pass instead of walking storage order.
    bool always_sort_rows = false;
    // Set by --trace-rules: record handler calls, deliveries, commands and commits at run time.
    bool trace_rules = false;
    // Set by --parallel-handlers: which phase handlers run on worker threads, and in which batches.
    std::optional<ParallelPlan> parallel_handlers;
    // Projections their readers may compute from the row instead of storing them; a backend
    // decides which it fuses. Set on the whole program, never stored.
    std::vector<FusionPlan> fusable;
    // The phase each projected trait's projectors run on; likewise.
    std::unordered_map<SymbolId, SymbolId> projection_phase;
    HierarchyFacts hierarchy;        // likewise
    ModulePersistenceMetadata persistence;
    std::vector<ResolvedSourceModule> source_modules;
    StringPool string_pool;
    std::unordered_map<std::string, ResolvedConst> consts;
    std::vector<SymbolId> const_order;  // every constant after the constants its value reads
    ProgramNode* ast = nullptr;  // non-owning pointer to original AST
};

// ── Imported Symbols (pub exports from a single module) ────────────────────

/// Canonical identity for an imported rule — carries name, canonical_id, and
/// scheduling dependencies needed for `after:` resolution across modules.
struct ImportedRule {
    std::string name;
    std::string module_name;
    std::string canonical_id;
    std::optional<SymbolId> symbol_id;
    std::vector<std::string> after_rules;  // canonical rule IDs this runs after
};

/// Canonical identity for an imported template.
struct ImportedTemplate {
    std::string name;
    std::string module_name;
    std::string canonical_id;
    std::optional<SymbolId> symbol_id;
    std::vector<ResolvedTemplateParameter> parameters;
    std::shared_ptr<TemplateNode> blueprint;
};

/// Canonical identity for an imported event.
struct ImportedEvent {
    std::string name;
    std::string module_name;
    std::string canonical_id;
    std::optional<SymbolId> symbol_id;
    std::vector<ResolvedField> fields;
    bool is_external = false;
};

/// Canonical identity and public metadata for an imported phase.
struct ImportedPhase {
    std::string name;
    std::string module_name;
    std::string canonical_id;
    std::optional<SymbolId> symbol_id;
    std::vector<ResolvedField> fields;
    std::vector<SymbolId> upstream_phases;
    std::optional<SymbolId> runtime_root;
    std::optional<double> every_seconds;
    std::optional<std::int64_t> every_units;  // the period as a duration
    std::optional<std::int64_t> max_repetitions;
};

/// Canonical identity for an imported function (extern funcs).
struct ImportedFunc {
    std::string name;
    std::string module_name;
    std::string canonical_id;
    std::optional<SymbolId> symbol_id;
};

/// Public symbols extracted from a compiled module artifact.
/// Only `pub`-marked declarations are included.
struct ImportedSymbols {
    std::string module_name;  // qualified name of the source module

    std::unordered_map<std::string, ResolvedTrait> traits;               // pub traits
    std::unordered_map<std::string, ResolvedState> states;               // pub states
    std::unordered_map<std::string, ResolvedRelation> relations;         // pub relations
    std::unordered_map<std::string, ResolvedStruct> structs;             // pub structs
    std::unordered_map<std::string, ResolvedEnum> enums;                 // pub enums
    std::unordered_map<std::string, ResolvedFunc> funcs;                 // pub extern funcs
    std::unordered_map<std::string, ImportedTemplate> templates;         // pub templates with canonical identity
    std::unordered_set<std::string> events;                              // legacy pub event names
    std::unordered_map<std::string, ImportedEvent> event_symbols;        // pub events with canonical identity
    std::unordered_map<std::string, ImportedPhase> phase_symbols;        // pub phases with canonical identity
    std::unordered_map<std::string, ImportedRule> rules;                 // rules with canonical identity
    std::unordered_map<std::string, ImportedFunc> func_symbols;          // pub funcs with canonical identity
    std::unordered_map<std::string, ImportedTemplate> template_symbols;  // pub templates with canonical identity
    std::unordered_map<std::string, ImportedEntity> entities;            // pub entities with their traits
    std::unordered_map<std::string, ResolvedConst> consts;               // every constant of the module
    std::map<std::string, TypeKind> assets;                              // pub assets and their handle types
    std::map<std::string, InputAction> inputs;                           // every input action; lookup honors is_pub
    std::unordered_map<std::string, GroupDeclaration> groups;            // every group; lookup honors is_pub
};

// ── Module Imports (aggregate for one compilation unit) ────────────────────

/// Aggregate of imported modules' pub symbols for a single compilation unit.
/// Keyed by qualifier: the declared module name or a `use ... as` alias.
struct ModuleImports {
    /// qualifier → pub symbols for that module
    std::unordered_map<std::string, ImportedSymbols> modules;

    /// qualifier → non-pub trait names (for "did you mean to add pub?" errors)
    std::unordered_map<std::string, std::unordered_set<std::string>> non_pub_trait_names;
    std::unordered_map<std::string, std::unordered_set<std::string>> non_pub_template_names;

    /// Global uniqueness index: symbol name → list of qualifiers that export it
    std::unordered_map<std::string, std::vector<std::string>> trait_providers;
    std::unordered_map<std::string, std::vector<std::string>> struct_providers;
    std::unordered_map<std::string, std::vector<std::string>> enum_providers;
    std::unordered_map<std::string, std::vector<std::string>> func_providers;
    std::unordered_map<std::string, std::vector<std::string>> template_providers;
    std::unordered_map<std::string, std::vector<std::string>> event_providers;
    std::unordered_map<std::string, std::vector<std::string>> phase_providers;
    std::unordered_map<std::string, std::vector<std::string>> rule_providers;

    [[nodiscard]] bool empty() const {
        return modules.empty();
    }

    /// Add one module's pub symbols under the given qualifier (module name or alias).
    /// non_pub: non-pub trait names in this module, for helpful error diagnostics.
    void add(const std::string& qualifier,
             ImportedSymbols pub_syms,
             std::unordered_set<std::string> non_pub           = {},
             std::unordered_set<std::string> non_pub_templates = {});
};

// dsl-rule-limit: a pair binding's write eligibility. `Writable` is the sole
// case where dsl-pair-relations' read-only rule gives way — the binding named
// by a `limit:` proven to admit at most one tuple per binding value.
// `UnprovenPerLimit` marks the near-miss (a `per` binding whose count isn't
// provably one) so its rejection can say what would have made it writable.
enum class PairBindingWritability : std::uint8_t { ReadOnly, Writable, UnprovenPerLimit };

// Resolved trait namespace for one pair binding, built once per rule (from its
// `pairs:` clause). `trait_by_access_key` is keyed by the trait spelling used
// in brackets ("Transform", "tf.WorldTransform"); `trait_by_alias` maps each
// rule-scoped alias to that spelling.
struct PairBindingScope {
    std::size_t index                     = 0;
    PairBindingWritability writability = PairBindingWritability::ReadOnly;
    std::optional<SymbolId> relation;  // set on a row binding, which selects no traits
    std::unordered_map<std::string, SymbolId> trait_by_access_key;
    std::unordered_map<std::string, std::string> trait_by_alias;
    std::vector<SymbolId> excluded;  // read through the binding is an error
};

// binding identifier (e.g. "body") -> its resolved trait namespace.
using PairScope = std::unordered_map<std::string, PairBindingScope>;

// The binding name and trait spelling a rule-scoped pair alias stands for.
[[nodiscard]] std::optional<std::pair<std::string, std::string>> find_pair_alias(const PairScope& pair_scope,
                                                                                const std::string& alias);

// ── Unified name resolution (unified-name-resolution change) ────────────────

/// Result of resolving a dotted reference through the unified resolver: the
/// module-scope symbol it names plus any trailing member segments (e.g. the
/// enum member `A` in `inp.Key.A`). The symbol's kind lives on SymbolId and is
/// checked by callers after lookup succeeds.
struct ResolvedRef {
    SymbolId symbol;
    std::vector<std::string> member_segments;
};

// ── Semantic Analyzer ───────────────────────────────────────────────────────

class SemanticAnalyzer {
public:
    explicit SemanticAnalyzer(ErrorReporter& errors);

    /// Analyze a program with optional multi-module imported symbols.
    /// Omit imports (or pass ModuleImports{}) for a module with no dependencies.
    DecoratedProgram analyze(ProgramNode& program, const ModuleImports& imports = ModuleImports{});

private:
    struct HandlerOrderingResolver;
    struct TemplateCycleValidator;
    void validate_input_property(const InputPropNode& prop, InputKind input_kind);
    void validate_selectionless_handlers(RuleNode& rule);
    void collect_template_signature(const TemplateNode& node);
    void check_call_const_strings(const CallExpr& e, bool in_const);
    struct TemplateFlattener;
    template <typename E, typename ResolveTrait, typename ResolveChildren>
    void resolve_expression_references(E& e,
                                       ExprNode& expr,
                                       const std::function<void(ExprNode&)>& resolve_expr,
                                       const ResolveTrait& resolve_trait_entry,
                                       const ResolveChildren& resolve_child_overrides);
    template <typename S, typename ResolveTrait, typename ResolveChildren>
    void resolve_statement_references(S& s,
                                      const std::function<void(ExprNode&)>& resolve_expr,
                                      const std::function<void(std::vector<std::unique_ptr<StmtNode>>&)>& resolve_stmts,
                                      const ResolveTrait& resolve_trait_entry,
                                      const ResolveChildren& resolve_child_overrides);
    template <typename E>
    void validate_stage_expression(const E& node,
                                   const ExprNode& expr,
                                   const std::function<void(const ExprNode&)>& visit_expr,
                                   const char* stage_desc) const;
    template <typename S, typename Forbid>
    void validate_stage_statement(const S& node,
                                  const std::string& alias,
                                  const std::unordered_set<std::string>& filter_alias_names,
                                  const std::unordered_set<std::string>& writable_output_fields,
                                  const std::function<void(const ExprNode&)>& visit_expr,
                                  const std::function<void(const std::vector<std::unique_ptr<StmtNode>>&)>& visit_stmts,
                                  const Forbid& forbid_statement) const;
    struct ExternalContractValidator;
    struct HandlerBodyVisitor;
    template <typename T>
    void resolve_declaration_types(T& node);
    template <typename S>
    void check_const_strings_statement(const S& s);
    template <typename S>
    void collect_statement_deps(const S& s, RuleDependency& dep);
    template <typename S>
    void validate_statement_text_format(const S& s,
                                        const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                        std::unordered_map<std::string, TypeInfo>& locals,
                                        const ResolvedStruct* handler_event);
    template <typename S>
    void check_statement_purity(const S& s, const std::string& func_name);
    template <typename E>
    void check_expression_const_strings(const E& e, bool in_const);
    // Phase 1: Collect type declarations
    // Inserts, after each state, one trait per variant (`S.V`) and its slot trait (`S`).
    void synthesize_state_traits(ProgramNode& program);
    void validate_state_arrows(const StateNode& state);
    void collect_types(ProgramNode& program);
    bool declare_module_scope_symbol(SymbolKind kind, const std::string& name, const SourceLocation& loc);

    // Phase 2: Resolve types in fields
    void resolve_all_types(ProgramNode& program);
    // One lost marker trait per link field of a local trait or variant.
    void synthesize_lost_markers();
    [[nodiscard]] std::optional<ResolvedHandlerTrigger> try_resolve_lost_trigger(const EventHandlerNode& handler) const;
    // The link an `on lost` handler names; none for any other trigger.
    [[nodiscard]] std::optional<LostLink> lost_link_of(const EventHandlerNode& handler) const;
    TypeInfo resolve_type_ref(const TypeRef& ref);
    // A trait name is a required link here; anything else resolves like resolve_type_ref.
    TypeInfo resolve_field_type(const TypeRef& ref);
    void resolve_trait_references(ProgramNode& program);
    void resolve_relation_declarations(ProgramNode& program);
    [[nodiscard]] ResolvedRelation declared_relation(const RelationNode& node) const;
    void resolve_derived_relations(const std::vector<RelationNode*>& nodes);
    void derive_relation_shape(const RelationNode& node, const ResolvedRelation& source, ResolvedRelation& relation) const;
    void require_fixed_derived_end(RuleNode& rule);
    void expand_derived_reads(HandlerContract& contract) const;
    void extract_row_bindings(RuleNode& rule);
    void extract_row_domain(RuleNode& rule);
    // Rejects clauses a rule over relation rows can't have; true when the rule binds rows.
    bool reject_row_domain_clauses(RuleNode& rule);
    void report_row_binding_value(const std::string& name, const SourceLocation& location) const;
    [[nodiscard]] TypeInfo infer_row_member_type(const std::vector<std::string>& chain,
                                                 const SourceLocation& location,
                                                 const SymbolId& relation) const;
    ResolvedField resolve_relation_field(FieldNode& field);
    std::optional<SymbolId> resolve_relation_end(const RelationNode& relation, const RelationEndNode& end, bool from);
    [[nodiscard]] const ResolvedRelation* find_resolved_relation(const SymbolId& relation) const;
    void validate_relation_ends(const ProgramNode& program);
    void validate_one_ends(const ProgramNode& program);
    [[nodiscard]] const ResolvedRelation* one_end_relation(const AddRelationStmt& add) const;
    void check_one_add(const RuleNode& rule,
                       const EventHandlerNode& handler,
                       const AddRelationStmt& add,
                       const ResolvedRelation& relation);
    // (relation canonical id, phase) -> each add's rule and location.
    using OneAdders = std::map<std::pair<std::string, std::string>, std::vector<std::pair<std::string, SourceLocation>>>;
    void report_two_one_adders(const OneAdders& adders);
    // A `per` part counts tuples per entity; a row binding has no entity to count by.
    void resolve_limit_keys(const RuleNode& rule, LimitClause& limit);
    [[nodiscard]] static std::optional<std::string> unproven_one_end(const RuleNode& rule,
                                                                     const EventHandlerNode& handler,
                                                                     const AddRelationStmt& add,
                                                                     bool from);
    [[nodiscard]] static std::string proven_one_form(const RuleNode& rule,
                                                     const AddRelationStmt& add,
                                                     const ResolvedRelation& relation);
    [[nodiscard]] static bool is_fixed_row_argument(const RuleNode& rule, const ExprNode& argument);
    // `add R(x, y)[: ...]` (with `fields`) or `remove R(x, y)` (without).
    struct RelationCommand {
        std::string relation_name;
        std::optional<SymbolId> relation;
        const ExprNode* from                       = nullptr;
        const ExprNode* to                         = nullptr;
        const std::vector<FieldAssignment>* fields = nullptr;
        SourceLocation location;
    };
    void validate_relation_command(const RelationCommand& command,
                                   const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                   const std::unordered_map<std::string, TypeInfo>& locals,
                                   const ResolvedStruct* handler_event,
                                   const PairScope* pair_scope);
    // `r.field`, `r.from` or `r.to` on a row binding: a relation read; false for anything else.
    static bool record_row_field_read(const ExprNode& expr, const PairScope& pair_scope, HandlerContract& contract);
    void validate_relation_keep(const RuleNode& rule);
    [[nodiscard]] bool validate_relation_keep_arguments(const KeepClause& keep,
                                                        const RuleNode& rule,
                                                        const ResolvedRelation& relation);
    [[nodiscard]] bool binding_key_selects_trait(const RuleNode& rule, const LimitKey& key, const SymbolId& trait) const;
    [[nodiscard]] bool validate_projected_keep_arguments(const KeepClause& keep,
                                                         const RuleNode& rule,
                                                         const ResolvedRelation& relation);
    [[nodiscard]] bool validate_reduced_keep_arguments(const KeepClause& keep,
                                                       const RuleNode& rule,
                                                       const ResolvedRelation& relation);
    [[nodiscard]] bool keep_arguments_select_ends(const KeepClause& keep,
                                                  const RuleNode& rule,
                                                  const ResolvedRelation& relation,
                                                  const std::array<std::string, 2>& bindings);
    void validate_relation_keep_fields(const RuleNode& rule, const ResolvedRelation& relation);

    // Import-aware type resolution helpers
    TypeInfo resolve_qualified_type(const std::string& qualifier,
                                    const std::string& sym_name,
                                    const SourceLocation& loc);
    TypeInfo resolve_imported_type(const std::string& name, const SourceLocation& loc);
    [[nodiscard]] std::optional<TypeInfo> reference_type(const std::string& name) const;
    std::vector<ResolvedParam> resolve_params(const FuncNode& node, const SymbolId& func_id);
    TypeInfo resolve_param_type(const FuncParam& param, bool is_extern);

    // Phase 3: Semantic checks
    void check_const_strings(ProgramNode& program);
    void check_const_strings_stmts(const std::vector<std::unique_ptr<StmtNode>>& stmts);
    void check_const_strings_expr(const ExprNode& expr, bool in_const);
    void check_func_purity(ProgramNode& program);
    void check_func_purity_stmt(const StmtNode& stmt, const std::string& func_name);
    void check_func_purity_stmts(const std::vector<std::unique_ptr<StmtNode>>& stmts, const std::string& func_name);
    void check_func_purity_expr(const ExprNode& expr, const std::string& func_name);
    void check_no_recursion(ProgramNode& program);
    void check_persist(ProgramNode& program);
    // Runs after flatten_template_compositions, so every archetype node's trait
    // set is already the composed baseline.
    void build_persistence_metadata(const ProgramNode& program);
    // The 5 sequential phases of validate_phase_declarations, in order: collect
    // phases/constants; validate from:/after:/every:/max:; DFS lineage+cycle
    // detection; synthesize dt/alpha fields; validate+bind field initializers.
    struct PhaseCollection {
        std::unordered_map<std::string, PhaseNode*> local_phases;
        std::vector<std::string> phase_order;
        std::unordered_map<std::string, const ExprNode*> constants;
    };
    [[nodiscard]] static PhaseCollection collect_phase_declarations(ProgramNode& program);
    void validate_phase_from_after_every_max(const PhaseCollection& phases);
    void validate_phase_rate(const PhaseNode& phase, ResolvedPhase& resolved);
    // The trait `trait_name` names, when `entity` carries it.
    [[nodiscard]] std::optional<SymbolId> carried_trait(const SymbolId& entity, const std::string& trait_name) const;
    void resolve_phase_lineage(const PhaseCollection& phases);
    void synthesize_phase_periodic_fields(const PhaseCollection& phases);
    void validate_phase_field_initializers(const PhaseCollection& phases);
    void validate_phase_declarations(ProgramNode& program);

    // A rule with a handler on `render.vertex` or `render.fragment` is a drawing rule.
    void validate_drawing_rules(ProgramNode& program);
    void validate_drawing_rule_shape(const RuleNode& rule) const;
    void validate_stage_handler_body(const RuleNode& rule, const EventHandlerNode& handler, bool is_vertex) const;
    void validate_stage_outputs(const EventHandlerNode& handler, bool is_vertex) const;
    void reject_stage_value_types(const RuleNode& rule, const EventHandlerNode& handler) const;
    void reject_stage_surface_uses(const RuleNode& rule, const EventHandlerNode& handler) const;
    void check_drawing_row_value_count(const RuleNode& rule) const;
    void reject_fragment_only_calls(const ProgramNode& program) const;
    struct CalledFunc {
        const CallExpr* call = nullptr;
        SymbolId symbol;
        const ResolvedFunc* func = nullptr;
    };
    // The func `node` calls; empty when `node` is no call of a known func.
    [[nodiscard]] std::optional<CalledFunc> called_func(const ExprNode& node) const;
    using StageBindings = std::unordered_map<std::string, const ResolvedTrait*>;
    [[nodiscard]] std::optional<TypeInfo> stage_read_type(const ExprNode& node, const StageBindings& bindings) const;
    [[nodiscard]] const ResolvedTrait* stage_trait_of(const ExprNode& node, const StageBindings& bindings) const;
    [[nodiscard]] std::optional<ResolvedHandlerTrigger> try_resolve_render_stage_trigger(const std::string& ref) const;
    [[nodiscard]] static std::optional<ResolvedStruct> build_render_stage_activation_struct(const SymbolId& symbol);
    void diagnose_unresolved_handler_trigger(const std::string& owner_desc,
                                             const std::string& event_name,
                                             const SourceLocation& loc) const;

    void validate_rule_filters(ProgramNode& program);
    void validate_pair_bindings(RuleNode& rule);
    void validate_pair_aliases(const std::string& rule_name, const PairClause& pairs);
    void validate_binding_exclusion(const PairBindingNode& binding);
    [[nodiscard]] static PairScope build_pair_scope(const PairClause& pairs);
    // The same scope plus the rule's `limit:` writability proof applied, for
    // every site that validates or infers against a whole rule rather than a
    // bare `pairs:` clause.
    [[nodiscard]] static PairScope build_pair_scope(const RuleNode& rule);
    // The bindings a rule's clauses and handlers see: its pair bindings, or its
    // row alias; nullopt for a unary entity or selectionless rule.
    [[nodiscard]] static std::optional<PairScope> rule_scope(const RuleNode& rule);
    // A reduced handler sees only the retained `per` binding
    // (writable), or no binding at all for a global reduction.
    [[nodiscard]] static PairScope build_reduced_handler_scope(const RuleNode& rule);
    // One pair binding of the rule alone; empty when it has no such binding.
    [[nodiscard]] static PairScope build_single_binding_scope(const RuleNode& rule, const std::string& binding);
    // The aggregates of a reduced rule as immutable handler locals.
    [[nodiscard]] static std::unordered_map<std::string, TypeInfo> reducer_locals(const RuleNode& rule);
    // dsl-where-clause: requires an existing filter:/pairs: domain, type-checks
    // every predicate as bool, and enforces purity via check_clause_purity_expr.
    void validate_where_clauses(ProgramNode& program);
    // Purity check shared by where:, when:, order by:, and limit: expressions;
    // `message` is the clause's own diagnostic.
    void check_clause_purity_expr(const ExprNode& expr, const char* message);
    // `when:` predicates are pure, `bool`, and read no binding, `self`, or event payload.
    void validate_when_clauses(ProgramNode& program);
    // An archetype with physics.Collider has exactly one shape trait.
    void validate_collider_shapes(const ProgramNode& program);
    void check_collider_shape_count(const std::vector<ArchetypeTraitEntry>& traits,
                                    const std::string& owner,
                                    const SourceLocation& location);
    // physics.sweep/touching take the calling rule's own pair bindings.
    void validate_collider_queries(const ProgramNode& program);
    void check_collider_query_args(const CallExpr& call, const RuleNode* rule);
    void record_collider_query_reads(const CallExpr& call, const PairScope& pair_scope, HandlerContract& contract) const;

    // Archetype bodies resolve before template flattening so the clones carry the
    // annotations; rule bodies after it, so each entity's composed trait set is known.
    enum class NamedAccessContext : std::uint8_t { Rule, Archetype, Elsewhere };
    void resolve_archetype_entity_values(ProgramNode& program);
    void collect_named_entities(const ProgramNode& program);
    void resolve_named_entity_access(ProgramNode& program);
    void resolve_named_rule_access(RuleNode& rule);
    void resolve_named_keep_access(RuleNode& rule,
                                   const std::unordered_set<std::string>& scope,
                                   const PairScope& after_scope);
    void resolve_named_access_expr(ExprNode& expr,
                                   const std::unordered_set<std::string>& shadowed,
                                   NamedAccessContext context);
    // Returns true when the chain is a bare entity name used as a value.
    bool resolve_named_access_chain(MemberExpr& member,
                                    const std::unordered_set<std::string>& shadowed,
                                    NamedAccessContext context);
    void resolve_trait_access(TraitAccessExpr& access,
                              const std::vector<std::string>& fields,
                              const SourceLocation& location,
                              const std::unordered_set<std::string>& shadowed,
                              NamedAccessContext context);
    void resolve_named_trait_access(TraitAccessExpr& access,
                                    const SymbolId& entity,
                                    const std::vector<std::string>& fields,
                                    const SourceLocation& location,
                                    NamedAccessContext context);
    void resolve_pair_trait_access(TraitAccessExpr& access,
                                   const std::string& binding_name,
                                   const PairBindingScope& binding,
                                   const std::vector<std::string>& fields,
                                   const SourceLocation& location);
    void check_older_arguments(const CallExpr& call);
    void rewrite_pair_alias_argument(ExprNode& arg, const std::unordered_set<std::string>& shadowed) const;
    void check_trait_access_fields(const TraitAccessExpr& access,
                                   const std::vector<std::string>& fields,
                                   const SourceLocation& location,
                                   const std::string& kind);
    // The bracketed form of a dotted trait access (reported as a rename) or of a
    // bare pair alias; null for any other chain.
    std::unique_ptr<ExprNode> dotted_trait_access(const std::vector<std::string>& chain,
                                                  const SourceLocation& location,
                                                  const std::unordered_set<std::string>& shadowed);
    std::unique_ptr<ExprNode> dotted_pair_access(const std::vector<std::string>& chain,
                                                 const PairBindingScope& binding,
                                                 const SourceLocation& location);
    std::unique_ptr<ExprNode> dotted_named_access(const std::vector<std::string>& chain,
                                                  std::size_t entity_segments,
                                                  const SourceLocation& location);
    std::unique_ptr<ExprNode> renamed_trait_access(const std::vector<std::string>& chain,
                                                   std::size_t base_end,
                                                   std::size_t trait_end,
                                                   const SourceLocation& location);
    // Set while a rule's clauses and handlers go through the pre-pass.
    const PairScope* access_pair_scope_ = nullptr;
    // The dimensioned traits a unary rule's `each:` requires, which `self[T]` may name while resolving it.
    std::vector<SymbolId> access_self_traits_;
    // The aliases of those traits in `each:` (`Stock as stock`), which `stock[...]` indexes like `self[Stock][...]`.
    std::unordered_map<std::string, const FilterEntry*> access_carrier_aliases_;
    void resolve_named_access_stmts(std::vector<std::unique_ptr<StmtNode>>& stmts,
                                    std::unordered_set<std::string> shadowed,
                                    NamedAccessContext context);
    void resolve_named_access_entries(std::vector<ArchetypeTraitEntry>& entries,
                                      const std::unordered_set<std::string>& shadowed,
                                      NamedAccessContext context);
    void resolve_named_access_overrides(std::vector<ChildOverrideNode>& overrides,
                                        const std::unordered_set<std::string>& shadowed,
                                        NamedAccessContext context);
    void resolve_named_access_children(std::vector<ChildArchetypeNode>& children,
                                       const std::unordered_set<std::string>& shadowed);
    // The entity a member chain starts with (`Game` or `hud.Game`) and how many segments name it.
    [[nodiscard]] std::optional<std::pair<SymbolId, std::size_t>> find_named_entity_root(
        const std::vector<std::string>& chain) const;
    [[nodiscard]] const ImportedEntity* find_named_entity(const SymbolId& entity) const;
    [[nodiscard]] TypeInfo trait_field_type(const SymbolId& trait_id, const std::vector<std::string>& fields) const;
    // Names a rule's handlers bind: filter aliases and fields, pair bindings, triggers and their aliases.
    [[nodiscard]] std::unordered_set<std::string> rule_binding_names(const RuleNode& rule) const;
    [[nodiscard]] std::unordered_set<std::string> rule_domain_names(const RuleNode& rule) const;
    // dsl-rule-limit: `limit:` needs a filter:/pairs: domain, `per <binding>`
    // needs a pairs: domain naming one of its bindings, and the count
    // expression is pure, `int`-typed, and scoped to the `per` binding alone
    // (constants only without one). Also records the provably-one proof on
    // the clause, which is what unlocks the pair-binding write carve-out.
    void validateLimitClause(RuleNode& rule);
    // A constant `int` count of at least 2, folded into the clause, and a rule
    // whose passes differ only in field values.
    void validate_repeat_clause(RuleNode& rule);
    void fold_repeat_count(RepeatClause& repeat);
    void reject_repeating_commands(const RuleNode& rule, const EventHandlerNode& handler);
    // Calls that act on an effect domain or create entities, seen in the inferred contract.
    void reject_repeating_effects(const RuleNode& rule, const EventHandlerNode& handler, const HandlerContract& contract);
    // In a rule with `limit:`, filters may read a field the handler writes only through the row's own entity.
    void reject_limited_filter_own_writes(const RuleNode& rule, const PairScope& pair_scope);
    // Domain and `per` placement, reducer names, input typing
    // and purity, and the `where:` split into group and row predicates.
    void validateReduceClause(RuleNode& rule);
    static void split_group_predicates(RuleNode& rule);
    void reject_eliminated_bindings(const RuleNode& rule, const ReduceClause& reduce);
    // Unary aliases and fields, and every pair binding but `retained` with its aliases.
    [[nodiscard]] std::unordered_set<std::string> names_outside_binding(const RuleNode& rule,
                                                                        const std::optional<std::string>& retained);
    void validate_reducer(ReducerDecl& reducer,
                          const RuleNode& rule,
                          const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                          const PairScope* row_scope);
    [[nodiscard]] std::optional<PairScope> resolve_limit_count_scope(const RuleNode& rule,
                                                                     const ExprNode& count,
                                                                     const LimitPart* part);
    [[nodiscard]] std::optional<int> limit_constant_count(const ExprNode& count) const;
    bool validate_limit_count(const RuleNode& rule, const ExprNode& count, const LimitPart* part);
    // The recursive deny-list walk shared by check_func_purity_expr and
    // check_clause_purity_expr: every impure expression form funnels through
    // this one traversal, and each caller supplies hooks for the node kinds
    // whose impurity diagnostic differs (a call to a function with effects; a
    // spawn; a world query).
    static void check_purity_deny_list(const ExprNode& expr,
                                const std::function<void(const CallExpr&)>& on_call,
                                const std::function<void(const SpawnExpr&)>& on_spawn,
                                const std::function<void(const QueryCallExpr&)>& on_query);
    void validate_external_handler_contracts(ProgramNode& program);
    void validateOrderByClause(const RuleNode& rule);
    void validateOrderByClause(const ExternRuleNode& rule);
    void validate_event_usage(ProgramNode& program);
    void validate_event_stmts(const std::vector<std::unique_ptr<StmtNode>>& stmts,
                              const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                              const std::unordered_map<std::string, TypeInfo>& local_bindings,
                              const ResolvedStruct* handler_event,
                              const std::string& rule_name,
                              const PairScope* pair_scope = nullptr);
    void declare_local(const LetStmt& stmt,
                       TypeInfo inferred,
                       std::unordered_map<std::string, TypeInfo>& locals,
                       std::unordered_set<std::string>& declared_in_block);
    // Returns true when the assignment target was rejected.
    bool reject_local_assignment(const VarAssign& stmt,
                                 const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                 const std::unordered_map<std::string, TypeInfo>& locals);
    // In a pair handler: a match may name any entity, so its alias never writes.
    bool reject_match_alias_write(const VarAssign& stmt, const std::unordered_map<std::string, TypeInfo>& locals);
    // Returns true when a bracketed target may not be written.
    bool reject_trait_access_write(const VarAssign& stmt,
                                   const TraitAccessExpr& access,
                                   const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                   const std::unordered_map<std::string, TypeInfo>& locals,
                                   const ResolvedStruct* handler_event,
                                   const PairScope* pair_scope);
    void report_pair_read_only(const VarAssign& stmt, const PairBindingScope* binding);
    struct WrittenTraitField {
        const ResolvedTrait* trait;
        const ResolvedField* field;
    };
    // The trait field whose stored value an assignment changes, if the target lands in one.
    std::optional<WrittenTraitField> written_trait_field(
        const VarAssign& stmt,
        const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
        const std::unordered_map<std::string, TypeInfo>& locals) const;
    // Returns true when the assignment writes a `let` trait field.
    bool reject_let_field_write(const VarAssign& stmt,
                                const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                const std::unordered_map<std::string, TypeInfo>& locals);
    void report_let_field_write(const SourceLocation& location, const ResolvedTrait& trait, const std::string& field);
    // Returns true when the target writes a trait through an entity_id value.
    bool reject_entity_id_trait_write(const VarAssign& stmt,
                                      const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                      const std::unordered_map<std::string, TypeInfo>& locals,
                                      const ResolvedStruct* handler_event,
                                      const PairScope* pair_scope);
    std::string entity_id_trait_label(const std::string& first, const std::string* second) const;
    void report_entity_id_trait_read(const ExprNode& object,
                                     const std::string& member,
                                     const std::string* next_segment,
                                     const SourceLocation& location) const;
    // Classifies the statement as a trait or value match by its subject's type, then checks its arms.
    void validate_match_stmt(const MatchStmt& stmt,
                             const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                             const std::unordered_map<std::string, TypeInfo>& local_bindings,
                             const ResolvedStruct* handler_event,
                             const std::string& rule_name,
                             bool in_rule_handler,
                             const PairScope* pair_scope = nullptr);
    void validate_trait_match_arms(const MatchStmt& stmt,
                                   const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                   const std::unordered_map<std::string, TypeInfo>& local_bindings,
                                   const ResolvedStruct* handler_event,
                                   const std::string& rule_name,
                                   const PairScope* pair_scope);

    struct PatternValue {
        TypeInfo type;
        std::string key;  // equal keys mean equal values
    };
    [[nodiscard]] static bool is_value_match_subject(const TypeInfo& type);
    // A bare state slot alias is typed only here; anywhere else a slot is rejected.
    TypeInfo infer_match_subject_type(const ExprNode& subject,
                                      const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                      const std::unordered_map<std::string, TypeInfo>& local_bindings,
                                      const ResolvedStruct* handler_event,
                                      const PairScope* pair_scope) const;
    [[nodiscard]] std::optional<std::size_t> state_variant_of_pattern(const ExprNode& pattern,
                                                                      const SymbolId& state) const;
    // Binds a trait or variant arm's `as` alias to the matched trait's data.
    void bind_match_arm_alias(const MatchStmtArm& arm,
                              const ResolvedTrait& trait,
                              bool alias_in_scope,
                              std::unordered_map<std::string, TypeInfo>& arm_locals);
    void validate_state_match_arms(const MatchStmt& stmt,
                                   const TypeInfo& subject_type,
                                   const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                   const std::unordered_map<std::string, TypeInfo>& local_bindings,
                                   const ResolvedStruct* handler_event,
                                   const std::string& rule_name,
                                   const PairScope* pair_scope);
    [[nodiscard]] static std::string pattern_spelling(const ExprNode& pattern);
    // Every value an exhaustive match on this subject must cover; empty when none can be listed.
    [[nodiscard]] std::vector<std::string> match_domain(const TypeInfo& subject_type) const;
    [[nodiscard]] std::optional<PatternValue> match_pattern_value(const ExprNode& pattern) const;
    [[nodiscard]] bool check_match_pattern_type(const std::optional<PatternValue>& value,
                                                const TypeInfo& subject_type,
                                                const ExprNode& pattern) const;
    // Shared by the `match` statement and expression: pattern types, duplicates, `_` placement, exhaustiveness.
    void check_value_patterns(const std::vector<const ExprNode*>& patterns,
                              const TypeInfo& subject_type,
                              const SourceLocation& match_location) const;
    TypeInfo infer_if_expr_type(const IfExpr& if_expr,
                                const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                const std::unordered_map<std::string, TypeInfo>& local_bindings,
                                const ResolvedStruct* handler_event,
                                const PairScope* pair_scope) const;
    TypeInfo infer_match_expr_type(const MatchExpr& match_expr,
                                   const SourceLocation& location,
                                   const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                   const std::unordered_map<std::string, TypeInfo>& local_bindings,
                                   const ResolvedStruct* handler_event,
                                   const PairScope* pair_scope) const;
    void require_bool(const TypeInfo& type, const SourceLocation& location, const std::string& what) const;
    void check_duration_assignment(const VarAssign& assign, const TypeInfo& target, const TypeInfo& value) const;
    void report_constant_duration_mismatch(const TypeInfo& expected,
                                           const ExprNode& value,
                                           const SourceLocation& location) const;
    // Reports a value whose duration-ness differs from its slot's; true when it reported.
    bool report_duration_mismatch(const TypeInfo& expected,
                                  const TypeInfo& actual,
                                  const ExprNode& value,
                                  const SourceLocation& location) const;
    void report_entity_order(const BinaryExpr& comparison,
                             const SourceLocation& location,
                             const PairScope* pair_scope) const;
    TypeInfo infer_duration_binary_type(const BinaryExpr& binary,
                                        const TypeInfo& left,
                                        const TypeInfo& right,
                                        const SourceLocation& location) const;
    TypeInfo infer_duration_conversion_type(const CallExpr& call,
                                            const std::string& name,
                                            const SourceLocation& location,
                                            const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                            const std::unordered_map<std::string, TypeInfo>& local_bindings,
                                            const ResolvedStruct* handler_event,
                                            const PairScope* pair_scope) const;
    std::optional<TypeInfo> infer_duration_join_type(
        const CallExpr& call,
        const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
        const std::unordered_map<std::string, TypeInfo>& local_bindings,
        const ResolvedStruct* handler_event,
        const PairScope* pair_scope) const;
    // Folds one branch type into `result`; reports and returns false on a mismatch.
    bool unify_branch_type(TypeInfo& result,
                           TypeInfo type,
                           const SourceLocation& location,
                           const std::string& branches) const;

    // Shared by the 6 trait-override-assignment validation sites (template/entity
    // trait blocks, child archetypes, child overrides, template-backed entity
    // overrides, spawn statements, spawn expressions): given entries already known
    // to target a valid trait on their override site (or, when report_unknown_trait
    // is true, entries whose trait validity this call itself should check),
    // validates each assignment's field against the resolved trait and, when
    // check_self is set, rejects `self` usage. When provided is non-null, every
    // assigned field name is also recorded there for the caller's required-field
    // coverage check.
    void validate_trait_override_assignments(const std::vector<const ArchetypeTraitEntry*>& entries,
                                             const std::string& context_desc,
                                             bool check_self,
                                             bool report_unknown_trait,
                                             std::unordered_set<std::string>* provided = nullptr);

    // Phase 3: Dynamic ECS validations (dynamic-ecs-language change)
    void validate_template_unit_declarations(ProgramNode& program);
    void validate_template_use_cycles(ProgramNode& program);
    void flatten_template_compositions(ProgramNode& program);
    // Runs before flattening, so each body is checked as written.
    void validate_state_archetypes(const ProgramNode& program);
    void check_one_variant_per_state(const std::vector<ArchetypeTraitEntry>& traits, const std::string& owner);
    void collect_template_parameters(ProgramNode& program);
    void validate_template_applications(ProgramNode& program);
    void validate_template_arguments(const std::string& name,
                                     const TemplateArguments& arguments,
                                     const SourceLocation& location,
                                     const std::unordered_map<std::string, const ResolvedTrait*>& filters,
                                     const std::unordered_map<std::string, TypeInfo>& locals,
                                     const ResolvedStruct* event,
                                     const PairScope* pairs = nullptr) const;
    void validate_template_argument_purity(const ExprNode& expr) const;
    std::unordered_map<std::string, TypeInfo> template_value_scope(
        const std::unordered_map<std::string, TypeInfo>& locals) const;
    void validate_template_value_names(const ExprNode& expr,
                                       const std::unordered_map<std::string, const ResolvedTrait*>& filters,
                                       const std::unordered_map<std::string, TypeInfo>& locals,
                                       const ResolvedStruct* event,
                                       const PairScope* pairs = nullptr) const;
    void validate_template_backed_entity_overrides(ProgramNode& program);
    void validate_spawn_sites(ProgramNode& program);

    // Hierarchical entity templates (dsl-hierarchical-entity-templates)
    void validate_archetype_template_ref(const std::string& tmpl_ref,
                                         const SourceLocation& location,
                                         const std::string& owner_desc);
    void validate_child_archetypes(const std::vector<ChildArchetypeNode>& children,
                                   const std::string& archetype_kind,
                                   const std::string& archetype_name);
    void validate_child_override_tree(const std::vector<ChildOverrideNode>& overrides,
                                      const std::vector<ChildArchetypeNode>& base_children,
                                      const std::string& site_desc,
                                      bool allow_self);
    void validate_child_required_fields(const std::vector<ChildArchetypeNode>& children,
                                        const std::vector<ChildOverrideNode>& overrides,
                                        const std::string& site_desc,
                                        const SourceLocation& site_loc);
    void validate_hierarchical_entities(ProgramNode& program);
    void validate_declared_entity_parents(const ProgramNode& program);
    void validate_stmt_contexts(ProgramNode& program);
    void validate_trait_modifier_rules(ProgramNode& program);
    void validate_exclude_clause(const auto& node);

    // task 11.12: field access not allowed in rules with no filter clause
    void check_no_field_access(const std::vector<std::unique_ptr<StmtNode>>& stmts,
                               const std::string& rule_name,
                               std::unordered_set<std::string> locals);

    // Dynamic ECS helpers
    bool is_trait_declared(const std::string& name) const;
    bool resolve_archetype_template_use(const ArchetypeTemplateUseEntry& use,
                                        const std::string& archetype_kind,
                                        const std::string& archetype_name);
    bool local_non_template_symbol_exists(const std::string& name) const;
    bool imported_non_template_symbol_exists(const std::string& name) const;
    static bool imported_symbols_contain_non_template(const ImportedSymbols& symbols, const std::string& name);
    std::unordered_set<std::string> get_archetype_fields(const std::vector<ArchetypeTraitEntry>& traits) const;
    const ResolvedTrait* find_resolved_trait(const std::string& name) const;
    const ResolvedTrait* find_resolved_trait(const SymbolId& symbol) const;
    const ResolvedTrait* find_resolved_trait(const std::optional<SymbolId>& symbol,
                                             const std::string& fallback_name) const;
    const ResolvedFunc* find_resolved_func(const SymbolId& symbol) const;
    const ResolvedStruct* find_resolved_struct(const SymbolId& symbol) const;
    std::optional<SymbolId> resolve_struct_callee(const ExprNode& callee) const;
    void check_module_member_call(const CallExpr& call);
    void lower_struct_query_call(ExprNode& expr) const;
    // `R(x, y)` with `R` a relation becomes a RelationTestExpr.
    void lower_relation_test(ExprNode& expr) const;
    void validate_relation_test_contexts(const ProgramNode& program);
    [[nodiscard]] TypeInfo infer_relation_test_type(const RelationTestExpr& test,
                                                    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                                    const std::unordered_map<std::string, TypeInfo>& local_bindings,
                                                    const ResolvedStruct* handler_event,
                                                    const PairScope* pair_scope) const;
    TypeInfo infer_struct_construction_type(const CallExpr& call,
                                            const SourceLocation& location,
                                            const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                            const std::unordered_map<std::string, TypeInfo>& local_bindings,
                                            const ResolvedStruct* handler_event,
                                            const PairScope* pair_scope) const;
    const ResolvedStruct* find_resolved_event(const std::string& name) const;

    /// Shared by validateOrderByClause, validate_event_usage, and
    /// validate_text_format_calls: resolves a filter: clause's rich entries
    /// and backward-compat trait_names into a name/alias -> ResolvedTrait map.
    [[nodiscard]] std::unordered_map<std::string, const ResolvedTrait*> build_filter_bindings(
        const FilterClause& filter) const;
    // The filter's traits in `each:` order, the order codegen resolves a bare field name in.
    [[nodiscard]] std::vector<const ResolvedTrait*> filter_trait_order(const FilterClause& filter) const;
    // `on added T as x` binds x like a filter alias; `on removed T as old` binds a read-only T value.
    void bind_lifecycle_trigger_alias(const EventHandlerNode& handler,
                                      std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                      std::unordered_map<std::string, TypeInfo>& local_bindings) const;
    // Shared by validateOrderByClause(RuleNode)/validateOrderByClause(ExternRuleNode):
    // checks one order-by sort key's purity, resolves its expression type via
    // infer_expr_type (filter_bindings for a unary domain, pair_scope for a
    // pairs domain — exactly one of the two is non-empty/non-null per call),
    // and requires a scalar-comparable (int/float/bool) result.
    void validate_order_by_key(const SortKey& key,
                               const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                               const PairScope* pair_scope,
                               const std::string& rule_name,
                               const std::unordered_map<std::string, TypeInfo>& locals = {});
    // The unary-filter-domain body shared by both validateOrderByClause
    // overloads (RuleNode's pairs: branch has no ExternRuleNode equivalent, so
    // it stays out of this helper). Assumes order_by is already known non-empty.
    void validate_unary_order_by(const FilterClause& filter,
                                 const std::vector<SortKey>& order_by,
                                 const SourceLocation& location,
                                 const std::string& rule_name);
    bool report_unbound_sort_key_root(const SortKey& key,
                                      const std::string& spelling,
                                      const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                      const PairScope* pair_scope,
                                      const std::string& rule_name);
    TypeInfo infer_expr_type(const ExprNode& expr,
                             const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                             const std::unordered_map<std::string, TypeInfo>& local_bindings,
                             const ResolvedStruct* handler_event,
                             const PairScope* pair_scope = nullptr) const;
    // infer_expr_type's IdentExpr and MemberExpr arms, its two largest and
    // most branching cases.
    [[nodiscard]] std::optional<SymbolId> reference_argument(
        const ExprNode& arg,
        const ResolvedParam& param,
        const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
        const std::unordered_map<std::string, TypeInfo>& local_bindings) const;
    void check_reference_arguments(const CallExpr& call,
                                   const ResolvedFunc& function,
                                   const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                   const std::unordered_map<std::string, TypeInfo>& local_bindings) const;
    TypeInfo infer_ident_expr_type(const IdentExpr& ident,
                                   const SourceLocation& location,
                                   const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                   const std::unordered_map<std::string, TypeInfo>& local_bindings,
                                   const PairScope* pair_scope) const;
    TypeInfo infer_trait_access_type(const TraitAccessExpr& access,
                                     const std::vector<std::string>& fields,
                                     const SourceLocation& location,
                                     const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                     const std::unordered_map<std::string, TypeInfo>& local_bindings,
                                     const ResolvedStruct* handler_event,
                                     const PairScope* pair_scope) const;
    // `next_segment` is the enclosing member's name, so an entity_id access
    // diagnostic can name a two-segment trait (`tv.WorldTransform`).
    TypeInfo infer_member_expr_type(const MemberExpr& member,
                                    const SourceLocation& location,
                                    const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                    const std::unordered_map<std::string, TypeInfo>& local_bindings,
                                    const ResolvedStruct* handler_event,
                                    const PairScope* pair_scope,
                                    const std::string* next_segment = nullptr) const;
    // Walks trailing dotted segments (starting at `from_index`) from an
    // already-resolved starting type, applying vec2/vec3 x/y/z and color
    // r/g/b/a component access. Shared by infer_member_expr_type's pair-scope
    // chain resolution and its filter-alias/local chain resolution, so a
    // nested access like `p.pos.y` or `body.tf.WorldTransform.position.x`
    // resolves the same way regardless of which kind of binding it starts
    // from. Returns the unmodified start type when there are no trailing
    // segments to walk.
    [[nodiscard]] static TypeInfo descend_vector_color_members(TypeInfo start,
                                                                const std::vector<std::string>& segments,
                                                                std::size_t from_index);
    // Validates vec2(...)/vec3(...) constructor calls (1-argument splat or
    // 2-/3-argument component form, each argument float-typed) from
    // infer_expr_type's CallExpr arm. Returns nullopt when the callee isn't
    // vec2/vec3, so the caller falls through to its other CallExpr handling.
    std::optional<TypeInfo> infer_vector_constructor_call_type(
        const CallExpr& call,
        const SourceLocation& location,
        const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
        const std::unordered_map<std::string, TypeInfo>& local_bindings,
        const ResolvedStruct* handler_event,
        const PairScope* pair_scope) const;

    // Recognizes a ForeachStmt::iterable that is the range(begin, end, step=1)
    // intrinsic: a bare-identifier call, never a real function. When it matches,
    // validates the argument count (2 or 3) and that each argument is int-typed,
    // then returns true so the caller types the loop variable as int directly
    // instead of taking the generic list[T] iterable path. Returns false (no
    // validation performed) when iterable isn't a range(...) call, so the caller
    // falls through to the existing list[T] handling.
    bool validate_range_iterable(const ExprNode& iterable,
                                 const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                 const std::unordered_map<std::string, TypeInfo>& local_bindings,
                                 const ResolvedStruct* handler_event,
                                 const PairScope* pair_scope) const;

    /// Shared by validate_event_stmts's 4 command lambdas and
    /// validate_context_stmts's 3 command arms: if target_expr is present,
    /// infers its type and reports wrong_type_message unless it's entity_id
    /// (or still-unknown). No-op when target_expr is absent — callers that
    /// require an explicit target (e.g. inside a pair handler) check that
    /// themselves first.
    void require_optional_entity_id_target(const std::optional<std::unique_ptr<ExprNode>>& target_expr,
                                           const SourceLocation& location,
                                           const std::string& wrong_type_message,
                                           const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                           const std::unordered_map<std::string, TypeInfo>& locals,
                                           const ResolvedStruct* handler_event,
                                           const PairScope* pair_scope = nullptr);
    void require_entity_id_target(const ExprNode& target_expr,
                                  const SourceLocation& location,
                                  const std::string& wrong_type_message,
                                  const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                  const std::unordered_map<std::string, TypeInfo>& locals,
                                  const ResolvedStruct* handler_event,
                                  const PairScope* pair_scope = nullptr);

    /// Unknown-field and per-field type checks for a trait field block,
    /// reporting "... in <context_desc>" (e.g. "`set Foo`").
    void validate_trait_field_values(const std::vector<ResolvedField>& fields,
                                     const std::vector<FieldAssignment>& args,
                                     const std::string& context_desc,
                                     const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                     const std::unordered_map<std::string, TypeInfo>& locals,
                                     const ResolvedStruct* handler_event,
                                     const PairScope* pair_scope);

    // Whether `value` provably names an entity carrying link target `target`: a binding or `self`
    // that requires it, a named entity that declares it, a link to it, or a `best` over such a binding.
    [[nodiscard]] bool proves_link(const ExprNode& value,
                                   const SymbolId& target,
                                   const TypeInfo& inferred,
                                   const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                   const PairScope* pair_scope) const;
    [[nodiscard]] bool entity_carries(const SymbolId& entity, const SymbolId& trait) const;
    void report_unproven_link(const std::string& field, const SymbolId& target, const SourceLocation& location) const;
    [[nodiscard]] static std::optional<SymbolId> link_holder_of(
        const ExprNode& object,
        const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
        const PairScope* pair_scope);
    TypeInfo infer_link_read_type(const TraitAccessExpr& access,
                                  const TypeInfo& link,
                                  const std::vector<std::string>& fields,
                                  const SourceLocation& location,
                                  const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                  const std::unordered_map<std::string, TypeInfo>& local_bindings,
                                  const PairScope* pair_scope) const;
    // A row lives only while both ends carry their declared traits, so a read through an end always finds it.
    [[nodiscard]] std::optional<SymbolId> row_end_trait(const ExprNode& object, const PairScope* pair_scope) const;
    TypeInfo infer_row_end_read_type(const TraitAccessExpr& access,
                                     const SymbolId& end,
                                     const std::vector<std::string>& fields,
                                     const SourceLocation& location) const;
    // A unary rule that reads through a link of its own row skips holders whose link is lost.
    static void exclude_lost_link_holders(ProgramNode& program);
    // Every link field of each archetype trait entry is assigned a proven value.
    void validate_archetype_links(const ProgramNode& program);
    void validate_archetype_link_entries(const std::vector<ArchetypeTraitEntry>& entries,
                                         const std::string& context_desc,
                                         const std::unordered_set<SymbolId>& inherited);

    /// validate_trait_field_values plus required-field coverage, for blocks
    /// that construct the trait (`add`, `project`).
    void validate_trait_field_supply(const std::vector<ResolvedField>& fields,
                                     const std::vector<FieldAssignment>& args,
                                     const std::string& context_desc,
                                     const SourceLocation& required_field_location,
                                     const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                     const std::unordered_map<std::string, TypeInfo>& locals,
                                     const ResolvedStruct* handler_event,
                                     const PairScope* pair_scope);

    InferredHandlerContract infer_pair_handler_contract(const RuleNode& rule,
                                                        const EventHandlerNode& handler,
                                                        const PairScope& pair_scope) const;
    // handler-contracts: a write through the binding a provably-one `limit:`
    // made writable is an ordinary write — folded into `writes` and, since
    // contract writes are read/write capabilities, `reads` too. Every other
    // pair-binding assignment was already rejected by validate_event_stmts
    // and contributes nothing.
    void record_pair_binding_write(const VarAssign& node,
                                   const PairScope& pair_scope,
                                   InferredHandlerContract& contract) const;
    // A `reduce:` whose every aggregate is `first_hit` over one binding-to-binding
    // sweep, or `sum` over one binding-to-binding push-out.
    [[nodiscard]] static std::optional<SpatialJoinPlan> recognize_collider_reduce(const RuleNode& rule,
                                                                                const PairScope& pair_scope);
    // Read-only pattern-match over an already-validated
    // `where:` predicate list for a direct, unwrapped recognized overlap call
    // whose two shapes each read one distinct pair binding, or the equivalent
    // manual squared-distance-via-dot expression, else a first_hit sweep.
    // Without one, reports the linear-distance warning when a predicate compares
    // that distance between binding-rooted positions, and sets `distance_warned`.
    [[nodiscard]] static std::optional<SpatialJoinPlan> recognize_spatial_join(const RuleNode& rule,
                                                                               const PairScope& pair_scope,
                                                                               ErrorReporter& errors,
                                                                               bool& distance_warned);
    // A pair rule's equality join, when its `where:` has one.
    [[nodiscard]] std::optional<EqualityJoinPlan> recognize_equality_join(const RuleNode& rule,
                                                                          const PairScope& pair_scope) const;
    // Whether a top-level `==` of `where:` fixes the entity of `binding` by the other binding.
    [[nodiscard]] bool fixed_by_partner(const RuleNode& rule, const PairScope& pair_scope, std::size_t binding) const;
    [[nodiscard]] BindingOrder derive_binding_order(const RuleNode& rule,
                                                    const PairScope& pair_scope,
                                                    const HandlerContract& contract) const;
    // The one plan a pair pass enumerates its tuples by. A product may still be
    // bounded once the whole program is linked (finalize_pair_plans).
    [[nodiscard]] PairPlan plan_pair_pass(const RuleNode& rule,
                                          const PairScope& pair_scope,
                                          const HandlerContract& contract) const;
    // A row-stage `R(x, y)` test at `path` whose ends are the two entity bindings.
    [[nodiscard]] static std::optional<RelationRowsPlan> relation_rows_at(const RuleNode& rule,
                                                                          std::size_t predicate_index,
                                                                          const ExprPath& path);
    // The first row-stage `or` whose every branch has its own plan.
    [[nodiscard]] std::vector<UnionBranch> recognize_union(const RuleNode& rule,
                                                           const PairScope& pair_scope,
                                                           const RuleStaging& staging) const;
    [[nodiscard]] std::optional<GridRegionPlan> recognize_grid_region(const RuleNode& rule,
                                                                      const PairScope& pair_scope,
                                                                      const RuleStaging& staging) const;
    [[nodiscard]] std::optional<GridRegionPlan> grid_region_on(const RuleNode& rule,
                                                               const PairScope& pair_scope,
                                                               std::size_t region,
                                                               const std::vector<std::shared_ptr<const ExprNode>>& conjuncts) const;
    // Row-stage `where:` conjuncts, with calls to local pure bool functions inlined.
    [[nodiscard]] std::vector<std::shared_ptr<const ExprNode>> region_conjuncts(const RuleNode& rule,
                                                                                const RuleStaging& staging) const;
    // The body of a local `let`-and-`return` function applied to `call`'s arguments.
    [[nodiscard]] std::unique_ptr<ExprNode> inline_pure_call(const CallExpr& call) const;
    // The trait and `let` field of a value-compared type that `expr` reads
    // from `binding`, if it reads one.
    [[nodiscard]] std::optional<std::pair<SymbolId, const ResolvedField*>> member_key_field(
        const ExprNode& expr,
        std::size_t binding,
        const std::string& binding_name,
        const PairScope& pair_scope) const;
    // The key one `==` conjunct gives the indexed binding, if either side is its let field.
    [[nodiscard]] std::optional<EqualityJoinKey> equality_key(const BinaryExpr& equality,
                                                              const ExprPath& conjunct,
                                                              std::size_t predicate_index,
                                                              std::size_t indexed_binding,
                                                              const std::string& indexed_name,
                                                              const PairScope& pair_scope) const;
    // The keys of each branch of the `or` at `path`; nullopt when a branch has
    // no key or holds a nested `or`.
    [[nodiscard]] std::optional<std::vector<std::vector<EqualityJoinKey>>> branch_keys(
        const ExprNode& predicate,
        const ExprPath& path,
        std::size_t predicate_index,
        std::size_t indexed_binding,
        const std::string& indexed_name,
        const PairScope& pair_scope) const;

    // A pair-binding trait path: its binding plus the trait identity and fields.
    struct SpatialJoinResolvedArg {
        std::string binding_name;
        std::vector<std::string> segments;
        std::size_t binding_index = 0;
    };
    [[nodiscard]] static std::optional<SpatialJoinResolvedArg> resolve_spatial_join_arg(const ExprNode& arg,
                                                                                        const PairScope& pair_scope);
    // One `where:` predicate's recognition attempt: matches recognize_spatial_join's
    // shape/eligibility checks against a single call, independent of its
    // position in the predicate list (recognize_spatial_join fills in
    // matched_predicate_index once a match is found).
    struct SpatialJoinMatch {
        SpatialJoinDimension dimension = SpatialJoinDimension::Flat2D;
        SpatialShape left;
        SpatialShape right;
    };
    [[nodiscard]] static std::optional<SpatialJoinMatch> try_recognize_spatial_predicate(const CallExpr& call,
                                                                                         const PairScope& pair_scope);
    [[nodiscard]] static std::optional<SpatialJoinMatch> try_recognize_touching(const CallExpr& call,
                                                                               const PairScope& pair_scope);

    // A resolved pair of a BinaryExpr's two operands (subtraction for a
    // position delta, addition for a radius sum), each resolved the same way
    // as an ordinary spatial-join argument (resolve_spatial_join_arg).
    struct SpatialJoinOperandPair {
        SpatialJoinResolvedArg first;
        SpatialJoinResolvedArg second;
    };
    [[nodiscard]] static bool spatial_join_resolved_args_equal(const SpatialJoinResolvedArg& lhs,
                                                               const SpatialJoinResolvedArg& rhs);
    [[nodiscard]] static bool spatial_join_operand_pairs_equal(const SpatialJoinOperandPair& lhs,
                                                               const SpatialJoinOperandPair& rhs);
    // Resolves `expr` as a `BinaryExpr` with operator `op` whose two operands
    // are each a pair-binding-rooted member chain. Shared by the manual
    // dot-product matcher below (subtraction deltas, radius sums) and the
    // unaccelerated-distance diagnostic (radius sums).
    [[nodiscard]] static std::optional<SpatialJoinOperandPair>
    resolve_spatial_join_operand_pair(const ExprNode& expr, const std::string& op, const PairScope& pair_scope);

    // Manual-expression counterpart to try_recognize_spatial_predicate: a
    // `<`/`<=` comparison of `dot(delta, delta)` against a squared,
    // binding-rooted radius sum, built from the same dot/subtract/add/
    // multiply primitives circles_overlap/spheres_overlap use internally.
    [[nodiscard]] static std::optional<SpatialJoinMatch> try_recognize_manual_distance_predicate(
        const BinaryExpr& comparison,
        const PairScope& pair_scope);

    // Emits a warning diagnostic when `predicate` calls the unaccelerated
    // linear-distance function (vec2/vec3 `distance`) between two
    // pair-binding-rooted positions, compared against a binding-rooted radius
    // sum -- the exact unrecognized shape that motivated this diagnostic.
    // Meaningful only for a predicate that neither try_recognize_spatial_predicate
    // nor try_recognize_manual_distance_predicate matched. Returns whether it warned.
    [[nodiscard]] static bool check_unaccelerated_distance_predicate(const ExprNode& predicate,
                                                       const PairScope& pair_scope,
                                                       ErrorReporter& errors);
    void validate_spawn_stmts(const std::vector<std::unique_ptr<StmtNode>>& stmts, const std::string& context_name);
    void validate_spawn_exprs(const std::vector<std::unique_ptr<StmtNode>>& stmts, const std::string& context_name);
    void validate_spawn_expr(const SpawnExpr& spawn, const SourceLocation& location);
    void validate_context_stmts(const std::vector<std::unique_ptr<StmtNode>>& stmts,
                                const std::string& context_name,
                                bool in_rule_handler);
    void validate_trait_default_values(ProgramNode& program);
    void validate_bounded_fields(ProgramNode& program);
    ResolvedField* find_resolved_field(const std::string& trait, const std::string& field);
    void validate_trait_dimensions(ProgramNode& program);
    void extract_cell_domains(ProgramNode& program);
    [[nodiscard]] std::unordered_map<std::string, const ResolvedTrait*> retained_cell_bindings(const RuleNode& rule) const;
    bool valid_cell_group(const RuleNode& rule) const;
    [[nodiscard]] static std::optional<TypeInfo> cell_alias_member_type(const ResolvedTrait& trait,
                                                                       const std::string& member);
    [[nodiscard]] bool reads_cell_coordinate(const SymbolId& trait, const std::string& member) const;
    void validate_cell_rules(ProgramNode& program);
    void validate_cell_rule(RuleNode& rule);
    void validate_cell_pair_bound(RuleNode& rule);
    void reject_cell_values(const RuleNode& rule);
    void reject_pair_self(const RuleNode& rule) const;
    void prove_rest_law(RuleNode& rule);
    [[nodiscard]] const TraitNode* find_local_trait_node(const SymbolId& trait) const;
    static void collect_rest_fields(RuleNode& rule, const ResolvedTrait& trait);
    [[nodiscard]] std::string rest_guard_suggestion(const RuleNode& rule,
                                                    const std::unordered_map<std::string, const ExprNode*>& defaults) const;
    void extract_cell_rows(RuleNode& rule);
    void extract_cell_pairs(RuleNode& rule);
    [[nodiscard]] const ResolvedTrait* dimensioned_trait(const std::optional<SymbolId>& trait) const;
    [[nodiscard]] bool valid_cell_source(const FilterEntry& entry, const std::string& binding) const;
    [[nodiscard]] std::unordered_map<std::string, const FilterEntry*> carrier_aliases(const RuleNode& rule) const;
    [[nodiscard]] std::optional<std::pair<SymbolId, std::string>> selected_carrier(
        const std::string& spelling, const std::unordered_set<std::string>& shadowed) const;
    [[nodiscard]] bool move_short_form_key(TraitAccessExpr& access,
                                           const std::string& spelling,
                                           const SourceLocation& location,
                                           const std::unordered_set<std::string>& shadowed,
                                           NamedAccessContext context);
    void check_carrier_alias_members(const RuleNode& rule) const;
    bool resolve_cell_short_form(TraitAccessExpr& access,
                                 const SourceLocation& location,
                                 const std::unordered_set<std::string>& shadowed,
                                 NamedAccessContext context);
    bool resolve_self_cell_access(TraitAccessExpr& access);
    void reject_cell_field_values(const ResolvedTrait& trait, const std::vector<FieldAssignment>& values) const;
    void reject_cell_field_value(const ResolvedTrait& trait, const std::string& field, const SourceLocation& location) const;
    [[nodiscard]] std::vector<SymbolId> self_cell_traits(const RuleNode& rule) const;
    // A cell target's dimension values are ordinary expressions.
    template <typename S>
    static void resolve_target_cell_keys(S& statement, const std::function<void(ExprNode&)>& resolve_expr) {
        if constexpr (requires { statement.target; }) {
            if (auto target = statement.target == nullptr ? std::nullopt : trait_field_path(*statement.target)) {
                for_each_cell_key(*target->first, resolve_expr);
            }
        }
    }
    void check_cell_access(const TraitAccessExpr& access,
                           const std::vector<std::string>& fields,
                           const SourceLocation& location,
                           const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                           const std::unordered_map<std::string, TypeInfo>& local_bindings,
                           const ResolvedStruct* handler_event,
                           const PairScope* pair_scope) const;
    void validate_trait_dimension_shape(TraitNode& trait, ResolvedTrait& resolved);
    void validate_cell_fields(const TraitNode& trait, const ResolvedTrait& resolved);
    void validate_field_range(TraitNode& trait, FieldNode& field);
    void validate_field_clamp(const TraitNode& trait, FieldNode& field);
    std::optional<ResolvedClampBound> resolve_clamp_bound(ExprNode& bound,
                                                          const TraitNode& trait,
                                                          const ResolvedField& field,
                                                          const std::string& context);
    bool is_clamp_constant(ExprNode& bound);
    bool validate_range_bound(ExprNode& bound,
                              const TraitNode& trait,
                              const std::string& field_name,
                              std::vector<SymbolId>& containers);
    bool validate_range_ident(IdentExpr& ident,
                              const ExprNode& bound,
                              const TraitNode& trait,
                              const std::string& context);
    bool reject_range_bound(const ExprNode& bound, const std::string& context, const std::string& reason);
    bool validate_container_read(TraitAccessExpr& access,
                                 const std::string& member,
                                 const TraitNode& trait,
                                 const std::string& context,
                                 std::vector<SymbolId>& containers);
    bool resolve_const_ident(IdentExpr& ident) const;
    bool resolve_input_ident(IdentExpr& ident) const;
    bool resolve_input_member(MemberExpr& member, const std::unordered_set<std::string>& shadowed) const;
    bool resolve_const_member(MemberExpr& member, const std::unordered_set<std::string>& shadowed) const;
    bool resolve_asset_member(MemberExpr& member, const SymbolId& asset) const;
    bool resolve_phase_dt(MemberExpr& member, const std::unordered_set<std::string>& shadowed) const;
    [[nodiscard]] bool phase_is_periodic(const SymbolId& phase) const;
    void resolve_declaration_const_refs(ProgramNode& program);
    void resolve_const_refs(ExprNode& expr) const;
    void resolve_const_refs(std::vector<FieldAssignment>& fields) const;
    void resolve_const_refs(std::vector<ArchetypeTraitEntry>& traits) const;
    void resolve_const_refs(std::vector<ArchetypeTemplateUseEntry>& uses) const;
    void resolve_const_refs(std::vector<ChildOverrideNode>& overrides) const;
    void resolve_const_refs(std::vector<ChildArchetypeNode>& children) const;
    std::vector<std::string> const_dependencies(const ConstAssignment& assignment) const;
    std::vector<ConstAssignment*> order_constants(ProgramNode& program);
    void order_and_type_constants(ProgramNode& program);
    void refine_glsl_portability(const ProgramNode& program);
    void mark_fragment_only_funcs(const ProgramNode& program, const StageTranslationLookups& lookups);
    struct AssetRead {
        std::string id;
        TypeKind kind = TypeKind::Unknown;
    };
    // The asset a name or a qualified name reads.
    [[nodiscard]] std::optional<AssetRead> read_asset(const ExprNode& read) const;
    TypeInfo constant_type(const ConstAssignment& assignment);
    bool validate_const_expression(const ExprNode& expr, const std::string& context, bool whole_value);
    bool reject_const(const SourceLocation& location, const std::string& context, const std::string& reason);
    bool validate_const_expressions(const std::vector<std::unique_ptr<ExprNode>>& values,
                                    const std::string& context,
                                    bool whole_values);
    bool validate_const_ident(const IdentExpr& ident, const SourceLocation& location, const std::string& context);
    bool validate_const_call(const CallExpr& call, const SourceLocation& location, const std::string& context);
    bool validate_const_member(const MemberExpr& member, const SourceLocation& location, const std::string& context);
    TypeInfo find_const_type(const SymbolId& symbol) const;
    const ResolvedConst* find_resolved_const(const SymbolId& symbol) const;
    bool const_is_glsl_portable(const ExprNode& value, const TypeInfo& type) const;
    bool call_is_glsl_translatable(const CallExpr& call) const;
    void check_stage_constant(const SymbolId& symbol, const SourceLocation& location, const char* stage_desc) const;
    TypeInfo infer_value_member_type(const MemberExpr& member,
                                     const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                     const std::unordered_map<std::string, TypeInfo>& local_bindings,
                                     const ResolvedStruct* handler_event,
                                     const PairScope* pair_scope,
                                     const std::string* next_segment) const;

    // Phase 4: Build dependency graph
    void build_dependency_graph(ProgramNode& program);
    // build_dependency_graph's 3 per-declaration-kind branches, one per
    // Declaration alternative it handles.
    void collect_phase_plan(const PhaseNode& phase, std::size_t declaration_index);
    void collect_rule_dependency(const RuleNode& rule, std::size_t declaration_index);
    // A drawing rule is one `render` node whose contract holds both stages' reads.
    void collect_drawing_rule_dependency(const RuleNode& rule, std::size_t declaration_index);
    void collect_extern_rule_dependency(const ExternRuleNode& rule, std::size_t declaration_index);
    void collect_rule_deps(const std::vector<std::unique_ptr<StmtNode>>& stmts, RuleDependency& dep);

    using LocalNames = std::unordered_set<std::string>;

    // Shared AST-walking core for infer_regular_handler_contract and
    // infer_pair_handler_contract: walks a handler body accumulating
    // commands/effects/emits/reads-via-MatchStmt identically for both,
    // delegating the two points where the callers genuinely differ — how a
    // read resolves off an identifier/member-chain expression, and what a
    // `VarAssign`/`project` statement does — to the supplied hooks.
    // resolve_read(expr, locals) is checked first in visit_expr; returning
    // true means "fully handled, stop" (matching each caller's own
    // short-circuit shape), false falls through to the shared per-kind walk
    // (where IdentExpr is a no-op and MemberExpr falls back to visiting the
    // object). handle_var_assign(node, locals) runs after node.value has
    // already been visited for reads. on_project_trait(trait, target) runs for a
    // resolved `project` statement's trait id.
    void walk_handler_body(const std::vector<std::unique_ptr<StmtNode>>& body,
                           LocalNames handler_locals,
                           InferredHandlerContract& contract,
                           const std::function<bool(const ExprNode&, const LocalNames&)>& resolve_read,
                           const std::function<void(const VarAssign&, const LocalNames&)>& handle_var_assign,
                           const std::function<void(const SymbolId&, const EntityTarget&)>& on_project_trait) const;

    bool walk_aliased_arm(const MatchStmt& match,
                          const MatchStmtArm& arm,
                          const LocalNames& locals,
                          InferredHandlerContract& contract,
                          const std::function<bool(const ExprNode&, const LocalNames&)>& resolve_read,
                          const std::function<void(const VarAssign&, const LocalNames&)>& handle_var_assign,
                          const std::function<void(const SymbolId&, const EntityTarget&)>& on_project_trait) const;
    // `add S.V` and `remove S` may replace any variant, so they write the slot and every variant.
    void record_state_writes(HandlerContract& contract, const std::optional<SymbolId>& trait, bool own_row) const;
    // The variants an `add` of `variant` can move its entity out of; empty unless `variant` is a state variant.
    [[nodiscard]] std::vector<TransitionSource> transition_sources(const SymbolId& variant,
                                                                   std::span<const SymbolId> required,
                                                                   std::span<const SymbolId> excluded,
                                                                   const std::vector<std::string>* arm_variants,
                                                                   const SourceLocation& location) const;
    // Merges `sources` into the contract's `add` of `variant`, in declaration order.
    void record_transition_sources(HandlerContract& contract,
                                   const SymbolId& variant,
                                   const std::vector<TransitionSource>& sources) const;

    // walk_handler_body's per-expression half, callable on its own. An
    // `order by:` sort key is a bare expression with no enclosing statement,
    // so folding its reads into a contract means walking exactly this — the
    // same traversal, the same resolve_read hook — rather than a second
    // order-by-specific walker (dsl-rule-order-by contract folding).
    void walk_expression_reads(const ExprNode& expr,
                               const LocalNames& locals,
                               HandlerContract& contract,
                               const std::function<bool(const ExprNode&, const LocalNames&)>& resolve_read) const;
    void walk_reference_argument(const ExprNode& arg,
                                 const ResolvedParam& param,
                                 const LocalNames& locals,
                                 HandlerContract& contract,
                                 const std::function<bool(const ExprNode&, const LocalNames&)>& resolve_read) const;
    void derive_parameter_reads(const ProgramNode& program);
    // Folds every rule clause expression's reads into `contract`, and keeps the
    // own reads of each `where:` predicate checked between invocations in
    // `contract.clause_reads` for staging.
    void walk_clause_reads(const RuleNode& rule,
                           const LocalNames& locals,
                           InferredHandlerContract& contract,
                           const std::function<bool(const ExprNode&, const LocalNames&)>& resolve_read) const;
    // Records a resolved named or pair trait read; false when `access` is unresolved.
    bool record_trait_access_read(HandlerContract& contract,
                                  const TraitAccessExpr& access,
                                  const std::vector<std::string>& fields,
                                  const ExprNode& site) const;

    // The two contract mutations walk_expression_reads and walk_handler_body's
    // statement half both perform, shared so a `spawn`/`destroy` reached
    // through either produces one identical entry.
    // An Add or Set without `patched` assigns every field; `entity` is unset only for Spawn.
    static InferredHandlerCommand& add_contract_command(HandlerContract& contract,
                                                        HandlerCommandKind kind,
                                                        std::optional<SymbolId> target,
                                                        std::optional<EntityTarget> entity,
                                                        const FieldAccess& patched = all_fields());
    static void add_row_command(HandlerContract& contract,
                                const SymbolId& relation,
                                const FieldAccess& fields,
                                const SureEnds& sure);
    // Whether the pair binding `name`, or that end of the row it binds, has `trait` in every run.
    [[nodiscard]] bool binding_carries(const HandlerContract& contract,
                                       const std::string& name,
                                       std::optional<bool> from_endpoint,
                                       const SymbolId& trait) const;
    [[nodiscard]] bool surely_carries(const HandlerContract& contract,
                                      const ExprNode& entity,
                                      const LocalNames& locals,
                                      const SymbolId& trait) const;
    // `Spawn` is a `spawn` statement or expression.
    template <typename Spawn>
    void add_spawn_command(HandlerContract& contract, const Spawn& spawn) const;
    [[nodiscard]] bool names_parent_link(const std::vector<ArchetypeTraitEntry>& entries) const;
    [[nodiscard]] bool names_parent_link(const std::vector<ChildOverrideNode>& children) const;
    void add_contract_call_effects(HandlerContract& contract, const std::optional<SymbolId>& callee) const;

    // `second_stage`, when given, is a drawing rule's other stage handler, read into the same contract.
    InferredHandlerContract infer_regular_handler_contract(const RuleNode& rule,
                                                           const EventHandlerNode& handler,
                                                           const EventHandlerNode* second_stage = nullptr) const;
    void fold_when_clause_named_reads(const RuleNode& rule, HandlerContract& contract) const;

    // Phase 3: std.text.format validation
    bool is_std_text_format_callee(const ExprNode& callee) const;

    // Phase 3: query expression helpers
    std::optional<std::string> get_query_func_name(const ExprNode& callee) const;
    std::optional<std::pair<std::string, std::string>> get_query_module_and_func(const ExprNode& callee) const;
    void validate_query_named_args(const QueryCallExpr& qcall,
                                   const std::string& func_name,
                                   const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                   const std::unordered_map<std::string, TypeInfo>& local_bindings,
                                   const ResolvedStruct* handler_event) const;
    void validate_text_format_calls(ProgramNode& program);
    void validate_text_format_in_stmts(const std::vector<std::unique_ptr<StmtNode>>& stmts,
                                       const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                       const std::unordered_map<std::string, TypeInfo>& local_bindings,
                                       const ResolvedStruct* handler_event);
    void validate_text_format_in_expr(const ExprNode& expr,
                                      const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                      const std::unordered_map<std::string, TypeInfo>& local_bindings,
                                      const ResolvedStruct* handler_event);
    void validate_one_text_format_call(const CallExpr& call,
                                       const SourceLocation& loc,
                                       const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings,
                                       const std::unordered_map<std::string, TypeInfo>& local_bindings,
                                       const ResolvedStruct* handler_event);

    // Phase 5: after: validation
    void validate_after_clauses(ProgramNode& program);
    void validate_group_declarations(ProgramNode& program);
    void resolve_group_after(const GroupNode& group);
    void synthesize_keep_handlers(ProgramNode& program);
    void validate_keep_clause(const RuleNode& rule);
    void reject_keep_rule_clauses(const RuleNode& rule);
    // The form-specific recipient checks; false when the clause can't be checked further.
    bool validate_keep_recipient(const RuleNode& rule);
    void validate_keep_values(const RuleNode& rule, const ResolvedTrait& trait);
    void reject_unused_reducers(const RuleNode& rule);
    void check_default_free_reads(const RuleNode& rule);
    void validate_count_reducer(ReducerDecl& reducer, const RuleNode& rule, const PairScope* row_scope);
    void validate_best_reducer(ReducerDecl& reducer, const RuleNode& rule, const PairScope* row_scope);
    void add_keep_effects(const RuleNode& rule, InferredHandlerContract& contract);
    // Local keep clauses: table -> keeping rule's name, and every (rule, table) pair.
    struct KeepClauses {
        std::unordered_map<TableRef, std::string> keepers;
        std::vector<std::pair<SymbolId, TableRef>> rule_tables;
    };
    void validate_kept_traits(ProgramNode& program);
    KeepClauses collect_keep_clauses(const ProgramNode& program);
    void reject_one_on_kept_relations(const ProgramNode& program, const KeepClauses& clauses);
    [[nodiscard]] std::optional<std::string> keeper_of(const KeepClauses& clauses, const TableRef& table) const;
    void check_kept_trait_handlers(const KeepClauses& clauses);
    void check_kept_trait_archetype(const KeepClauses& clauses,
                                    const std::vector<ArchetypeTraitEntry>& traits,
                                    const std::vector<ChildArchetypeNode>& children,
                                    const std::string& owner);
    void check_keep_dependency_loops(const ProgramNode& program, const KeepClauses& clauses);
    void record_module_imports();
    void push_explicit_edge(const HandlerIdentity& before, const HandlerIdentity& after, ScheduleEdgeKind kind);
    void add_rule_level_edges(const SymbolId& rule,
                              const std::vector<SymbolId>& after_rules,
                              const std::vector<SymbolId>& before_rules,
                              const std::unordered_set<SymbolId>& local_rule_ids);
    void record_rule_group_facts(const SymbolId& rule,
                                 const ResolvedRuleOrdering& ordering,
                                 const SourceLocation& location);
    // Resolves and validates one rule's group:/after:/before: clauses into rule.resolved_ordering.
    template <typename Rule>
    void resolve_rule_ordering(Rule& rule);
    struct RuleOrderingSubject {
        std::string name;
        SymbolId rule;
        SourceLocation location;
        std::optional<SymbolId> group;
        std::vector<SymbolId> handled_phases;
    };
    std::optional<SymbolId> resolve_rule_group_membership(const RuleOrderingSubject& subject, const std::string& ref);
    void resolve_ordering_clause(const RuleOrderingSubject& subject,
                                 const std::vector<std::string>& refs,
                                 const char* clause,
                                 std::vector<SymbolId>& rules,
                                 std::vector<SymbolId>& groups);
    bool report_missing_group_phase_handler(const RuleOrderingSubject& subject,
                                            const SymbolId& group,
                                            const std::string& spelling,
                                            const char* verb);
    std::optional<SymbolId> resolve_ordering_ref(const std::string& ref, const SourceLocation& loc, const char* clause);
    std::optional<SymbolId> resolve_group_membership_ref(const std::string& ref, const SourceLocation& loc);
    bool report_private_group(const std::string& ref, const SourceLocation& loc);
    [[nodiscard]] const GroupDeclaration* find_group_declaration(const SymbolId& group) const;

    // Helpers
    bool is_known_type(const std::string& name) const;

    /// Validate one filter entry against local traits and imports.
    /// Sets out_simple_name to the unqualified trait name on success.
    bool resolve_filter_entry(const FilterEntry& entry, std::string& out_simple_name);

    /// Shared by validate_rule_filters's RuleNode/ExternRuleNode branches:
    /// validates a filter: clause's traits (rich entries, or the
    /// backward-compat simple trait_names list), reporting "<owner_desc>
    /// filters on unknown trait '...'" for any that don't resolve.
    void validate_filter_clause_traits(FilterClause& filter, const std::string& owner_desc);

    /// Resolve a trait reference (dotted or simple) to its canonical ID.
    /// Reports an error and returns "" on failure.
    std::string resolve_trait_ref_to_canonical(const std::string& ref, const SourceLocation& loc);
    std::optional<SymbolId> try_resolve_trait_ref_to_symbol(const std::string& ref) const;
    // `S` names a state's slot where a filter, exclude or remove accepts it.
    std::optional<SymbolId> try_resolve_trait_or_slot_ref(const std::string& ref) const;
    std::optional<SymbolId> try_resolve_state_ref(const std::string& ref) const;
    [[nodiscard]] const ResolvedState* find_resolved_state(const SymbolId& state) const;
    // The state a variant or slot trait belongs to; null for any other trait.
    [[nodiscard]] const ResolvedState* state_of_trait(const std::optional<SymbolId>& trait) const;
    /// Resolve an event reference (dotted or simple) to its canonical SymbolId.
    /// Returns nullopt if the event is not found.
    std::optional<SymbolId> try_resolve_event_ref_to_symbol(const std::string& ref) const;

    /// Resolve a phase reference (dotted or simple) to its canonical SymbolId.
    std::optional<SymbolId> try_resolve_phase_ref_to_symbol(const std::string& ref) const;

    /// Resolve a regular or external handler trigger and preserve its semantic kind.
    std::optional<ResolvedHandlerTrigger> try_resolve_handler_trigger(const std::string& ref) const;
    [[nodiscard]] std::optional<ResolvedHandlerTrigger> try_resolve_lifecycle_trigger(
        const EventHandlerNode& handler) const;

    /// Return whether a canonical event symbol has runtime-only external provenance.
    [[nodiscard]] bool is_external_event(const SymbolId& symbol) const;

    /// Return phase-analysis metadata by canonical identity.
    [[nodiscard]] const std::vector<ResolvedField>* find_event_fields(const SymbolId& symbol) const;
    [[nodiscard]] const ResolvedPhase* find_local_phase(const SymbolId& symbol) const;
    [[nodiscard]] const ImportedPhase* find_imported_phase(const SymbolId& symbol) const;
    [[nodiscard]] const std::vector<ResolvedField>* find_phase_fields(const SymbolId& symbol) const;

    /// Resolve a rule name to its canonical SymbolId.
    std::optional<SymbolId> try_resolve_rule_ref_to_symbol(const std::string& ref) const;

    /// Resolve a rule name in an after: clause to its canonical SymbolId.
    std::optional<SymbolId> resolve_rule_after_ref_to_symbol(
        const std::string& ref,
        const SourceLocation& loc,
        const std::unordered_set<std::string>& local_rule_names) const;
    std::string resolve_rule_after_ref(const std::string& ref, const SourceLocation& loc, const char* clause);

    /// Resolve a template/entity reference to its canonical SymbolId.
    std::optional<SymbolId> try_resolve_template_ref_to_symbol(const std::string& ref) const;

    /// Resolve a func reference to its canonical SymbolId.
    std::optional<SymbolId> try_resolve_func_ref_to_symbol(const std::string& ref) const;

    // ── Unified name resolution (design D1/D2/D4) ───────────────────────────
    /// Kind-filtered optional-mode wrapper over resolve_name: the shared
    /// implementation of the per-kind try_resolve_*_to_symbol resolvers
    /// (task 3.1). Trailing member segments mean the reference does not name
    /// a module-scope declaration, so they yield nullopt.
    std::optional<SymbolId> try_resolve_ref_of_kind(const std::string& ref,
                                                    std::initializer_list<SymbolKind> kinds) const;
    /// Resolve dotted segments with fixed precedence: module qualifiers (alias
    /// or canonical module path, longest dotted prefix first), then module-local
    /// declarations, then the std.core prelude. Optional-returning probe form.
    std::optional<ResolvedRef> resolve_name(const std::vector<std::string>& segments) const;
    /// Required form: like resolve_name but reports a diagnostic (with a
    /// qualified-spelling suggestion where possible) when resolution fails.
    std::optional<ResolvedRef> resolve_name_required(const std::vector<std::string>& segments,
                                                     const SourceLocation& loc);
    /// Find an imported module by alias or canonical module path.
    const ImportedSymbols* find_imported_module(const std::string& qualifier_or_canonical) const;
    /// Cross-kind symbol lookup within one imported module's pub exports.
    static std::optional<SymbolId> lookup_imported_symbol(const ImportedSymbols& syms, const std::string& name);
    /// Cross-kind lookup among this module's own declarations.
    std::optional<SymbolId> lookup_local_symbol(const std::string& name) const;
    /// Resolve a call/query callee expression to a func symbol via
    /// resolve_name on its chain segments (design D7). Optional-mode: non-func
    /// results and computed callees yield nullopt.
    std::optional<SymbolId> resolve_callee_symbol(const ExprNode& callee) const;
    /// Enum record lookup by resolved identity (local or imported).
    const ResolvedEnum* find_resolved_enum(const SymbolId& symbol) const;
    /// Resolve/validate an enum member chain on a MemberExpr (design D3).
    void resolve_enum_member_expr(MemberExpr& member, const SourceLocation& loc);
    /// Task 1.5: required-mode validation of input declaration properties.
    void validate_input_decl_props(const InputDeclNode& node);

    ErrorReporter& errors_;
    DecoratedProgram result_;
    ModuleImports imports_;
    bool current_module_is_stdlib_ = false;
    std::string current_module_name_;
    ModuleId current_module_id_;

    // Known type names (populated during Phase 1)
    std::unordered_set<std::string> struct_names_;
    std::unordered_set<std::string> enum_names_;
    std::unordered_set<std::string> trait_names_;
    std::unordered_set<std::string> event_names_;
    std::unordered_set<std::string> phase_names_;
    std::unordered_set<std::string> func_names_;
    std::unordered_set<std::string> rule_names_;
    // const name -> its declared initializer; also doubles as the const-name
    // membership set (local_non_template_symbol_exists), for
    // limit_count_is_provably_one.
    std::unordered_map<std::string, const ExprNode*> const_initializers_;
    std::unordered_map<std::string, SymbolId> module_scope_symbols_;

    // Asset and input declaration tracking (dsl-spec-new-features)
    // Maps identifier name → resolved TypeKind (e.g., "PlayerMesh" → MeshId)
    std::unordered_map<std::string, TypeKind> asset_decl_types_;
    // Maps identifier name → InputButton or InputAxis

    // For recursion detection
    std::unordered_map<std::string, std::unordered_set<std::string>> call_graph_;

    // ── Dynamic ECS tracking (dynamic-ecs-language change) ──────────────────
    // Separate sets for templates vs entities (spawn only works on templates)
    std::unordered_set<std::string> template_names_;
    std::unordered_set<std::string> entity_names_;
    // This module's function declarations, for planning-only inlining.
    std::unordered_map<std::string, const FuncNode*> func_nodes_;
    // Local entities with their composed trait sets, filled after template flattening.
    std::unordered_map<std::string, ImportedEntity> named_entities_;
    // The rule whose handler or clause is being validated; reads its `best` reducers for link proofs.
    const RuleNode* link_rule_ = nullptr;

    // Module names/aliases declared via `use` (for `load` reachability check)
    std::unordered_set<std::string> use_names_;

    // Archetype trait entries: archetype_name → nested trait entries list
    std::unordered_map<std::string, const std::vector<ArchetypeTraitEntry>*> archetype_traits_;

    // Flattened child archetype trees: archetype_name → flattened children
    // (dsl-hierarchical-entity-templates)
    std::unordered_map<std::string, const std::vector<ChildArchetypeNode>*> archetype_children_;

    // Template required fields (var with no default and not in config):
    // template_name → set of field names that must be provided at spawn site
    std::unordered_map<std::string, std::unordered_set<std::string>> template_required_fields_;

    // Event declarations as struct-like field maps for emit payload validation.
    std::unordered_map<std::string, ResolvedStruct> event_structs_;

    // Loop variables in scope, innermost last; they keep their own read-only diagnostic.
    std::vector<std::string> foreach_variables_;

    // The current rule handler's filter traits; a bare field name writes the first that declares it.
    std::vector<const ResolvedTrait*> bare_field_traits_;
    // The bare `binding[T]` or `Entity[T]` being resolved as a func argument, which needs no field.
    const TraitAccessExpr* whole_access_argument_ = nullptr;
    bool reference_arguments_checked_             = true;

    // Expressions are typed more than once; report each entity_id read once.
    mutable std::set<std::tuple<std::string, int, int>> reported_entity_id_reads_;
    template <typename S, typename ResolveTrait, typename ResolveChildren>
    void resolve_command_references(S& s,
                                    const std::function<void(ExprNode&)>& resolve_expr,
                                    const ResolveTrait& resolve_trait_entry,
                                    const ResolveChildren& resolve_child_overrides);
    template <typename E>
    void resolve_named_expression(E& e, const std::unordered_set<std::string>& shadowed, NamedAccessContext context);
    template <typename S>
    void resolve_named_statement(S& s, std::unordered_set<std::string>& shadowed, NamedAccessContext context);

    std::optional<TypeInfo> infer_symbol_member_type(const SymbolId& symbol,
                                                     const TypeInfo& local_type,
                                                     const MemberExpr& member,
                                                     const SourceLocation& location,
                                                     const ResolvedStruct* handler_event) const;
    TypeInfo infer_named_struct_member_type(const std::string& type_name, const MemberExpr& member) const;
    std::optional<TypeInfo> infer_pair_member_type(const std::vector<std::string>& chain,
                                                   const SourceLocation& location,
                                                   const PairScope& pair_scope) const;

    const ResolvedTrait* find_qualified_trait(const std::string& name, std::size_t dot) const;

    template <typename Node, typename ResolveTrait, typename ResolveChildren>
    void resolve_spawn_references(Node& node,
                                  const std::function<void(ExprNode&)>& resolve_expr,
                                  const ResolveTrait& resolve_trait_entry,
                                  const ResolveChildren& resolve_child_overrides);
    void validate_stage_call(const CallExpr& node, const SourceLocation& location, const char* stage_desc) const;
    void validate_stage_assignment(const VarAssign& node,
                                   const std::string& alias,
                                   const std::unordered_set<std::string>& filter_alias_names,
                                   const std::unordered_set<std::string>& writable_output_fields) const;
    void resolve_named_ident(IdentExpr& e, const std::unordered_set<std::string>& shadowed, NamedAccessContext context);
    void resolve_named_assignment(VarAssign& s,
                                  const std::unordered_set<std::string>& shadowed,
                                  NamedAccessContext context);
    void resolve_named_block(std::vector<std::unique_ptr<StmtNode>>& body,
                             const std::unordered_set<std::string>& shadowed,
                             NamedAccessContext context,
                             const std::string* bound);

    const ResolvedStruct* find_imported_struct(const std::string& module, const std::string& name) const;
    std::optional<TypeInfo> infer_filter_member_type(
        const std::vector<std::string>& chain,
        const SourceLocation& location,
        const std::unordered_map<std::string, const ResolvedTrait*>& filter_bindings) const;

    void resolve_named_match(MatchStmt& s, std::unordered_set<std::string>& shadowed, NamedAccessContext context);
    TypeInfo infer_handler_field_type(const MemberExpr& member,
                                      const SourceLocation& location,
                                      const ResolvedStruct& event) const;
};

}  // namespace cactus
