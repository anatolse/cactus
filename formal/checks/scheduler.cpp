#include "frontend/execution_graph_scheduler.hpp"

#include <algorithm>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using namespace cactus;

FieldWriteKind kind(char code) {
    switch (code) {
        case '=':
            return {.kind = WriteKind::Assign};
        case '?':
            return {};
        case '+':
        case 'X':
            return {.kind = WriteKind::Accum};
        case 'M':
            return {.kind = WriteKind::Join, .op = JoinOp::Max};
        case 'm':
            return {.kind = WriteKind::Join, .op = JoinOp::Min};
        case 'o':
        case 'Y':
            return {.kind = WriteKind::Join, .op = JoinOp::Or};
        case 'a':
            return {.kind = WriteKind::Join, .op = JoinOp::And};
        default:
            throw std::invalid_argument("Unknown field access");
    }
}

void record(HandlerContract& contract, const std::string& field, char code) {
    static const auto trait = make_symbol_id(SymbolKind::Trait, "sample", "Data");
    static const ResolvedTrait data{.name   = "Data",
                                    .fields = {{.name = "x", .type = {.kind = TypeKind::Int}, .is_var = true},
                                               {.name = "flag", .type = {.kind = TypeKind::Bool}, .is_var = true}}};
    if (code == 'r' || code == 'X' || code == 'Y') {
        record_read(contract, trait, field, &data);
    }
    if (code != '-' && code != 'r') {
        record_write(contract, trait, field, &data, kind(code));
    }
}

InferredHandlerCommand command(char code) {
    using enum HandlerCommandKind;
    const auto data   = make_symbol_id(SymbolKind::Trait, "sample", "Data");
    const auto marker = make_symbol_id(SymbolKind::Trait, "sample", "Tag");
    const auto other  = make_symbol_id(SymbolKind::Trait, "sample", "Other");
    const FieldAccess both{.fields = {"x", "y"}};
    switch (code) {
        case 's':
            return {.kind = Spawn, .target = make_symbol_id(SymbolKind::Template, "sample", "Free")};
        case 'd':
            return {.kind = Destroy};
        case '+':
            return {.kind = Add, .target = marker, .patched = FieldAccess{}};
        case '-':
            return {.kind = Remove, .target = marker};
        case 'a':
            return {.kind = Add, .target = data, .patched = both};
        case 'r':
            return {.kind = Remove, .target = data};
        case 'x':
        case 'y':
            return {.kind = Set, .target = data, .patched = FieldAccess{.fields = {std::string(1, code)}}};
        case 'b':
            return {.kind = Set, .target = data, .patched = both};
        case '*':
            return {.kind = Set, .target = data, .patched = all_fields()};
        case 'A':
            return {.kind = Add, .target = other, .patched = both};
        case 'R':
            return {.kind = Remove, .target = other};
        default:
            throw std::invalid_argument("Unknown command");
    }
}

void record_effect(HandlerContract& contract, char code) {
    const auto domain = [code]() -> std::string {
        switch (code) {
            case 'i':
            case 'I':
                return "input";
            case 'e':
            case 'E':
                return "editor";
            case 'x':
            case 'X':
                return "external";
            default:
                throw std::invalid_argument("Unknown effect");
        }
    }();
    contract.effects.insert(domain);
    if (code == 'I' || code == 'E' || code == 'X') {
        contract.effect_acts.insert(domain);
    }
}

void own_access(HandlerContract& contract, char domain) {
    const auto data = make_symbol_id(SymbolKind::Trait, "sample", "Data");
    const auto hero = make_symbol_id(SymbolKind::Trait, "sample", "Hero");
    contract.domain_kind = HandlerDomainKind::Unary;
    contract.selection.push_back(data);
    if (domain == 'H') {
        contract.selection.push_back(hero);
    } else {
        contract.exclusion.push_back(hero);
    }
    if (domain != 'N') {
        contract.own_row_traits.insert(data);
    }
    record(contract, "x", '=');
    finalize_write_kinds(contract);
}

