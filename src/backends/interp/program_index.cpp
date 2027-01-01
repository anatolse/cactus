#include "backends/interp/program_index.hpp"

#include "backends/interp/reference_externs.hpp"
#include "frontend/keep_inputs.hpp"
#include "frontend/tree_walks.hpp"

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
    for (auto& entry : traits_) {
        entry.ranged = std::ranges::any_of(entry.resolved->fields, [](const ResolvedField& field) {
            return field.range.has_value() || field.clamp.has_value();
        });
        if (!entry.resolved->state.has_value()) {
            continue;
        }
        entry.state = find_resolved(program_->states, *entry.resolved->state);
        if (!entry.resolved->is_state_slot()) {
            entry.slot = trait(state_slot_trait(*entry.resolved->state))->index;
        }
    }
    std::vector<const ResolvedRelation*> relations;
    for (const auto& [_, relation] : program_->relations) {
        relations.push_back(&relation);
    }
    std::ranges::sort(relations, {}, &ResolvedRelation::canonical_id);
    for (const auto* relation : relations) {
        std::optional<RelationIndex> listed;
        if (!relation->derivation.has_value()) {
            listed = listed_.size();
            listed_.push_back(relations_.size());
        }
        relation_by_id_.emplace(relation->canonical_id, relations_.size());
        relations_.push_back(RelationEntry{.index    = listed,
                                           .symbol   = make_symbol_id(SymbolKind::Relation, relation->module_name, relation->name),
                                           .resolved = relation,
                                           .node     = nullptr});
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
                } else if constexpr (std::is_same_v<Node, RelationNode>) {
                    if (const auto found = relation_by_id_.find(make_canonical_id(module, node.name));
                        found != relation_by_id_.end()) {
                        relations_[found->second].node = &node;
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
                } else if constexpr (std::is_same_v<Node, AssetDeclNode>) {
                    assets_.push_back(
                        node.resolved_asset_id.value_or(make_symbol_id(SymbolKind::Asset, module, node.name)));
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
        if (node == graph.handlers.end() || is_world_neutral(*node)) {
            continue;
        }
        if (node->implementation == HandlerImplementationKind::External) {
            if (const auto step = reference_step(identity.rule); step.has_value()) {
                handlers_.push_back(HandlerEntry{.rank = rank, .graph = &*node, .step = step});
            }
            continue;
        }
        const auto rule = rules.find(make_canonical_id(identity.rule));
        if (rule == rules.end() || is_drawing_rule(*rule->second)) {
            continue;
        }
        const auto* body = rule_handler(*rule->second, identity.trigger);
        std::uint32_t depth = 0;
        for (const auto& round : graph.keep_rounds) {
            if (std::ranges::contains(round.handlers, identity)) {
                depth = round.depth;
            }
        }
        handlers_.push_back(
            HandlerEntry{.rank = rank, .graph = &*node, .rule = rule->second, .body = body, .keep_depth = depth, .walk = tree_walk_of(graph, identity)});
        if (const auto* trait = this->trait(identity.trigger.symbol); trait != nullptr && identity.trigger.is_lifecycle()) {
            watched_[trait->index] = true;
        }
    }
}

std::vector<TraitSchema> ProgramIndex::schemas() const {
    std::vector<TraitSchema> schemas;
    schemas.reserve(traits_.size());
    for (const auto& trait : traits_) {
        std::vector<TraitIndex> variants;
        if (trait.resolved->is_state_slot()) {
            for (const auto& variant : trait.state->variants) {
                variants.push_back(this->trait(state_variant_trait(*trait.resolved->state, variant.name))->index);
            }
        }
        schemas.push_back(TraitSchema{.canonical = trait.resolved->canonical_id,
                                      .fields    = trait.resolved->fields | std::views::transform(&ResolvedField::name) |
                                                std::ranges::to<std::vector>(),
                                      .projected = program_->projection_phase.contains(trait.symbol),
                                      .variants  = std::move(variants)});
    }
    return schemas;
}

