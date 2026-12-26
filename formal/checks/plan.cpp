// Run from formal/.
#define CACTUS_TEST_SOURCE_DIR ".."
#include "../../tests/linked_program.hpp"
#include "frontend/execution_graph_scheduler.hpp"
#include "frontend/keep_inputs.hpp"

#include <iomanip>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
using namespace cactus;

struct Group {
    std::vector<SymbolId> required;
    std::vector<std::pair<SymbolId, SymbolId>> orders;
    std::map<std::string, std::set<std::string>> unsupported;
};

using Groups = std::map<std::string, Group>;

std::string quoted(const std::string& text) {
    std::ostringstream out;
    out << std::quoted(text);
    return std::move(out).str();
}

std::string quoted(const SymbolId& symbol) {
    return quoted(make_canonical_id(symbol));
}

template <typename Items, typename Print>
std::string json_list(const Items& items, Print print) {
    std::string text;
    for (const auto& item : items) {
        text += (text.empty() ? "" : ",") + print(item);
    }
    return "[" + text + "]";
}

std::string pair_text(const std::pair<SymbolId, SymbolId>& pair) {
    return "[" + quoted(pair.first) + "," + quoted(pair.second) + "]";
}

template <typename Rule>
std::vector<ResolvedHandlerTrigger> triggers_of(const Rule& rule) {
    if constexpr (std::is_same_v<Rule, RuleNode>) {
        if (is_drawing_rule(rule)) {
            return {drawing_rule_trigger()};
        }
    }
    std::vector<ResolvedHandlerTrigger> triggers;
    for (const auto& handler : rule.handlers) {
        triggers.push_back(handler.resolved_trigger.value());
    }
    return triggers;
}

template <typename Rule>
void require(Groups& groups, const Rule& rule) {
    const auto& id       = rule.resolved_rule_id.value();
    const auto& ordering = rule.resolved_ordering;
    std::set<std::string> reasons;
    if constexpr (std::is_same_v<Rule, RuleNode>) {
        if (rule.keep.has_value()) {
            reasons.insert("keep rule");
        }
        if (is_drawing_rule(rule)) {
            reasons.insert("drawing rule");
        }
    } else {
        reasons.insert("external handler");
    }
    if (ordering.group.has_value() || !ordering.after_groups.empty() || !ordering.before_groups.empty()) {
        reasons.insert("rule group");
    }
    if (std::ranges::any_of(rule.handlers, [](const auto& handler) { return !handler.after_handlers.empty(); })) {
        reasons.insert("handler-level after:");
    }
    for (const auto& trigger : triggers_of(rule)) {
        auto& group = groups[trigger.debug_string()];
        group.required.push_back(id);
        group.unsupported[make_canonical_id(id)] = reasons;
    }
}

// Runs after every handler is known: a named rule without this trigger gives no ordering.
template <typename Rule>
void order(Groups& groups, const Rule& rule) {
    const auto& id = rule.resolved_rule_id.value();
    for (const auto& trigger : triggers_of(rule)) {
        auto& group = groups.at(trigger.debug_string());
        for (const auto& earlier : rule.resolved_after_rule_ids) {
            if (std::ranges::contains(group.required, earlier)) {
                group.orders.emplace_back(earlier, id);
            }
        }
        for (const auto& later : rule.resolved_ordering.before_rules) {
            if (std::ranges::contains(group.required, later)) {
                group.orders.emplace_back(id, later);
            }
        }
    }
}

template <typename Visit>
void each_rule(const ProgramNode& ast, Visit visit) {
    for (const auto& declaration : ast.declarations) {
        std::visit(
            [&](const auto& node) {
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, RuleNode> || std::is_same_v<Node, ExternRuleNode>) {
                    visit(node);
                }
            },
            declaration);
    }
}

bool deferred_sum(const ResolvedField& field) {
    return field.clamp.has_value() || field.type.kind == TypeKind::Float || field.type.kind == TypeKind::Vec2 ||
           field.type.kind == TypeKind::Vec3;
}

struct Access {
    std::map<std::string, std::string> kinds;
    std::set<std::string> deferred;
    std::set<std::string> unsupported;
};

