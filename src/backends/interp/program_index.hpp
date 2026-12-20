#pragma once

#include "backends/interp/world.hpp"
#include "frontend/semantic_analyzer.hpp"

#include <cstddef>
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
};

// One reachable Cactus handler and where its body is.
struct HandlerEntry {
    std::size_t rank = 0;  // position in the stable topological order: the canonical linearization
    const HandlerNode* graph     = nullptr;
    const RuleNode* rule         = nullptr;
    const EventHandlerNode* body = nullptr;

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

    [[nodiscard]] const TraitEntry* trait(const SymbolId& symbol) const;
    [[nodiscard]] const TraitEntry& trait_at(TraitIndex index) const {
        return traits_.at(index);
    }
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
    // A declared input by canonical id or, when unique, by local name.
    [[nodiscard]] std::optional<SymbolId> input(const std::string& name) const;
    [[nodiscard]] const ResolvedStruct* resolved_struct(const SymbolId& symbol) const;
    // A phase, event or entity by canonical id or, when unique, by local name.
    [[nodiscard]] std::optional<SymbolId> find_named(SymbolKind kind, const std::string& name) const;
    // A call of the `std.text.format` intrinsic, through any import form.
    [[nodiscard]] bool is_text_format(const CallExpr& call) const;

    [[nodiscard]] const std::vector<EntityDeclaration>& entities() const {
        return entities_;
    }
    // Reachable Cactus handlers, in the canonical linearization.
    [[nodiscard]] const std::vector<HandlerEntry>& handlers() const {
        return handlers_;
    }
    // Reachable handlers that `trigger` activates, in the canonical linearization.
    [[nodiscard]] std::vector<const HandlerEntry*> handlers_for(const ResolvedHandlerTrigger& trigger) const;
    // Reachable handlers of every kind, extern ones included.
    [[nodiscard]] std::vector<const HandlerNode*> reachable_graph_handlers() const;

    // Whether the edge from `producer` to `consumer` for `event` waits for the producing clock.
    [[nodiscard]] bool delayed_event(const HandlerEntry& producer, const SymbolId& event, const HandlerEntry& consumer) const;
    // The same for a lifecycle change of `trait`; nullopt when the program records no such edge.
    [[nodiscard]] std::optional<bool> delayed_lifecycle(const HandlerEntry& producer,
                                                        const SymbolId& trait,
                                                        bool added,
                                                        const HandlerEntry& consumer) const;

    // Traits some reachable handler watches with `on added` or `on removed`.
    [[nodiscard]] bool watched(TraitIndex trait) const;

    // The module a declaration of the merged AST belongs to.
    [[nodiscard]] const std::string& module_of(const void* declaration) const;

private:
    void index_declarations();
    void index_handlers();

    const DecoratedProgram* program_;
    std::vector<TraitEntry> traits_;
    std::map<std::string, TraitIndex> trait_by_id_;
    std::map<std::string, const EventNode*> event_nodes_;
    std::map<std::string, const FuncNode*> func_nodes_;
    std::map<std::string, const TemplateNode*> templates_;
    std::map<std::string, const StructNode*> structs_;
    std::map<std::string, const ConstAssignment*> constants_;
    std::map<const void*, std::string> modules_;
    std::vector<SymbolId> inputs_;
    std::vector<EntityDeclaration> entities_;
    std::vector<HandlerEntry> handlers_;
    std::vector<bool> watched_;
};

}  // namespace cactus::interp
