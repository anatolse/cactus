#pragma once

#include "backends/interp/interpreter.hpp"
#include "backends/interp/natives.hpp"
#include "backends/interp/program_index.hpp"
#include "backends/interp/world.hpp"

#include <cstdint>
#include <deque>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace cactus::interp {

enum class OccurrenceKind : std::uint8_t { Event, Phase, Added, Removed };

// `o = ⟨ev, rcp, src⟩`; the queue entry's consumers stand for what the source decided.
struct Occurrence {
    OccurrenceKind kind = OccurrenceKind::Event;
    SymbolId symbol;                 // the event, phase or trait
    Value payload;                   // the event's or phase's fields, as a struct
    std::uint64_t recipient = 0;     // 0 for a broadcast
    std::optional<Record> snapshot;  // `removed T`: the trait's last values

    [[nodiscard]] bool is_lifecycle() const {
        return kind == OccurrenceKind::Added || kind == OccurrenceKind::Removed;
    }
};

// `(o, C)`: an occurrence and the consumers it may still reach, in the canonical linearization.
struct QueueEntry {
    Occurrence occurrence;
    std::vector<const HandlerEntry*> consumers;
    bool delayed = false;  // it waited on a delayed queue
};

enum class CommandKind : std::uint8_t { Spawn, Destroy, Add, Remove, Set, AddRow, RemoveRow };

using TraitRecords = std::vector<std::pair<TraitIndex, Record>>;

// A child node of a spawned tree: its traits without `Parent`, then its own children in source order.
struct SpawnNode {
    std::string origin;  // canonical node string
    TraitRecords traits;
    std::vector<SpawnNode> children;
};

struct Command {
    CommandKind kind     = CommandKind::Destroy;
    std::uint64_t target = 0;
    TraitRecords traits;              // Spawn: every trait of the root; Add: the one trait
    std::vector<SpawnNode> children;  // Spawn: the child subtrees, each made live when the command applies
    std::string origin;               // Spawn: the template's canonical id
    TraitIndex trait = 0;                               // Remove and Set
    std::vector<std::pair<std::size_t, Value>> fields;  // Set: the named fields
    RelationIndex relation = 0;                         // AddRow and RemoveRow; `target` is the from end
    std::uint64_t to       = 0;
    bool any_from          = false;  // RemoveRow: `_`
    bool any_to            = false;
    Record row;  // AddRow: the row's values
    const HandlerEntry* producer = nullptr;
};

// A child of the tree a command spawns: no command of the round can name it.
inline constexpr std::uint64_t kSpawnedChild = std::numeric_limits<std::uint64_t>::max();

// One `single` trait in a commit round.
struct SingleRound {
    TraitIndex trait      = 0;
    std::uint64_t carrier = 0;      // when the round starts; 0 for none
    bool stays            = false;  // the round neither destroys the carrier nor removes the trait from it
    std::uint64_t given   = 0;      // who got the trait in this round, or kSpawnedChild
};

// A request of `R`: a host event, or a host edit's commands.
struct HostRequest {
    std::optional<QueueEntry> event;
    std::vector<Command> edit;
};

// One field of one entity's trait, or of the snapshot a `removed` handler reads.
struct FieldPlace {
    std::uint64_t entity   = 0;
    TraitIndex trait       = 0;
    std::size_t field      = 0;
    const Record* snapshot = nullptr;
};

// One `(e, T)` a commit round touched, with the state before its first touch.
struct Touch {
    std::uint64_t entity = 0;
    TraitIndex trait     = 0;
    std::size_t command  = 0;
    bool carried_before  = false;
    bool live_before     = false;
    std::vector<const HandlerEntry*> adders;
    std::vector<const HandlerEntry*> removers;
    std::optional<Record> snapshot;
};

class Touches {
public:
    Touch& at(const World& world, std::uint64_t entity, TraitIndex trait, std::size_t command) {
        const auto [found, inserted] = index_.try_emplace({entity, trait}, touches_.size());
        if (inserted) {
            touches_.push_back(Touch{.entity         = entity,
                                     .trait          = trait,
                                     .command        = command,
                                     .carried_before = world.has(entity, trait),
                                     .live_before    = world.is_live(entity)});
        }
        return touches_[found->second];
    }

    [[nodiscard]] const std::vector<Touch>& all() const {
        return touches_;
    }

private:
    std::map<std::pair<std::uint64_t, TraitIndex>, std::size_t> index_;
    std::vector<Touch> touches_;
};

