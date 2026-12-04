#include "frontend/projection_rules.hpp"

#include "common/joined.hpp"
#include "frontend/archetype_reachability.hpp"
#include "frontend/single_traits.hpp"

#include <algorithm>
#include <cstddef>
#include <deque>
#include <format>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace cactus {

namespace {

constexpr std::size_t kNoHandler = static_cast<std::size_t>(-1);

// A clock: the canonical id of a phase, or empty for the host clock.
using Clock = std::string;

// Each clock reaching a handler, with the handler it came from (kNoHandler at a root).
using Arrivals = std::map<Clock, std::size_t>;

std::string clock_name(const Clock& clock) {
    return clock.empty() ? "the host clock" : clock;
}

bool reachable(const DecoratedProgram& program, const HandlerIdentity& handler) {
    return !std::ranges::contains(program.reachability.unreachable_handlers, handler);
}

// The reachable handlers, by canonical id.
std::vector<const HandlerNode*> reachable_handlers(const DecoratedProgram& program) {
    std::vector<const HandlerNode*> handlers;
    for (const auto& handler : program.execution_graph.handlers) {
        if (reachable(program, handler.identity)) {
            handlers.push_back(&handler);
        }
    }
    std::ranges::sort(handlers, {}, [](const HandlerNode* node) { return node->identity.canonical_id(); });
    return handlers;
}

class ClockGraph {
public:
    explicit ClockGraph(const DecoratedProgram& program) : program_(&program), handlers_(reachable_handlers(program)) {
        for (std::size_t i = 0; i < handlers_.size(); ++i) {
            index_.emplace(handlers_[i]->identity, i);
        }
        next_.resize(handlers_.size());
        has_producer_.resize(handlers_.size(), false);
        for (const auto& edge : program.execution_graph.event_flows) {
            link(edge.producer, edge.consumer);
        }
        for (const auto& edge : program.execution_graph.lifecycle_flows) {
            link(edge.producer, edge.consumer);
        }
        arrivals_.resize(handlers_.size());
        propagate();
    }

    [[nodiscard]] std::size_t index_of(const HandlerNode& handler) const { return index_.at(handler.identity); }

    [[nodiscard]] const Arrivals& arrivals(std::size_t handler) const { return arrivals_[handler]; }

    // `root -> ... -> handler` along the first arrival of `clock`.
    [[nodiscard]] std::string path(std::size_t handler, const Clock& clock) const {
        std::vector<std::string> steps;
        for (auto at = handler; at != kNoHandler; at = arrivals_[at].at(clock)) {
            steps.push_back(handlers_[at]->identity.canonical_id());
        }
        std::ranges::reverse(steps);
        return joined(steps, " -> ");
    }

private:
    void link(const HandlerIdentity& producer, const HandlerIdentity& consumer) {
        const auto from = index_.find(producer);
        const auto to   = index_.find(consumer);
        if (from == index_.end() || to == index_.end()) {
            return;
        }
        if (!std::ranges::contains(next_[from->second], to->second)) {
            next_[from->second].push_back(to->second);
        }
        has_producer_[to->second] = true;
    }

    [[nodiscard]] std::optional<Clock> root_clock(std::size_t handler) const {
        const auto& trigger = handlers_[handler]->identity.trigger;
        switch (trigger.kind) {
            case HandlerTriggerKind::Phase:
                return make_canonical_id(trigger.symbol);
            case HandlerTriggerKind::RenderStage:
                return make_canonical_id(drawing_rule_trigger().symbol);
            case HandlerTriggerKind::Event:
                return external_event(trigger.symbol) || !has_producer_[handler] ? std::optional<Clock>{Clock{}}
                                                                                 : std::nullopt;
            case HandlerTriggerKind::TraitAdded:
                return arrives_at_startup(trigger.symbol) ? std::optional<Clock>{Clock{}} : std::nullopt;
            case HandlerTriggerKind::TraitRemoved:
                return std::nullopt;
        }
        std::unreachable();
    }

