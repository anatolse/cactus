#pragma once

#include "backends/interp/world.hpp"
#include "frontend/semantic_analyzer.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace cactus::interp {

struct TraitEntry {
    TraitIndex index = 0;
    SymbolId symbol;
    const ResolvedTrait* resolved = nullptr;
    const TraitNode* node         = nullptr;
    const ResolvedState* state    = nullptr;  // of a state's slot and its variants
    std::optional<TraitIndex> slot;           // of a variant: its state's slot
    bool ranged = false;                      // some field has a range or is clamped
};

// A relation; `index` numbers the stored and kept ones in canonical order, as the world holds them.
struct RelationEntry {
    std::optional<RelationIndex> index;  // none for a derived relation
    SymbolId symbol;
    const ResolvedRelation* resolved = nullptr;
    const RelationNode* node         = nullptr;
};

// The extern rules the interpreter has a reference definition for.
enum class ReferenceStep : std::uint8_t { PropagateFlat, PropagateVolume, MeasureScreen };

// A reachable handler that can change the world, and where its body is.
struct HandlerEntry {
    std::size_t rank = 0;  // position in the stable topological order: the canonical linearization
    const HandlerNode* graph     = nullptr;
    const RuleNode* rule         = nullptr;  // none for a reference step
    const EventHandlerNode* body = nullptr;  // none for a keep rule and a reference step
    std::uint32_t keep_depth     = 0;        // a keep rule above 0 runs in that commit round's keep step
    std::optional<ReferenceStep> step;       // an extern rule's
    const TreeWalk* walk = nullptr;          // the tree walk its rule belongs to

    [[nodiscard]] const ResolvedHandlerTrigger& trigger() const {
        return graph->identity.trigger;
    }
};

struct EntityDeclaration {
    SymbolId symbol;
    const EntityNode* node = nullptr;
};

// Lookups over a linked program by canonical id, built once. Every table is ordered.
class ProgramIndex {
public:
    explicit ProgramIndex(const DecoratedProgram& program);

    [[nodiscard]] const DecoratedProgram& program() const {
        return *program_;
    }
    [[nodiscard]] std::vector<TraitSchema> schemas() const;
    [[nodiscard]] std::vector<RelationSchema> relation_schemas() const;

    [[nodiscard]] const TraitEntry* trait(const SymbolId& symbol) const;
    [[nodiscard]] const TraitEntry& trait_at(TraitIndex index) const {
        return traits_.at(index);
    }
    [[nodiscard]] const RelationEntry* relation(const SymbolId& symbol) const;
    [[nodiscard]] const RelationEntry& relation_at(RelationIndex index) const;
    [[nodiscard]] const ResolvedEvent* event(const SymbolId& symbol) const;
    [[nodiscard]] const EventNode* event_node(const SymbolId& symbol) const;
    [[nodiscard]] const ResolvedFunc* func(const SymbolId& symbol) const;
    [[nodiscard]] const FuncNode* func_node(const SymbolId& symbol) const;
    [[nodiscard]] const TemplateNode* template_node(const SymbolId& symbol) const;
    [[nodiscard]] const StructNode* struct_node(const SymbolId& symbol) const;
    [[nodiscard]] const ResolvedEnum* enumeration(const SymbolId& symbol) const;
    [[nodiscard]] const ConstAssignment* constant(const SymbolId& symbol) const;
    [[nodiscard]] const PhasePlan* phase(const SymbolId& symbol) const;
    // A trait by canonical id or, when unique, by local name.
    [[nodiscard]] const TraitEntry* find_trait(const std::string& name) const;
    // A relation by canonical id or, when unique, by local name.
    [[nodiscard]] const RelationEntry* find_relation(const std::string& name) const;
    // A declared input by canonical id or, when unique, by local name.
    [[nodiscard]] std::optional<SymbolId> input(const std::string& name) const;
    // A declared asset by canonical id or, when unique, by local name.
    [[nodiscard]] std::optional<SymbolId> asset(const std::string& name) const;
    [[nodiscard]] const ResolvedStruct* resolved_struct(const SymbolId& symbol) const;
    // A phase, event or entity by canonical id or, when unique, by local name.
    [[nodiscard]] std::optional<SymbolId> find_named(SymbolKind kind, const std::string& name) const;
    // The function a call names; the linker leaves some calls through an import unresolved.
    [[nodiscard]] std::optional<SymbolId> callee(const CallExpr& call) const;
    // A call of the `std.text.format` intrinsic, through any import form.
    [[nodiscard]] bool is_text_format(const CallExpr& call) const;

    [[nodiscard]] const std::vector<EntityDeclaration>& entities() const {
        return entities_;
    }
    // Reachable Cactus handlers and reference steps, in the canonical linearization; no drawing rule.
    [[nodiscard]] const std::vector<HandlerEntry>& handlers() const {
        return handlers_;
    }
    // Reachable handlers that `trigger` activates, in the canonical linearization; no keep rule of depth above 0.
    [[nodiscard]] std::vector<const HandlerEntry*> handlers_for(const ResolvedHandlerTrigger& trigger) const;
    // The keep rules of `phase` at `depth`, in the canonical linearization.
    [[nodiscard]] std::vector<const HandlerEntry*> keep_round(const SymbolId& phase, std::uint32_t depth) const;
    [[nodiscard]] std::uint32_t deepest_keep(const SymbolId& phase) const;
    // Reachable handlers of every kind, extern ones included.
    [[nodiscard]] std::vector<const HandlerNode*> reachable_graph_handlers() const;

    // Whether the edge from `producer` to `consumer` for `event` waits for the producing clock.
    [[nodiscard]] bool delayed_event(const HandlerEntry& producer, const SymbolId& event, const HandlerEntry& consumer) const;
    // The same for a lifecycle change of `trait`; nullopt when the program records no such edge.
    [[nodiscard]] std::optional<bool> delayed_lifecycle(const HandlerEntry& producer,
                                                        const SymbolId& trait,
                                                        bool added,
                                                        const HandlerEntry& consumer) const;

    // Whether a range of some trait's field reads this trait.
    [[nodiscard]] bool is_container(const SymbolId& trait) const;

    // Traits some reachable handler watches with `on added` or `on removed`.
    [[nodiscard]] bool watched(TraitIndex trait) const;

    // The projected traits `phase` produces.
    [[nodiscard]] std::vector<TraitIndex> projected_in(const SymbolId& phase) const;

    // The module a declaration of the merged AST belongs to.
    [[nodiscard]] const std::string& module_of(const void* declaration) const;

private:
    void index_declarations();
    void index_handlers();

    const DecoratedProgram* program_;
    std::vector<TraitEntry> traits_;
    std::map<std::string, TraitIndex> trait_by_id_;
    std::vector<RelationEntry> relations_;  // canonical order
    std::map<std::string, std::size_t> relation_by_id_;
    std::vector<std::size_t> listed_;  // RelationIndex -> position in relations_
    std::map<std::string, const EventNode*> event_nodes_;
    std::map<std::string, const FuncNode*> func_nodes_;
    std::map<std::string, const TemplateNode*> templates_;
    std::map<std::string, const StructNode*> structs_;
    std::map<std::string, const ConstAssignment*> constants_;
    std::map<const void*, std::string> modules_;
    std::vector<SymbolId> inputs_;
    std::vector<SymbolId> assets_;
    std::vector<EntityDeclaration> entities_;
    std::vector<HandlerEntry> handlers_;
    std::vector<bool> watched_;
};

}  // namespace cactus::interp