// The value a pair binding takes in one tuple: an entity, or a relation row as a struct value
// with `from`, `to` and the row's fields.
struct BindingValue {
    std::uint64_t entity = 0;
    std::optional<Value> row;
};

// What a function's trait parameter, a match arm's alias or a lifecycle trigger's alias names:
// the entity's trait, or the values it had when it was removed.
struct TraitArgument {
    std::uint64_t entity = 0;
    TraitIndex trait     = 0;
    const Record* snapshot = nullptr;
};

// The bindings of one row of a pass, or of one function call.
struct Frame {
    const HandlerEntry* handler  = nullptr;
    std::uint64_t row            = 0;  // 0 for a selectionless row or a function
    const Occurrence* occurrence = nullptr;
    std::map<std::string, Value> locals;
    std::map<std::string, TraitArgument> trait_params;
    std::map<std::string, std::uint64_t> bindings;  // a pair row's or group's bindings and their aliases
    std::map<std::size_t, Value> slots;             // template parameters, while building from a template
    std::optional<Value> returned;
    bool done = false;
};

// Whether the entity still stands as a lifecycle occurrence says: carrying for `added`, not for `removed`.
[[nodiscard]] bool lifecycle_holds(const World& world, const ProgramIndex& index, const Occurrence& occurrence);

// A value converted to a declared type: an `int` given for a `float` becomes a `float`.
[[nodiscard]] Value coerce(Value value, const TypeInfo& type);

// The configuration `⟨w, A, Δ, R⟩` of the activation semantics model and its transition rules.
class Machine {
public:
    explicit Machine(const DecoratedProgram& program);

    [[nodiscard]] const ProgramIndex& index() const {
        return index_;
    }
    [[nodiscard]] const World& world() const {
        return world_;
    }
    [[nodiscard]] std::size_t delayed_count(const std::string& clock) const;
    // `Δ` as dump lines, by clock name and then queue order.
    [[nodiscard]] std::string delayed_text(Consumers consumers) const;
    [[nodiscard]] std::uint64_t named_entity(const SymbolId& entity) const;
    void set_button(const SymbolId& input, ButtonState state);
    void set_screen_size(Vector2 size) {
        screen_ = size;
    }
    void set_mouse_position(Vector2 position) {
        mouse_ = position;
    }
    // A field of the phase's last payload; none before its first activation.
    [[nodiscard]] Value phase_field(const SymbolId& phase, const std::string& field) const;

    // The requests of §5.
    void arrive();
    void boundary(const SymbolId& event);
    Occurrence bind_phase(const SymbolId& phase, const std::vector<std::pair<std::string, Value>>& fields);
    void activate(const SymbolId& phase, const std::vector<std::pair<std::string, Value>>& fields);
    void post(const SymbolId& event, const std::vector<std::pair<std::string, Value>>& fields, std::uint64_t recipient);
    // Throws std::invalid_argument, and queues nothing, when a command is not one a rule could issue.
    void submit(const HostEdit& edit);
    void drain_host();
    void discard_delayed();

private:
    // Activations and commit rounds (interpreter.cpp).
    // `phase` is set for a phase activation, whose commit rounds run its keep steps.
    void run_activation(const std::string& clock,
                        const std::vector<const HandlerEntry*>& first,
                        const Occurrence* first_occurrence,
                        std::deque<QueueEntry> queue,
                        const SymbolId* phase = nullptr);
    void run_set(const std::vector<const HandlerEntry*>& handlers, const Occurrence* occurrence);
    [[nodiscard]] QueueEntry host_event(const SymbolId& event,
                                        const std::vector<std::pair<std::string, Value>>& fields,
                                        std::uint64_t recipient);
    [[nodiscard]] Command host_command(const HostCommand& command);
    // The variant each `(entity, slot)` an edit's commands so far have changed is in.
    using EditedStates = std::map<std::pair<std::uint64_t, TraitIndex>, std::optional<std::size_t>>;
    void follow_transition(const Command& command, EditedStates& states) const;
    [[nodiscard]] std::uint64_t ranked(std::uint64_t rank) const;
    [[nodiscard]] const TraitEntry& editable_trait(const std::string& name) const;
    [[nodiscard]] std::pair<std::size_t, Value> host_field(TraitIndex trait, const std::pair<std::string, Value>& given) const;
    [[nodiscard]] bool matches(const RuleNode& rule, std::uint64_t entity) const;