void projection(HandlerContract& contract, char entity, char field) {
    const auto trait = make_symbol_id(SymbolKind::Trait, "sample", "Projected");
    const auto target = make_symbol_id(SymbolKind::Entity, "sample", std::string(1, entity));
    contract.projects.insert(trait);
    contract.projections.push_back({.trait = trait,
                                    .entities = {{.kind = EntityTargetKind::Named, .symbol = target}},
                                    .fields = {.fields = {std::string(1, field)}}});
}

SymbolId sample(SymbolKind kind, const std::string& name) {
    return make_symbol_id(kind, "sample", name);
}

// s and l: both ends are sure. Only with l some handler of the program takes `Node` away.
InferredHandlerCommand row_command(char code) {
    using enum HandlerCommandKind;
    const auto link = sample(SymbolKind::Relation, "Link");
    switch (code) {
        case '+':
            return {.kind = Add, .target = link, .patched = FieldAccess{}};
        case 's':
        case 'l':
            return {.kind = Add, .target = link, .patched = FieldAccess{}, .sure_ends = {.from = true, .to = true}};
        case '-':
            return {.kind = Remove, .target = link};
        case 'v':
            return {.kind    = Add,
                    .target  = sample(SymbolKind::Relation, "Cost"),
                    .patched = FieldAccess{.fields = {"value"}}};
        case 'n':
            return {.kind = Add, .target = sample(SymbolKind::Trait, "Node"), .patched = FieldAccess{}};
        case 'm':
            return {.kind = Remove, .target = sample(SymbolKind::Trait, "Node")};
        case 'p':
            return {.kind    = Add,
                    .target  = sample(SymbolKind::Trait, "Spot"),
                    .patched = FieldAccess{.fields = {"x"}}};
        case 'b':
            return {.kind = Remove, .target = sample(SymbolKind::Trait, "Board")};
        case 't':
            return {.kind = Spawn, .target = sample(SymbolKind::Template, "Cell")};
        case 'd':
            return {.kind = Destroy};
        default:
            throw std::invalid_argument("Unknown row command");
    }
}

const SymbolId& parent_trait() {
    static const SymbolId trait = make_symbol_id(SymbolKind::Trait, "std.core", "Parent");
    return trait;
}

// F: a template that never names Parent. X: the same one with a block that adds it.
// T: a template outside the free ones. N: a `spawn` with no known template.
InferredHandlerCommand spawn_command(char code) {
    InferredHandlerCommand command{.kind = HandlerCommandKind::Spawn, .attaches = code == 'X'};
    if (code != 'N') {
        command.target = make_symbol_id(SymbolKind::Template, "sample", code == 'T' ? "Attached" : "Free");
    }
    return command;
}

InferredHandlerCommand hierarchy_command(char action, char code) {
    if (action == 'S') {
        return spawn_command(code);
    }
    InferredHandlerCommand command;
    if (action != 'D') {
        command.kind   = action == 'R' ? HandlerCommandKind::Remove : HandlerCommandKind::Add;
        command.target = parent_trait();
    }
    if (action == 'A') {
        command.patched = FieldAccess{.fields = {"parent"}};
    }
    const auto named = [](const std::string& name) {
        return EntityTarget{.kind   = EntityTargetKind::Named,
                            .symbol = make_symbol_id(SymbolKind::Entity, "sample", name)};
    };
    switch (code) {
        case 'A':
        case 'B':
            command.entities = {named(std::string(1, code))};
            break;
        case 'S':
        case 'H':
        case 'E':
            command.entities = {{.kind = EntityTargetKind::Self}};
            break;
        case '?':
            command.entities = {EntityTarget{}};
            break;
        case '-':
            break;
        case 'M':
            command.entities = {named("A"), named("B")};
            break;
        case 'U':
            command.entities = {named("A"), EntityTarget{}};
            break;
        default:
            throw std::invalid_argument("Unknown hierarchy target");
    }
    return command;
}