    [[nodiscard]] bool external_event(const SymbolId& event) const {
        return std::ranges::any_of(program_->events, [&](const auto& entry) {
            return entry.second.symbol_id == event && entry.second.is_external;
        });
    }

    // A named entity created at load carries the trait.
    [[nodiscard]] bool arrives_at_startup(const SymbolId& trait) const {
        return std::ranges::any_of(program_->persistence.archetypes, [&](const PersistenceArchetypeDescriptor& node) {
            return node.node.archetype.kind == SymbolKind::Entity &&
                   std::ranges::contains(node.baseline_traits, trait, &PersistenceBaselineTrait::trait);
        });
    }

    // A delayed edge carries its producer's clock too, so every edge is followed alike.
    void propagate() {
        std::deque<std::pair<std::size_t, Clock>> pending;
        for (std::size_t i = 0; i < handlers_.size(); ++i) {
            if (const auto clock = root_clock(i); clock.has_value()) {
                arrivals_[i].emplace(*clock, kNoHandler);
                pending.emplace_back(i, *clock);
            }
        }
        while (!pending.empty()) {
            const auto [handler, clock] = pending.front();
            pending.pop_front();
            for (const auto next : next_[handler]) {
                if (arrivals_[next].emplace(clock, handler).second) {
                    pending.emplace_back(next, clock);
                }
            }
        }
    }