    // Passes (passes.cpp).
    void run_pass(const HandlerEntry& handler, const Occurrence* occurrence);
    // The rules of one tree walk, level by level, so that each target runs after the entities it reads.
    void run_walk(const std::vector<const HandlerEntry*>& rules, const Occurrence* occurrence);
    [[nodiscard]] bool named_requirements_hold(const HandlerEntry& handler) const;
    void run_once(const HandlerEntry& handler, const Occurrence* occurrence);
    [[nodiscard]] bool holds(Frame& frame, const std::vector<const ExprNode*>& predicates);
    [[nodiscard]] std::vector<Frame> candidates(const HandlerEntry& handler, const Occurrence* occurrence, bool targeted);
    // R2k: a keep run's rows, translated into commands.
    void keep_run(const HandlerEntry& handler, const Occurrence* occurrence, std::vector<Frame> rows);
    void keep_trait(const RuleNode& rule, std::vector<Frame>& kept);
    void keep_relation(const RuleNode& rule, std::vector<Frame>& kept);
    [[nodiscard]] std::vector<std::uint64_t> unary_rows(const RuleNode& rule, const Occurrence* occurrence, bool targeted) const;
    [[nodiscard]] std::vector<std::uint64_t> members(const PairBindingNode& binding) const;
    [[nodiscard]] std::vector<BindingValue> binding_values(const PairBindingNode& binding);

    // Extern rules by their reference definitions (reference_externs.cpp).
    void run_step(ReferenceStep step);
    void propagate_transforms(const std::string& module);
    void measure_screen();

    // Relations (relations.cpp).
    // A relation's rows in position order; a derived relation's are computed once per pass.
    [[nodiscard]] const std::vector<RelationRow>& rows_of(const RelationEntry& relation);
    [[nodiscard]] Value row_value(const RelationEntry& relation, const RelationRow& row) const;
    [[nodiscard]] bool related(const RelationEntry& relation,
                               std::optional<std::uint64_t> from,
                               std::optional<std::uint64_t> to);
    [[nodiscard]] std::vector<RelationRow> derive(const RelationEntry& relation);
    [[nodiscard]] std::vector<Frame> fold(const HandlerEntry& handler,
                                          const Occurrence* occurrence,
                                          std::vector<Frame>& kept);
    [[nodiscard]] Value reduce_group(const ReducerDecl& reducer, Frame& group, const std::vector<Frame*>& rows);
    void sort_rows(std::vector<Frame>& rows, const std::vector<SortKey>& keys);
    [[nodiscard]] std::vector<Frame> select(std::vector<Frame> rows, const LimitClause& limit, const RuleNode& rule);
    [[nodiscard]] bool deliverable(const QueueEntry& entry) const;
    void commit_round(const SymbolId* phase, std::uint32_t round, const Occurrence* occurrence);
    void apply(const Command& command, std::size_t index, Touches& touches);
    [[nodiscard]] std::vector<SingleRound> single_rounds(const std::vector<Command>& commands) const;
    [[nodiscard]] bool carrier_stays(const std::vector<Command>& commands,
                                     std::uint64_t carrier,
                                     TraitIndex trait) const;
    // Whether every `single` trait the command gives may go to its receiver; then records who got them.
    [[nodiscard]] bool admits_singles(const Command& command);
    void remove(const Command& command, std::size_t index, Touches& touches);
    void destroy(const Command& command, std::size_t index, Touches& touches);
    void add(const Command& command, std::size_t index, Touches& touches);
    // Records that `producer` gives `entity` the trait, and its state when it enters one; before the change.
    void touch_added(std::uint64_t entity, TraitIndex trait, const HandlerEntry* producer, std::size_t index, Touches& touches);
    // Takes the trait, and its state unless `keeps_state`, and records it.
    void take(std::uint64_t entity,
              TraitIndex trait,
              bool keeps_state,
              const HandlerEntry* producer,
              std::size_t index,
              Touches& touches);
    // The variant trait the entity is in, for a state's slot.
    [[nodiscard]] std::optional<TraitIndex> variant_trait(std::uint64_t entity, TraitIndex slot) const;
    [[nodiscard]] bool is_final(std::uint64_t entity, TraitIndex slot) const;
    // Makes each child live in preorder with its `Parent`; records lifecycle touches when `touches` is given.
    void make_children(std::uint64_t parent,
                       const std::vector<SpawnNode>& children,
                       const HandlerEntry* producer,
                       std::size_t index,
                       Touches* touches);
    // `{root} ∪ desc(root)` in the current world; empty for a stale root.
    [[nodiscard]] std::vector<std::uint64_t> subtree(std::uint64_t root) const;
    [[nodiscard]] std::optional<std::uint64_t> parent_of(std::uint64_t entity) const;
    void set(const Command& command);
    void add_row(const Command& command);
    void split(Occurrence occurrence,
               const std::vector<const HandlerEntry*>& consumers,
               const std::vector<const HandlerEntry*>& causes);
    [[nodiscard]] bool immediate(const Occurrence& occurrence,
                                 const HandlerEntry& consumer,
                                 const std::vector<const HandlerEntry*>& causes) const;
    [[nodiscard]] Value payload_of(const std::vector<ResolvedField>& fields,
                                   const std::string& type_name,
                                   const std::vector<std::pair<std::string, Value>>& given,
                                   const std::vector<FieldNode>* defaults);