HandlerNode node(const std::string& name, const std::string& codes) {
    HandlerNode handler;
    handler.identity.rule    = make_symbol_id(SymbolKind::Rule, "sample", name);
    handler.identity.trigger = {.kind   = HandlerTriggerKind::Phase,
                                .symbol = make_symbol_id(SymbolKind::Phase, "sample", "tick")};
    if (codes.starts_with('@')) {
        return handler;
    }
    if (codes.starts_with('^')) {
        handler.contract.commands.push_back(hierarchy_command(codes.at(1), codes.at(2)));
        // H and E select disjoint rows.
        if (codes.at(1) != 'S' && (codes.at(2) == 'H' || codes.at(2) == 'E')) {
            handler.contract.domain_kind = HandlerDomainKind::Unary;
            handler.contract.selection   = {
                make_symbol_id(SymbolKind::Trait, "sample", codes.at(2) == 'H' ? "Hero" : "Enemy")};
        }
        return handler;
    }
    if (codes.starts_with('#')) {
        own_access(handler.contract, codes.at(1));
        return handler;
    }
    if (codes.starts_with('%')) {
        projection(handler.contract, codes.at(1), codes.at(2));
        return handler;
    }
    if (codes.starts_with('~')) {
        handler.contract.commands.push_back(row_command(codes.at(1)));
        return handler;
    }
    if (codes.starts_with(':')) {
        for (const auto code : std::string_view(codes).substr(1)) {
            record_effect(handler.contract, code);
        }
        return handler;
    }
    if (codes.starts_with('!')) {
        for (const auto code : std::string_view(codes).substr(1)) {
            handler.contract.commands.push_back(command(code));
        }
        return handler;
    }
    record(handler.contract, "x", codes.at(0));
    record(handler.contract, "flag", codes.at(1));
    finalize_write_kinds(handler.contract);
    return handler;
}

void add_chain(ExecutionGraph& graph, std::size_t producer, std::string_view codes) {
    const auto prefix = graph.handlers[producer].identity.rule.local_name;
    for (const auto code : codes.substr(1)) {
        const auto name = prefix + std::to_string(graph.handlers.size());
        HandlerNode next;
        next.identity.rule = make_symbol_id(SymbolKind::Rule, "sample", "Forward" + name);
        auto& source       = graph.handlers[producer].contract;
        if (code == 'e' || code == 'd') {
            const auto event = make_symbol_id(SymbolKind::Event, "sample", name);
            source.emits.insert(event);
            next.identity.trigger = {.kind = HandlerTriggerKind::Event, .symbol = event};
            if (code == 'd') {
                next.contract.emits.insert(event);
            }
        } else if (code == 'a' || code == 'r') {
            const auto trait = make_symbol_id(SymbolKind::Trait, "sample", name);
            const bool add   = code == 'a';
            source.commands.push_back({.kind    = add ? HandlerCommandKind::Add : HandlerCommandKind::Remove,
                                       .target  = trait,
                                       .patched = add ? std::optional(FieldAccess{}) : std::nullopt});
            next.identity.trigger = {.kind   = add ? HandlerTriggerKind::TraitAdded : HandlerTriggerKind::TraitRemoved,
                                     .symbol = trait};
        } else {
            throw std::invalid_argument("Unknown delivery step");
        }
        producer = graph.handlers.size();
        graph.handlers.push_back(std::move(next));
    }
    record(graph.handlers[producer].contract, "x", '=');
    finalize_write_kinds(graph.handlers[producer].contract);
}

CommitChecks commit_checks(bool loses_node) {
    const auto node  = sample(SymbolKind::Trait, "Node");
    const auto board = sample(SymbolKind::Trait, "Board");
    const auto free  = sample(SymbolKind::Template, "Free");
    const auto cell  = sample(SymbolKind::Template, "Cell");
    CommitChecks checks{.links          = ParentLinks{.trait = parent_trait(), .free_templates = {free, cell}},
                        .row_ends       = {{sample(SymbolKind::Relation, "Link"), {.from = node, .to = node}},
                                           {sample(SymbolKind::Relation, "Cost"), {.from = node, .to = node}}},
                        .containers     = {{sample(SymbolKind::Trait, "Spot"), {board}}, {cell, {board}}, {free, {}}},
                        .all_containers = {board}};
    if (loses_node) {
        checks.lost_ends.insert(node);
    }
    return checks;
}