Access access_of(const DecoratedProgram& program, const HandlerContract& contract) {
    Access access;
    const auto unless_empty = [&](const auto& part, const char* reason) {
        if (!part.empty()) {
            access.unsupported.insert(reason);
        }
    };
    unless_empty(contract.commands, "commands");
    unless_empty(contract.emits, "emitted events");
    unless_empty(contract.effects, "effects");
    unless_empty(contract.effect_acts, "effects");
    unless_empty(contract.projects, "projections");
    unless_empty(contract.native_spawns, "native spawns");
    unless_empty(contract.storage_writes, "storage writes");
    unless_empty(contract.lost_markers, "lost links");
    const auto add = [&](const std::unordered_set<SymbolId>& traits, const auto& fields, const auto& kind) {
        for (const auto& trait : traits) {
            const auto name    = make_canonical_id(trait);
            const auto* record = find_program_trait(program, name);
            if (trait.kind != SymbolKind::Trait) {
                access.unsupported.insert("relation access");
            } else if (record == nullptr || record->canonical_id != name) {
                access.unsupported.insert("unknown fields of " + name);
            } else {
                const auto& touched = field_access(fields, trait);
                for (const auto& field : record->fields) {
                    if (touched.covers(field.name)) {
                        const auto key    = name + "." + field.name;
                        access.kinds[key] = kind(trait, field.name);
                        if (deferred_sum(field)) {
                            access.deferred.insert(key);
                        }
                    }
                }
                const auto known = [&](const std::string& field) {
                    return find_field(record->fields, field) != nullptr;
                };
                if (!touched.all && !std::ranges::all_of(touched.fields, known)) {
                    access.unsupported.insert("unknown fields of " + name);
                }
            }
        }
    };
    add(contract.reads, contract.read_fields, [](const auto&, const auto&) { return std::string("read"); });
    add(contract.writes, contract.write_fields, [&](const auto& trait, const auto& field) {
        return write_kind_name(write_kind(contract, trait, field));
    });
    return access;
}

std::string group_json(const DecoratedProgram& program, const std::string& trigger, Group group) {
    const auto& graph = program.execution_graph;
    std::map<std::string, Access> contracts;
    std::vector<const HandlerNode*> members;
    for (const auto& handler : graph.handlers) {
        if (handler.identity.trigger.debug_string() == trigger) {
            const auto name = make_canonical_id(handler.identity.rule);
            auto access     = access_of(program, handler.contract);
            group.unsupported[name].insert(access.unsupported.begin(), access.unsupported.end());
            contracts.emplace(name, std::move(access));
            members.push_back(&handler);
        }
    }
    std::vector<std::pair<SymbolId, SymbolId>> disjoint;
    for (auto left = members.begin(); left != members.end(); ++left) {
        for (auto right = std::next(left); right != members.end(); ++right) {
            if (proven_disjoint_domains(program.reachability, (*left)->contract, (*right)->contract)) {
                disjoint.emplace_back((*left)->identity.rule, (*right)->identity.rule);
            }
        }
    }
    std::vector<SymbolId> planned;
    for (const auto& handler : graph.stable_topological_order) {
        if (handler.trigger.debug_string() == trigger) {
            planned.push_back(handler.rule);
        }
    }
    std::vector<std::pair<SymbolId, SymbolId>> edges;
    for (const auto& edge : graph.schedule_edges) {
        if (edge.before.trigger.debug_string() == trigger && edge.after.trigger.debug_string() == trigger) {
            edges.emplace_back(edge.before.rule, edge.after.rule);
        }
    }

    const auto name  = [](const auto& value) { return quoted(value); };
    const auto entry = [&](const auto& item) { return "[" + quoted(item.first) + "," + quoted(item.second) + "]"; };
    std::set<std::string> deferred;
    for (const auto& [_, access] : contracts) {
        deferred.insert(access.deferred.begin(), access.deferred.end());
    }
    std::erase_if(group.unsupported, [](const auto& item) { return item.second.empty(); });
    return "{\"trigger\":" + quoted(trigger) + ",\n \"required\":" + json_list(group.required, name) +
           ",\n \"orders\":" + json_list(group.orders, pair_text) + ",\n \"contracts\":" +
           json_list(contracts,
                     [&](const auto& item) {
                         return "[" + quoted(item.first) + "," + json_list(item.second.kinds, entry) + "]";
                     }) +
           ",\n \"deferred\":" + json_list(deferred, name) + ",\n \"unsupported\":" +
           json_list(group.unsupported,
                     [&](const auto& item) {
                         return "[" + quoted(item.first) + "," + json_list(item.second, name) + "]";
                     }) +
           ",\n \"disjoint\":" + json_list(disjoint, pair_text) + ",\n \"order\":" + json_list(planned, name) +
           ",\n \"edges\":" + json_list(edges, pair_text) + "}";
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "Pass a build directory, a program and its module directories\n";
        return 1;
    }
    cactus_test::ProgramPipeline pipeline(argv[1]);
    const auto linked = pipeline.link(argv[2], std::vector<std::filesystem::path>(argv + 3, argv + argc));
    if (linked.has_errors() || !linked.program.has_value()) {
        std::cerr << linked.describe();
        return 1;
    }
    Groups groups;
    each_rule(*linked.ast, [&](const auto& rule) { require(groups, rule); });
    each_rule(*linked.ast, [&](const auto& rule) { order(groups, rule); });
    // A planned trigger that the source never names must still reach the check.
    for (const auto& handler : linked.program->execution_graph.stable_topological_order) {
        groups.try_emplace(handler.trigger.debug_string());
    }
    std::cout << json_list(groups, [&](const auto& item) {
        return "\n" + group_json(*linked.program, item.first, item.second);
    }) << '\n';
}