    // Fields and accumulation (evaluator.cpp).
    [[nodiscard]] Record default_record(TraitIndex trait);
    [[nodiscard]] const ResolvedField& field_decl(TraitIndex trait, std::size_t field) const;
    [[nodiscard]] std::size_t field_index(TraitIndex trait, const std::string& field) const;
    void flush(std::uint64_t entity, TraitIndex trait, std::size_t field);
    void flush_all();
    // A clamped field's value with its pending deltas; it changes nothing.
    [[nodiscard]] Value clamped_total(std::uint64_t entity, TraitIndex trait, std::size_t field, const Record& record);
    [[nodiscard]] Value read_place(const FieldPlace& place);
    void write_place(const FieldPlace& place, const std::vector<std::string>& lanes, Value value);
    void accumulate(const FieldPlace& place, const std::vector<std::string>& lanes, const Value& delta, bool subtract);
    // `visit(value, lo, hi)` with the bounds of a clamped field read from `record`.
    template <typename Visit>
    [[nodiscard]] auto with_clamp_bounds(TraitIndex trait,
                                         std::size_t field,
                                         const Record& record,
                                         const Value& value,
                                         const Visit& visit);
    [[nodiscard]] Value clamp_value(TraitIndex trait, std::size_t field, const Record& record, Value value);
    // Moves every clamped field into its bounds; `record` is complete, since a bound may be a field set later.
    void project_clamped(TraitIndex trait, Record& record);
    [[nodiscard]] Value field_default(const std::vector<FieldNode>* declarations, const ResolvedField& field);
    [[nodiscard]] Value zero_of(const TypeInfo& type);

    // `ok_T`: every container of the value's ranges is live and carries its trait, every
    // ranged field lies in its range, and no clamped field's bounds cross.
    [[nodiscard]] bool in_range(TraitIndex trait, const Record& record);
    [[nodiscard]] bool in_range(const TraitRecords& traits, const std::vector<SpawnNode>& children);

    // Statements (evaluator.cpp).
    void run_body(Frame& frame, const std::vector<std::unique_ptr<StmtNode>>& body);
    void run_statement(Frame& frame, const StmtNode& statement);
    void run_if(Frame& frame, const IfStmt& branch);
    void run_for(Frame& frame, const ForeachStmt& loop);
    void run_match(Frame& frame, const MatchStmt& match);
    [[nodiscard]] const MatchStmtArm* matching_arm(Frame& frame, const MatchStmt& match, std::uint64_t& entity);
    [[nodiscard]] Value match_value(Frame& frame, const MatchExpr& match);
    void run_range(Frame& frame, const ForeachStmt& loop, const CallExpr& range);
    void assign(Frame& frame, const VarAssign& assign);
    void assign_local(Frame& frame, const VarAssign& assign);
    void emit(Frame& frame, const EmitStmt& emit);
    void project(Frame& frame, const ProjectTraitStmt& project);
    [[nodiscard]] std::uint64_t spawn(Frame& frame,
                                      const std::optional<SymbolId>& template_id,
                                      const TemplateArguments& arguments,
                                      const std::vector<ArchetypeTraitEntry>& overrides,
                                      const std::vector<ChildOverrideNode>& child_overrides);
    // A node's traits read in `building`, then the overrides read in `caller`.
    [[nodiscard]] TraitRecords node_traits(Frame& building,
                                           const std::vector<ArchetypeTraitEntry>& entries,
                                           Frame& caller,
                                           const std::vector<ArchetypeTraitEntry>& overrides);
    [[nodiscard]] std::vector<SpawnNode> spawn_nodes(Frame& building,
                                                     const std::string& origin,
                                                     const std::vector<ChildArchetypeNode>& nodes,
                                                     Frame& caller,
                                                     const std::vector<ChildOverrideNode>& overrides);
    [[nodiscard]] std::pair<TraitIndex, Record> parent_record(std::uint64_t parent);
    // A frame whose template slots hold `slots`: arguments read in `caller`, defaults and a null caller's in the template.
    // `written`, when given, holds the caller's arguments in the order of the first slots.
    [[nodiscard]] Frame template_frame(Frame* caller,
                                       const std::vector<InitializerSlot>& slots,
                                       const std::vector<FieldAssignment>* written = nullptr);
    void add_command(Command command);
    [[nodiscard]] std::uint64_t target_of(Frame& frame, const std::optional<std::unique_ptr<ExprNode>>& target);
    [[nodiscard]] Record record_with(Frame& frame, TraitIndex trait, const std::vector<FieldAssignment>& assignments);
    [[nodiscard]] Record row_with(Frame& frame, RelationIndex relation, const std::vector<FieldAssignment>& assignments);
    void apply_assignments(Frame& frame,
                           TraitIndex trait,
                           Record& record,
                           const std::vector<FieldAssignment>& assignments);
    [[nodiscard]] std::pair<FieldPlace, std::vector<std::string>> write_place_of(Frame& frame,
                                                                                 const VarAssign& assign,
                                                                                 const TraitFieldRef& ref);

