#include "backends/interp/program_index.hpp"

#include "frontend/keep_inputs.hpp"

#include <algorithm>
#include <ranges>

namespace cactus::interp {

namespace {

template <typename Map>
Map::mapped_type find_in(const Map& map, const SymbolId& symbol) {
    const auto found = map.find(make_canonical_id(symbol));
    return found == map.end() ? nullptr : found->second;
}

template <typename Resolved>
const Resolved* find_resolved(const std::unordered_map<std::string, Resolved>& table, const SymbolId& symbol) {
    const auto canonical = make_canonical_id(symbol);
    if (const auto found = table.find(canonical); found != table.end()) {
        return &found->second;
    }
    const auto found = std::ranges::find_if(table, [&](const auto& entry) {
        return entry.second.canonical_id == canonical ||
               (entry.second.symbol_id.has_value() && *entry.second.symbol_id == symbol);
    });
    return found == table.end() ? nullptr : &found->second;
}

}  // namespace

ProgramIndex::ProgramIndex(const DecoratedProgram& program)
    : program_(&program) {
    std::vector<std::pair<std::string, const ResolvedTrait*>> sorted;
    sorted.reserve(program_->traits.size());
    for (const auto& [_, trait] : program_->traits) {
        sorted.emplace_back(trait.canonical_id, &trait);
    }
    std::ranges::sort(sorted, {}, &std::pair<std::string, const ResolvedTrait*>::first);
    for (const auto& [canonical, trait] : sorted) {
        const auto index = traits_.size();
        traits_.push_back(TraitEntry{.index    = index,
                                     .symbol   = make_symbol_id(SymbolKind::Trait, trait->module_name, trait->name),
                                     .resolved = trait,
                                     .node     = nullptr});
        trait_by_id_.emplace(canonical, index);
    }
    index_declarations();
    index_handlers();
}

void ProgramIndex::index_declarations() {
    if (program_->ast == nullptr) {
        return;
    }
    std::string module = program_->module_name;
    for (const auto& declaration : program_->ast->declarations) {
        std::visit(
            [&]<typename Node>(const Node& node) {
                if constexpr (std::is_same_v<Node, ModuleNode>) {
                    module = node.name;
                } else {
                    modules_.emplace(&node, module);
                }
                if constexpr (std::is_same_v<Node, TraitNode>) {
                    if (const auto found = trait_by_id_.find(make_canonical_id(module, node.name));
                        found != trait_by_id_.end()) {
                        traits_[found->second].node = &node;
                    }
                } else if constexpr (std::is_same_v<Node, EventNode>) {
                    event_nodes_.emplace(make_canonical_id(module, node.name), &node);
                } else if constexpr (std::is_same_v<Node, FuncNode>) {
                    func_nodes_.emplace(make_canonical_id(module, node.name), &node);
                } else if constexpr (std::is_same_v<Node, TemplateNode>) {
                    templates_.emplace(make_canonical_id(module, node.name), &node);
                } else if constexpr (std::is_same_v<Node, StructNode>) {
                    structs_.emplace(make_canonical_id(module, node.name), &node);
                } else if constexpr (std::is_same_v<Node, ConstBlockNode>) {
                    for (const auto& assignment : node.assignments) {
                        constants_.emplace(make_canonical_id(module, assignment.name), &assignment);
                    }
                } else if constexpr (std::is_same_v<Node, InputDeclNode>) {
                    inputs_.push_back(
                        node.resolved_input_id.value_or(make_symbol_id(SymbolKind::Input, module, node.name)));
                } else if constexpr (std::is_same_v<Node, EntityNode>) {
                    entities_.push_back(EntityDeclaration{
                        .symbol = node.resolved_entity_id.value_or(make_symbol_id(SymbolKind::Entity, module, node.name)),
                        .node   = &node});
                }
            },
            declaration);
    }
}

void ProgramIndex::index_handlers() {
    const auto& graph = program_->execution_graph;
    std::map<std::string, const RuleNode*> rules;
    if (program_->ast != nullptr) {
        for (const auto& declaration : program_->ast->declarations) {
            const auto* rule = std::get_if<RuleNode>(&declaration);
            if (rule != nullptr && rule->resolved_rule_id.has_value()) {
                rules.emplace(make_canonical_id(*rule->resolved_rule_id), rule);
            }
        }
    }
    watched_.assign(traits_.size(), false);
    for (std::size_t rank = 0; rank < graph.stable_topological_order.size(); ++rank) {
        const auto& identity = graph.stable_topological_order[rank];
        if (std::ranges::contains(program_->reachability.unreachable_handlers, identity)) {
            continue;
        }
        const auto node = std::ranges::find(graph.handlers, identity, &HandlerNode::identity);
        if (node == graph.handlers.end() || node->implementation != HandlerImplementationKind::Cactus) {
            continue;
        }
        const auto rule = rules.find(make_canonical_id(identity.rule));
        if (rule == rules.end()) {
            continue;
        }
        const auto* body = rule_handler(*rule->second, identity.trigger);
        handlers_.push_back(HandlerEntry{.rank = rank, .graph = &*node, .rule = rule->second, .body = body});
        if (const auto* trait = this->trait(identity.trigger.symbol); trait != nullptr && identity.trigger.is_lifecycle()) {
            watched_[trait->index] = true;
        }
    }
}

std::vector<TraitSchema> ProgramIndex::schemas() const {
    std::vector<TraitSchema> schemas;
    schemas.reserve(traits_.size());
    for (const auto& trait : traits_) {
        schemas.push_back(TraitSchema{.canonical = trait.resolved->canonical_id,
                                      .fields    = trait.resolved->fields | std::views::transform(&ResolvedField::name) |
                                                std::ranges::to<std::vector>()});
    }
    return schemas;
}

const TraitEntry* ProgramIndex::trait(const SymbolId& symbol) const {
    const auto found = trait_by_id_.find(make_canonical_id(symbol));
    return found == trait_by_id_.end() ? nullptr : &traits_[found->second];
}

const ResolvedEvent* ProgramIndex::event(const SymbolId& symbol) const {
    return find_resolved(program_->events, symbol);
}

const EventNode* ProgramIndex::event_node(const SymbolId& symbol) const {
    return find_in(event_nodes_, symbol);
}

const ResolvedFunc* ProgramIndex::func(const SymbolId& symbol) const {
    return find_program_func(*program_, symbol);
}

const FuncNode* ProgramIndex::func_node(const SymbolId& symbol) const {
    return find_in(func_nodes_, symbol);
}

const TemplateNode* ProgramIndex::template_node(const SymbolId& symbol) const {
    return find_in(templates_, symbol);
}

const StructNode* ProgramIndex::struct_node(const SymbolId& symbol) const {
    return find_in(structs_, symbol);
}

const ResolvedEnum* ProgramIndex::enumeration(const SymbolId& symbol) const {
    return find_resolved(program_->enums, symbol);
}

const ConstAssignment* ProgramIndex::constant(const SymbolId& symbol) const {
    return find_in(constants_, symbol);
}

const PhasePlan* ProgramIndex::phase(const SymbolId& symbol) const {
    const auto& phases = program_->execution_graph.phases;
    const auto found   = std::ranges::find(phases, symbol, &PhasePlan::phase);
    return found == phases.end() ? nullptr : &*found;
}

namespace {

// The one candidate `name` spells, by canonical id or by a local name no other candidate shares.
std::optional<SymbolId> spelled(const std::vector<SymbolId>& candidates, const std::string& name) {
    std::vector<SymbolId> matches;
    for (const auto& candidate : candidates) {
        if (make_canonical_id(candidate) == name) {
            return candidate;
        }
        if (candidate.local_name == name) {
            matches.push_back(candidate);
        }
    }
    return matches.size() == 1 ? std::optional(matches.front()) : std::nullopt;
}

}  // namespace

const TraitEntry* ProgramIndex::find_trait(const std::string& name) const {
    const auto symbol = spelled(traits_ | std::views::transform(&TraitEntry::symbol) | std::ranges::to<std::vector>(), name);
    return symbol.has_value() ? trait(*symbol) : nullptr;
}

std::optional<SymbolId> ProgramIndex::input(const std::string& name) const {
    return spelled(inputs_, name);
}

const ResolvedStruct* ProgramIndex::resolved_struct(const SymbolId& symbol) const {
    return find_resolved(program_->structs, symbol);
}

std::optional<SymbolId> ProgramIndex::find_named(SymbolKind kind, const std::string& name) const {
    std::vector<SymbolId> candidates;
    if (kind == SymbolKind::Phase) {
        for (const auto& phase : program_->execution_graph.phases) {
            candidates.push_back(phase.phase);
        }
    } else if (kind == SymbolKind::Entity) {
        for (const auto& entity : entities_) {
            candidates.push_back(entity.symbol);
        }
    } else {
        for (const auto& [_, event] : program_->events) {
            candidates.push_back(make_symbol_id(SymbolKind::Event, event.module_name, event.name));
        }
    }
    return spelled(candidates, name);
}

std::vector<const HandlerEntry*> ProgramIndex::handlers_for(const ResolvedHandlerTrigger& trigger) const {
    return handlers_ | std::views::filter([&](const HandlerEntry& handler) { return handler.trigger() == trigger; }) |
           std::views::transform([](const HandlerEntry& handler) { return &handler; }) |
           std::ranges::to<std::vector>();
}

std::vector<const HandlerNode*> ProgramIndex::reachable_graph_handlers() const {
    return program_->execution_graph.handlers |
           std::views::filter([&](const HandlerNode& handler) {
               return !std::ranges::contains(program_->reachability.unreachable_handlers, handler.identity);
           }) |
           std::views::transform([](const HandlerNode& handler) { return &handler; }) | std::ranges::to<std::vector>();
}

bool ProgramIndex::delayed_event(const HandlerEntry& producer, const SymbolId& event, const HandlerEntry& consumer) const {
    return std::ranges::any_of(program_->execution_graph.event_flows, [&](const EventFlowEdge& edge) {
        return edge.delayed && edge.event == event && edge.producer == producer.graph->identity &&
               edge.consumer == consumer.graph->identity;
    });
}

std::optional<bool> ProgramIndex::delayed_lifecycle(const HandlerEntry& producer,
                                                    const SymbolId& trait,
                                                    bool added,
                                                    const HandlerEntry& consumer) const {
    for (const auto& edge : program_->execution_graph.lifecycle_flows) {
        if (edge.trait == trait && edge.added == added && edge.producer == producer.graph->identity &&
            edge.consumer == consumer.graph->identity) {
            return edge.delayed;
        }
    }
    return std::nullopt;
}

bool ProgramIndex::watched(TraitIndex trait) const {
    return watched_.at(trait);
}

bool ProgramIndex::is_text_format(const CallExpr& call) const {
    if (call.resolved_callee_id.has_value() || call.resolved_struct_id.has_value() || program_->ast == nullptr) {
        return false;
    }
    const auto imports_text = [this](const auto& accepts) {
        return std::ranges::any_of(program_->ast->declarations, [&accepts](const Declaration& declaration) {
            const auto* use = std::get_if<UseNode>(&declaration);
            return use != nullptr && use->module_name == "std.text" && accepts(*use);
        });
    };
    if (const auto* ident = std::get_if<IdentExpr>(&call.callee->expr)) {
        return ident->name == "format" && imports_text([](const UseNode& use) { return !use.alias.has_value(); });
    }
    const auto* member = std::get_if<MemberExpr>(&call.callee->expr);
    if (member == nullptr || member->member != "format") {
        return false;
    }
    if (const auto* qualifier = std::get_if<IdentExpr>(&member->object->expr)) {
        return imports_text([qualifier](const UseNode& use) { return use.alias == qualifier->name; });
    }
    const auto* path = std::get_if<MemberExpr>(&member->object->expr);
    const auto* root = path == nullptr ? nullptr : std::get_if<IdentExpr>(&path->object->expr);
    return root != nullptr && root->name == "std" && path->member == "text";
}

const std::string& ProgramIndex::module_of(const void* declaration) const {
    return modules_.at(declaration);
}

}  // namespace cactus::interp