    const DecoratedProgram* program_;
    std::vector<const HandlerNode*> handlers_;  // by canonical id
    std::unordered_map<HandlerIdentity, std::size_t, HandlerIdentityHash> index_;
    std::vector<std::vector<std::size_t>> next_;
    std::vector<bool> has_producer_;
    std::vector<Arrivals> arrivals_;
};

struct Projected {
    SymbolId trait;
    std::vector<const HandlerNode*> handlers;  // reachable projectors, by canonical id
};

// Each projected trait, by canonical id.
std::map<std::string, Projected> projected_traits(const DecoratedProgram& program) {
    std::map<std::string, Projected> found;
    for (const auto* handler : reachable_handlers(program)) {
        for (const auto& trait : handler->contract.projects) {
            found.try_emplace(make_canonical_id(trait), Projected{.trait = trait, .handlers = {}})
                .first->second.handlers.push_back(handler);
        }
    }
    return found;
}

std::optional<SymbolId> phase_symbol(const DecoratedProgram& program, const Clock& clock) {
    const auto& phases = program.execution_graph.phases;
    const auto found   = std::ranges::find_if(
        phases, [&](const PhasePlan& phase) { return make_canonical_id(phase.phase) == clock; });
    return found == phases.end() ? std::nullopt : std::optional(found->phase);
}

void derive_trait_phase(DecoratedProgram& program,
                        const ClockGraph& graph,
                        const Projected& projected,
                        ErrorReporter& errors) {
    const auto name = make_canonical_id(projected.trait);
    std::map<Clock, std::size_t> witnesses;  // the first projector each clock reaches
    bool on_host = false;
    for (const auto* handler : projected.handlers) {
        const auto at = graph.index_of(*handler);
        for (const auto& clock : graph.arrivals(at) | std::views::keys) {
            witnesses.try_emplace(clock, at);
        }
        if (graph.arrivals(at).contains(Clock{})) {
            on_host = true;
            errors.error(handler->location,
                         std::format("projected trait '{}' is projected on no phase: '{}' runs on the host clock; "
                                     "project it from a handler of one phase",
                                     name,
                                     graph.path(at, Clock{})));
        }
    }
    if (on_host || witnesses.empty()) {
        return;
    }
    if (witnesses.size() == 1) {
        if (const auto phase = phase_symbol(program, witnesses.begin()->first); phase.has_value()) {
            program.projection_phase.emplace(projected.trait, *phase);
        }
        return;
    }
    auto message = std::format(
        "projected trait '{}' has projectors on more than one phase; every projector of a trait runs on one phase:",
        name);
    for (const auto& [clock, at] : witnesses) {
        message += std::format("\n  {}: {}", clock_name(clock), graph.path(at, clock));
    }
    errors.error(projected.handlers.front()->location, message);
}

// ── Storage ban ─────────────────────────────────────────────────────────────

// How `handler` would store `trait`, if it does, other than by `set`.
std::optional<std::string> handler_storage(const HandlerNode& handler, const SymbolId& trait) {
    const auto& contract = handler.contract;
    const auto name      = handler.identity.canonical_id();
    if (handler.kept == trait) {
        return std::format("'{}' keeps it", name);
    }
    for (const auto& command : contract.commands) {
        if (command.target == trait && command.kind == HandlerCommandKind::Add) {
            return std::format("'{}' adds it", name);
        }
        if (command.target == trait && command.kind == HandlerCommandKind::Remove) {
            return std::format("'{}' removes it", name);
        }
    }
    if (contract.writes.contains(trait) && !contract.projects.contains(trait)) {
        return std::format("'{}' writes it", name);
    }
    return std::nullopt;
}

bool sets(const HandlerNode& handler, const SymbolId& trait) {
    return std::ranges::any_of(handler.contract.commands, [&](const InferredHandlerCommand& command) {
        return command.kind == HandlerCommandKind::Set && command.target == trait;
    });
}

// Traits stored by declaration rather than by a handler.
struct DeclaredStorage {
    std::vector<SymbolId> singles;
    std::set<std::string> native;
};

std::vector<std::string> declared_storage(const DecoratedProgram& program,
                                          const DeclaredStorage& declared,
                                          const SymbolId& trait) {
    std::vector<std::string> sites;
    for (const auto& node : program.persistence.archetypes) {
        if (std::ranges::contains(node.baseline_traits, trait, &PersistenceBaselineTrait::trait)) {
            const bool entity = node.node.archetype.kind == SymbolKind::Entity;
            sites.push_back(
                std::format("{} '{}' carries it", entity ? "entity" : "template", canonical_node_string(node.node)));
        }
    }
    if (std::ranges::contains(declared.singles, trait)) {
        sites.emplace_back("it is declared `single`");
    }
    if (declared.native.contains(make_canonical_id(trait))) {
        sites.emplace_back("the runtime creates it");
    }
    return sites;
}

void check_trait_storage(const DecoratedProgram& program,
                         const DeclaredStorage& declared,
                         const SymbolId& trait,
                         const HandlerNode& projector,
                         ErrorReporter& errors) {
    const auto name   = make_canonical_id(trait);
    const auto by     = projector.identity.canonical_id();
    const auto stored = [&](const SourceLocation& location, const std::string& site) {
        errors.error(location,
                     std::format("projected trait '{}' cannot be stored: {}; it is projected by '{}'", name, site, by));
    };
    for (const auto& site : declared_storage(program, declared, trait)) {
        stored(projector.location, site);
    }
    for (const auto& handler : program.execution_graph.handlers) {
        if (!reachable(program, handler.identity)) {
            continue;
        }
        if (sets(handler, trait)) {
            errors.error(handler.location,
                         std::format("`set` of projected trait '{}' in '{}': a projected trait has no stored value "
                                     "to patch; it is projected by '{}'",
                                     name,
                                     handler.identity.canonical_id(),
                                     by));
        } else if (const auto site = handler_storage(handler, trait); site.has_value()) {
            stored(handler.location, *site);
        }
    }
}

}  // namespace

void derive_projection_phases(DecoratedProgram& program, ErrorReporter& errors) {
    program.projection_phase.clear();
    const ClockGraph graph(program);
    for (const auto& projected : projected_traits(program) | std::views::values) {
        derive_trait_phase(program, graph, projected, errors);
    }
}

void check_projected_storage(const DecoratedProgram& program, ErrorReporter& errors) {
    const DeclaredStorage declared{.singles = single_trait_ids(program), .native = native_created_traits()};
    for (const auto& projected : projected_traits(program) | std::views::values) {
        check_trait_storage(program, declared, projected.trait, *projected.handlers.front(), errors);
    }
}

}  // namespace cactus
