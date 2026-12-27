#include "frontend/commit_checks.hpp"

#include "frontend/delivery_cycles.hpp"

#include <algorithm>

namespace cactus {

namespace {

void merge(std::vector<SymbolId>& into, const std::vector<SymbolId>& from) {
    for (const auto& trait : from) {
        if (!std::ranges::contains(into, trait)) {
            into.push_back(trait);
        }
    }
}

std::vector<SymbolId> range_containers(const std::vector<ResolvedField>& fields) {
    std::vector<SymbolId> containers;
    for (const auto& field : fields) {
        if (field.range.has_value()) {
            merge(containers, field.range->containers);
        }
    }
    return containers;
}

bool can_take(const HandlerContract& contract, const SymbolId& trait) {
    // A projection ends without a command.
    return contract.projects.contains(trait) ||
           std::ranges::any_of(contract.commands,
                               [&](const InferredHandlerCommand& command) { return command_takes(command, trait); });
}

}  // namespace

const std::vector<SymbolId>& CommitChecks::containers_of(const InferredHandlerCommand& command) const {
    static const std::vector<SymbolId> none;
    const bool spawns = command.kind == HandlerCommandKind::Spawn;
    if (!spawns && command.kind != HandlerCommandKind::Add) {
        return none;
    }
    const auto found = command.target.has_value() ? containers.find(*command.target) : containers.end();
    if (found != containers.end()) {
        return found->second;
    }
    // Every known template has an entry.
    return spawns ? all_containers : none;
}

CommitChecks find_commit_checks(const DecoratedProgram& program) {
    CommitChecks checks{.links = find_parent_links(program)};
    for (const auto& [_, trait] : program.traits) {
        auto containers = range_containers(trait.fields);
        if (trait.symbol_id.has_value() && !containers.empty()) {
            merge(checks.all_containers, containers);
            checks.containers.emplace(*trait.symbol_id, std::move(containers));
        }
    }
    std::unordered_set<SymbolId, SymbolIdHash> ends;
    for (const auto& [_, relation] : program.relations) {
        if (relation.symbol_id.has_value()) {
            checks.row_ends.emplace(*relation.symbol_id,
                                    RowEndTraits{.from = relation.from.trait, .to = relation.to.trait});
            ends.insert(relation.from.trait);
            ends.insert(relation.to.trait);
        }
    }
    for (const auto& [archetype, traits] : template_trait_lookup(program.persistence)) {
        std::vector<SymbolId> containers;
        for (const auto& trait : traits) {
            if (const auto found = checks.containers.find(trait); found != checks.containers.end()) {
                merge(containers, found->second);
            }
        }
        checks.containers.emplace(archetype, std::move(containers));
    }
    for (const auto& end : ends) {
        if (std::ranges::any_of(program.execution_graph.handlers,
                                [&](const HandlerNode& handler) { return can_take(handler.contract, end); })) {
            checks.lost_ends.insert(end);
        }
    }
    return checks;
}

}  // namespace cactus