std::vector<TraitIndex> ProgramIndex::projected_in(const SymbolId& phase) const {
    std::vector<TraitIndex> traits;
    for (const auto& trait : traits_) {
        const auto found = program_->projection_phase.find(trait.symbol);
        if (found != program_->projection_phase.end() && found->second == phase) {
            traits.push_back(trait.index);
        }
    }
    return traits;
}

std::vector<RelationSchema> ProgramIndex::relation_schemas() const {
    std::vector<RelationSchema> schemas;
    schemas.reserve(listed_.size());
    for (const auto position : listed_) {
        const auto& relation = *relations_[position].resolved;
        schemas.push_back(RelationSchema{
            .canonical  = relation.canonical_id,
            .fields     = relation.fields | std::views::transform(&ResolvedField::name) | std::ranges::to<std::vector>(),
            .from_trait = trait(relation.from.trait)->index,
            .to_trait   = trait(relation.to.trait)->index});
    }
    return schemas;
}

const RelationEntry* ProgramIndex::relation(const SymbolId& symbol) const {
    const auto found = relation_by_id_.find(make_canonical_id(symbol));
    return found == relation_by_id_.end() ? nullptr : &relations_[found->second];
}

const RelationEntry& ProgramIndex::relation_at(RelationIndex index) const {
    return relations_.at(listed_.at(index));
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

const RelationEntry* ProgramIndex::find_relation(const std::string& name) const {
    const auto symbol =
        spelled(relations_ | std::views::transform(&RelationEntry::symbol) | std::ranges::to<std::vector>(), name);
    return symbol.has_value() ? relation(*symbol) : nullptr;
}

std::optional<SymbolId> ProgramIndex::input(const std::string& name) const {
    return spelled(inputs_, name);
}

std::optional<SymbolId> ProgramIndex::asset(const std::string& name) const {
    return spelled(assets_, name);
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
    return handlers_ | std::views::filter([&](const HandlerEntry& handler) {
               return handler.trigger() == trigger && handler.keep_depth == 0;
           }) |
           std::views::transform([](const HandlerEntry& handler) { return &handler; }) |
           std::ranges::to<std::vector>();
}

std::vector<const HandlerEntry*> ProgramIndex::keep_round(const SymbolId& phase, std::uint32_t depth) const {
    return handlers_ | std::views::filter([&](const HandlerEntry& handler) {
               return handler.keep_depth == depth && handler.trigger().kind == HandlerTriggerKind::Phase &&
                      handler.trigger().symbol == phase;
           }) |
           std::views::transform([](const HandlerEntry& handler) { return &handler; }) |
           std::ranges::to<std::vector>();
}

std::uint32_t ProgramIndex::deepest_keep(const SymbolId& phase) const {
    std::uint32_t deepest = 0;
    for (const auto& round : program_->execution_graph.keep_rounds) {
        if (round.phase == phase) {
            deepest = std::max(deepest, round.depth);
        }
    }
    return deepest;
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

bool ProgramIndex::is_container(const SymbolId& trait) const {
    return std::ranges::any_of(traits_, [&](const TraitEntry& entry) {
        return std::ranges::any_of(entry.resolved->fields, [&](const ResolvedField& field) {
            return field.range.has_value() && std::ranges::contains(field.range->containers, trait);
        });
    });
}

bool ProgramIndex::watched(TraitIndex trait) const {
    return watched_.at(trait);
}

std::optional<SymbolId> ProgramIndex::callee(const CallExpr& call) const {
    if (call.resolved_callee_id.has_value() || call.resolved_struct_id.has_value() || program_->ast == nullptr) {
        return call.resolved_callee_id;
    }
    const auto* member    = std::get_if<MemberExpr>(&call.callee->expr);
    const auto* qualifier = member == nullptr ? nullptr : std::get_if<IdentExpr>(&member->object->expr);
    if (qualifier == nullptr) {
        return std::nullopt;
    }
    for (const auto& declaration : program_->ast->declarations) {
        const auto* use = std::get_if<UseNode>(&declaration);
        if (use == nullptr || use->alias != qualifier->name) {
            continue;
        }
        auto symbol = make_symbol_id(SymbolKind::Func, ModuleId{.name = use->module_name}, member->member);
        if (func(symbol) != nullptr) {
            return symbol;
        }
    }
    return std::nullopt;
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
