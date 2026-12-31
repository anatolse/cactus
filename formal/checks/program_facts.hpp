#pragma once

// Shared by the probes that export facts for the Lean checks.

#include "frontend/ast.hpp"
#include "frontend/symbol_identity.hpp"

#include <iomanip>
#include <set>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

namespace program_facts {

inline std::string quoted(const std::string& text) {
    std::ostringstream out;
    out << std::quoted(text);
    return std::move(out).str();
}

inline std::string quoted(const cactus::SymbolId& symbol) {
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

inline std::string names(const auto& items) {
    return json_list(items, [](const auto& item) { return quoted(item); });
}

std::set<std::string> covered_fields(const auto& record, const auto& patched) {
    std::set<std::string> fields;
    for (const auto& field : record.fields) {
        if (patched.covers(field.name)) {
            fields.insert(field.name);
        }
    }
    return fields;
}

template <typename Visit>
void each_rule(const cactus::ProgramNode& ast, Visit visit) {
    for (const auto& declaration : ast.declarations) {
        std::visit(
            [&](const auto& node) {
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, cactus::RuleNode> || std::is_same_v<Node, cactus::ExternRuleNode>) {
                    visit(node);
                }
            },
            declaration);
    }
}

}  // namespace program_facts