std::string schedule(const std::string& first_case, const std::string& second_case, bool explicit_order) {
    const auto left  = node("First", first_case);
    const auto right = node("Second", second_case);
    ExecutionGraph graph;
    graph.phases.push_back({.phase = left.identity.trigger.symbol});
    graph.handlers         = {left, right};
    const bool occurrences = first_case.starts_with('@');
    if (occurrences) {
        add_chain(graph, 0, first_case);
        add_chain(graph, 1, second_case);
    }
    if (explicit_order) {
        graph.schedule_edges.push_back(
            {.before = left.identity, .after = right.identity, .kind = ScheduleEdgeKind::ExplicitHandler});
    }
    ErrorReporter errors;
    const auto checks = commit_checks(first_case == "~l" || second_case == "~l");
    if (!compute_handler_schedule(graph, {}, {}, checks, nullptr, errors)) {
        if (errors.error_count() == 1 && errors.diagnostics().front().message.contains("unorientable conflict")) {
            return "!!";
        }
        errors.print_summary();
        throw std::runtime_error("Unexpected scheduling error");
    }
    const auto& order = graph.stable_topological_order;
    const auto lhs    = std::ranges::find(order, left.identity);
    const auto rhs    = std::ranges::find(order, right.identity);
    if (order.size() != graph.handlers.size() || lhs == order.end() || rhs == order.end() || lhs == rhs) {
        throw std::runtime_error("Invalid handler list");
    }
    const std::string first = lhs < rhs ? "L" : "R";
    const auto removed      = std::erase_if(graph.schedule_edges, [&](const auto& edge) {
        return edge.kind == ScheduleEdgeKind::ExplicitHandler && edge.before == left.identity &&
               edge.after == right.identity;
    });
    if (removed != static_cast<std::size_t>(explicit_order)) {
        throw std::runtime_error("Unexpected explicit edges");
    }
    if (graph.schedule_edges.empty()) {
        return "-" + first;
    }
    const auto& edge    = graph.schedule_edges.front();
    const bool commands = !left.contract.commands.empty() || !right.contract.commands.empty();
    const bool effects  = first_case.starts_with(':');
    const auto expected = effects                   ? ScheduleEdgeKind::EffectConflict
                          : commands || occurrences ? ScheduleEdgeKind::ChannelConflict
                                                    : ScheduleEdgeKind::DataConflict;
    if (graph.schedule_edges.size() != 1 || edge.kind != expected) {
        throw std::runtime_error("Unexpected edge set");
    }
    if (effects && edge.effect_provenance.empty()) {
        throw std::runtime_error("Missing effect provenance");
    }
    if (commands && (edge.channel_provenance.empty() ||
                     !std::ranges::all_of(edge.channel_provenance,
                                          [](const auto& text) { return text.starts_with("commands "); }))) {
        throw std::runtime_error("Missing command provenance");
    }
    if (occurrences && (edge.channel_provenance.size() != 1 || !edge.channel_provenance.front().contains(" via "))) {
        throw std::runtime_error("Missing occurrence provenance");
    }
    if (edge.before == left.identity && edge.after == right.identity) {
        return "L" + first;
    }
    if (edge.before == right.identity && edge.after == left.identity) {
        return "R" + first;
    }
    throw std::runtime_error("Unexpected edge endpoints");
}
}  // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> cases(argv + 1, argv + argc);
    for (const auto& first : cases) {
        for (const auto& second : cases) {
            std::cout << first << second << ' ' << schedule(first, second, false) << schedule(first, second, true)
                      << '\n';
        }
    }
}