    // Expressions (evaluator.cpp).
    [[nodiscard]] Value evaluate(Frame& frame, const ExprNode& expr);
    [[nodiscard]] Value identifier(Frame& frame, const ExprNode& expr, const IdentExpr& ident);
    [[nodiscard]] Value member(Frame& frame, const ExprNode& expr, const MemberExpr& member);
    [[nodiscard]] Value call(Frame& frame, const CallExpr& call);
    [[nodiscard]] NativeContext native_context();
    [[nodiscard]] Value call_function(Frame& caller, const SymbolId& func, const CallExpr& call);
    [[nodiscard]] Value construct(Frame& frame, const CallExpr& call, const SymbolId& type);
    [[nodiscard]] Value builtin(Frame& frame, const std::string& name, const CallExpr& call);
    [[nodiscard]] Value text_format(Frame& frame, const CallExpr& call);
    [[nodiscard]] Value binary(Frame& frame, const BinaryExpr& binary);
    [[nodiscard]] Value unary(Frame& frame, const UnaryExpr& unary);
    [[nodiscard]] Value constant(const SymbolId& symbol);
    [[nodiscard]] FieldPlace read_place_of(Frame& frame, const ExprNode& expr, const TraitFieldRef& ref);
    [[nodiscard]] TraitArgument trait_argument(Frame& frame, const ExprNode& given, const SymbolId& trait);
    [[nodiscard]] std::uint64_t entity_of(Frame& frame, const ExprNode& base);
    [[nodiscard]] std::uint64_t entity_of_access(Frame& frame, const TraitAccessExpr& access);

    ProgramIndex index_;
    World world_;
    std::map<std::string, std::deque<QueueEntry>> delayed_;  // Δ, by clock
    std::vector<HostRequest> host_requests_;                 // R
    std::map<std::string, ButtonState> buttons_;             // by input canonical id
    Vector2 screen_{};
    Vector2 mouse_{};
    std::map<std::string, Value> phase_payloads_;            // the last payload of each phase
    std::map<std::string, std::uint64_t> named_;             // declared entity canonical id -> identity
    std::map<std::string, Value> constants_;
    std::map<TraitIndex, Record> defaults_;
    std::map<const RelationEntry*, std::vector<RelationRow>> derived_;  // this pass's derived rows

    // The running activation: its clock, K and Q.
    bool active_ = false;
    std::string clock_;
    std::vector<Command> commands_;
    std::vector<SingleRound> singles_;  // of the running commit round
    std::deque<QueueEntry> queue_;
    const HandlerEntry* producer_ = nullptr;
    // While a tree walk runs: the targets of its current level, and the binding of a rule that ranges over them.
    const std::set<std::uint64_t>* level_ = nullptr;
    std::string level_binding_;
    // A: the exact deltas of each float lane of a field, and of each clamped `int` or `duration` field.
    std::map<std::tuple<std::uint64_t, TraitIndex, std::size_t, std::size_t>, runtime::reduce::Sum<float>> deltas_;
    std::map<std::tuple<std::uint64_t, TraitIndex, std::size_t>, runtime::WideSum> wide_deltas_;
};

}  // namespace cactus::interp
