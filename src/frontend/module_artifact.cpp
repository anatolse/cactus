#include "frontend/module_artifact.hpp"
#include "common/ast_expressions.hpp"
#include "common/binary_io.hpp"
#include "common/template_metadata.hpp"

#include "frontend/symbol_identity.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <fstream>
#include <type_traits>
#include <vector>

namespace cactus {

namespace fs = std::filesystem;

namespace {

// Map entries in canonical-id order, so artifacts don't depend on hash order.
template <typename Map>
std::vector<const typename Map::value_type*> sorted_by_canonical_id(const Map& table) {
    std::vector<const typename Map::value_type*> ordered;
    ordered.reserve(table.size());
    for (const auto& entry : table) {
        ordered.push_back(&entry);
    }
    std::ranges::sort(ordered, [](const auto* left, const auto* right) {
        return make_canonical_id(left->first) < make_canonical_id(right->first);
    });
    return ordered;
}

}  // namespace

ModuleArtifact::ModuleArtifact(ErrorReporter& errors)
    : errors_(errors) {}

// ── Artifact filename ───────────────────────────────────────────────────────

fs::path ModuleArtifact::artifact_filename(const std::string& module_name) {
    return {module_name + ".cmod"};
}

// ── Write helpers ───────────────────────────────────────────────────────────

void ModuleArtifact::write_u8(std::ostream& out, uint8_t v) {
    binary_io::write_uint(out, v);
}

void ModuleArtifact::write_u32(std::ostream& out, uint32_t v) {
    binary_io::write_uint(out, v);
}

void ModuleArtifact::write_u64(std::ostream& out, uint64_t v) {
    binary_io::write_uint(out, v);
}

void ModuleArtifact::write_i64(std::ostream& out, int64_t v) {
    write_u64(out, static_cast<uint64_t>(v));
}

void ModuleArtifact::write_double(std::ostream& out, double v) {
    static_assert(sizeof(double) == sizeof(uint64_t));
    write_u64(out, std::bit_cast<uint64_t>(v));
}

void ModuleArtifact::write_bool(std::ostream& out, bool v) {
    write_u8(out, v ? 1 : 0);
}

void ModuleArtifact::write_str(std::ostream& out, const std::string& s) {
    binary_io::write_string(out, s);
}

void ModuleArtifact::write_symbol_id(std::ostream& out, const SymbolId& symbol) {
    write_u8(out, static_cast<uint8_t>(symbol.kind));
    write_str(out, symbol.module.name);
    write_str(out, symbol.local_name);
}

void ModuleArtifact::write_optional_symbol_id(std::ostream& out, const std::optional<SymbolId>& symbol) {
    write_bool(out, symbol.has_value());
    if (symbol.has_value()) {
        write_symbol_id(out, *symbol);
    }
}

void ModuleArtifact::write_phase_rate(std::ostream& out, const std::optional<PhaseRate>& rate) {
    write_bool(out, rate.has_value());
    if (rate.has_value()) {
        write_symbol_id(out, rate->entity);
        write_symbol_id(out, rate->trait);
        write_str(out, rate->field);
    }
}

void ModuleArtifact::write_trigger(std::ostream& out, const ResolvedHandlerTrigger& trigger) {
    write_u8(out, static_cast<uint8_t>(trigger.kind));
    write_symbol_id(out, trigger.symbol);
}

void ModuleArtifact::write_handler_identity(std::ostream& out, const HandlerIdentity& identity) {
    write_symbol_id(out, identity.rule);
    write_trigger(out, identity.trigger);
}

void ModuleArtifact::write_declaration_order(std::ostream& out, const DeclarationOrder& order) {
    write_u64(out, order.module_index);
    write_u64(out, order.declaration_index);
    write_u64(out, order.handler_index);
}

void ModuleArtifact::write_location(std::ostream& out, const SourceLocation& location) {
    write_str(out, location.filename);
    write_i64(out, location.line);
    write_i64(out, location.column);
}

void ModuleArtifact::write_type_info(std::ostream& out, const TypeInfo& t) {
    write_u8(out, static_cast<uint8_t>(t.kind));
    write_str(out, t.name);
    write_bool(out, t.is_let);
    write_bool(out, t.is_persist);
    write_bool(out, t.is_pub);

    // Optional canonical symbol identity (for Enum/Struct field types)
    write_bool(out, t.symbol_id.has_value());
    if (t.symbol_id.has_value()) {
        write_u8(out, static_cast<uint8_t>(t.symbol_id->kind));
        write_str(out, t.symbol_id->module.name);
        write_str(out, t.symbol_id->local_name);
    }

    // For List: write element type
    bool has_element = (t.kind == TypeKind::List && t.element);
    write_bool(out, has_element);
    if (has_element) {
        write_type_info(out, *t.element);
    }

    // For Func: write params + return type
    write_u32(out, static_cast<uint32_t>(t.params.size()));
    for (const auto& p : t.params) {
        write_type_info(out, p);
    }
    bool has_ret = (t.kind == TypeKind::Func && t.ret);
    write_bool(out, has_ret);
    if (has_ret) {
        write_type_info(out, *t.ret);
    }
}

void ModuleArtifact::write_field(std::ostream& out, const ResolvedField& field) {
    write_str(out, field.name);
    write_bool(out, field.is_let);
    write_bool(out, field.is_var);
    write_bool(out, field.is_persist);
    write_bool(out, field.is_pub);
    write_bool(out, field.has_default);
    write_bool(out, field.is_synthesized);
    write_bool(out, field.is_completion_only);
    write_bool(out, field.is_cell);
    write_type_info(out, field.type);
    write_bool(out, field.source_binding.has_value());
    if (field.source_binding.has_value()) {
        write_bool(out, field.source_binding->kind == PhaseFieldSource::Kind::UpstreamPhase);
        write_symbol_id(out, field.source_binding->source);
        write_str(out, field.source_binding->member);
    }
    write_bool(out, field.range.has_value());
    if (field.range.has_value()) {
        write_expression(out, *field.range->lo);
        write_expression(out, *field.range->hi);
        write_symbol_vector(out, field.range->containers);
    }
    write_bool(out, field.clamp.has_value());
    if (field.clamp.has_value()) {
        for (const auto* bound : {&field.clamp->min, &field.clamp->max}) {
            write_bool(out, bound->has_value());
            if (!bound->has_value()) {
                continue;
            }
            write_expression(out, *(*bound)->expr);
            write_str(out, (*bound)->let_field);
        }
    }
}

void ModuleArtifact::write_traits(std::ostream& out,
                                  const std::unordered_map<std::string, ResolvedTrait>& traits,
                                  const std::string& module_name) {
    write_u32(out, static_cast<uint32_t>(traits.size()));
    for (const auto& [name, trait] : traits) {
        write_str(out, trait.name);
        // Write canonical identity as stored; the linker derives it from src_module_name
        // when canonical_id is absent, so we must not silently derive here or the loader
        // would see a non-empty canonical_id and treat it as an explicit map key.
        const std::string& mod = trait.module_name.empty() ? module_name : trait.module_name;
        write_str(out, mod);
        write_str(out, trait.canonical_id);
        write_optional_symbol_id(out, trait.symbol_id);
        write_bool(out, trait.is_pub);
        write_bool(out, trait.is_stdlib);
        write_bool(out, trait.is_single);
        write_bool(out, trait.kept_by.has_value());
        if (trait.kept_by.has_value()) {
            write_str(out, *trait.kept_by);
        }
        write_optional_symbol_id(out, trait.state);
        write_bool(out, trait.lost_link.has_value());
        if (trait.lost_link.has_value()) {
            write_symbol_id(out, trait.lost_link->holder);
            write_str(out, trait.lost_link->field);
        }
        write_u32(out, static_cast<uint32_t>(trait.fields.size()));
        for (const auto& field : trait.fields) {
            write_field(out, field);
        }
        write_u32(out, static_cast<uint32_t>(trait.dimensions.size()));
        for (const auto& dimension : trait.dimensions) {
            write_str(out, dimension.name);
            write_type_info(out, dimension.type);
            write_bool(out, dimension.range.has_value());
            if (dimension.range.has_value()) {
                write_expression(out, *dimension.range->lo);
                write_expression(out, *dimension.range->hi);
            }
        }
    }
}

void ModuleArtifact::write_relations(std::ostream& out,
                                     const std::unordered_map<std::string, ResolvedRelation>& relations) {
    write_u32(out, static_cast<uint32_t>(relations.size()));
    for (const auto& [name, relation] : relations) {
        write_str(out, relation.name);
        write_str(out, relation.module_name);
        write_str(out, relation.canonical_id);
        write_optional_symbol_id(out, relation.symbol_id);
        write_bool(out, relation.is_pub);
        for (const auto* end : {&relation.from, &relation.to}) {
            write_symbol_id(out, end->trait);
            write_bool(out, end->one);
        }
        write_bool(out, relation.kept_by.has_value());
        if (relation.kept_by.has_value()) {
            write_str(out, *relation.kept_by);
        }
        write_u32(out, static_cast<uint32_t>(relation.fields.size()));
        for (const auto& field : relation.fields) {
            write_field(out, field);
        }
        write_bool(out, relation.derivation.has_value());
        if (const auto& derivation = relation.derivation; derivation.has_value()) {
            write_u8(out, static_cast<uint8_t>(derivation->kind));
            write_symbol_id(out, derivation->source);
            write_bool(out, derivation->cost_field.has_value());
            if (derivation->cost_field.has_value()) {
                write_str(out, *derivation->cost_field);
            }
        }
    }
}

void ModuleArtifact::write_states(std::ostream& out, const std::unordered_map<std::string, ResolvedState>& states) {
    write_u32(out, static_cast<uint32_t>(states.size()));
    for (const auto& [name, state] : states) {
        write_symbol_id(out, *state.symbol_id);
        write_bool(out, state.is_pub);
        write_u32(out, static_cast<uint32_t>(state.variants.size()));
        for (const auto& variant : state.variants) {
            write_str(out, variant.name);
            write_bool(out, variant.is_final);
            write_location(out, variant.location);
            write_u32(out, static_cast<uint32_t>(variant.exits.size()));
            for (const auto& exit : variant.exits) {
                write_str(out, exit.variant);
                write_location(out, exit.location);
            }
        }
    }
}

std::unordered_map<std::string, ResolvedState> ModuleArtifact::read_states(std::istream& in) {
    std::unordered_map<std::string, ResolvedState> states;
    const auto count = read_u32(in);
    for (uint32_t i = 0; i < count && in.good(); ++i) {
        ResolvedState state;
        const auto symbol  = read_symbol_id(in);
        state.name         = symbol.local_name;
        state.module_name  = symbol.module.name;
        state.canonical_id = make_canonical_id(symbol);
        state.symbol_id    = symbol;
        state.is_pub       = read_bool(in);
        const auto variant_count = read_u32(in);
        for (uint32_t j = 0; j < variant_count && in.good(); ++j) {
            ResolvedStateVariant variant;
            variant.name           = read_str(in);
            variant.is_final       = read_bool(in);
            variant.location       = read_location(in);
            const auto exit_count  = read_u32(in);
            for (uint32_t k = 0; k < exit_count && in.good(); ++k) {
                auto target = read_str(in);
                variant.exits.push_back(StateExit{.variant = std::move(target), .location = read_location(in)});
            }
            state.variants.push_back(std::move(variant));
        }
        states[state.name] = std::move(state);
    }
    return states;
}

// Constants go out in dependency order, so the order needs no separate section.
void ModuleArtifact::write_consts(std::ostream& out, const DecoratedProgram& program) {
    write_u32(out, static_cast<uint32_t>(program.const_order.size()));
    for (const auto& symbol : program.const_order) {
        const auto& constant = program.consts.at(symbol.local_name);
        write_symbol_id(out, symbol);
        write_type_info(out, constant.type);
        write_bool(out, constant.glsl_portable);
    }
}

void ModuleArtifact::read_consts(std::istream& in, DecoratedProgram& program) {
    const auto count = read_u32(in);
    for (uint32_t i = 0; i < count && in.good(); ++i) {
        ResolvedConst constant;
        const auto symbol     = read_symbol_id(in);
        constant.name         = symbol.local_name;
        constant.module_name  = symbol.module.name;
        constant.canonical_id = make_canonical_id(symbol);
        constant.symbol_id    = symbol;
        constant.type         = read_type_info(in);
        constant.glsl_portable = read_bool(in);
        program.consts[symbol.local_name] = std::move(constant);
        program.const_order.push_back(symbol);
    }
}

void ModuleArtifact::write_structs(std::ostream& out,
                                   const std::unordered_map<std::string, ResolvedStruct>& structs,
                                   const std::string& module_name) {
    write_u32(out, static_cast<uint32_t>(structs.size()));
    for (const auto& [name, strct] : structs) {
        write_str(out, strct.name);
        const std::string& mod = strct.module_name.empty() ? module_name : strct.module_name;
        write_str(out, mod);
        write_str(out, strct.canonical_id);
        write_optional_symbol_id(out, strct.symbol_id);
        write_u32(out, static_cast<uint32_t>(strct.fields.size()));
        for (const auto& field : strct.fields) {
            write_field(out, field);
        }
    }
}

void ModuleArtifact::write_enums(std::ostream& out,
                                 const std::unordered_map<std::string, ResolvedEnum>& enums,
                                 const std::string& module_name) {
    write_u32(out, static_cast<uint32_t>(enums.size()));
    for (const auto& [name, enm] : enums) {
        write_str(out, enm.name);
        const std::string& mod = enm.module_name.empty() ? module_name : enm.module_name;
        write_str(out, mod);
        write_str(out, enm.canonical_id);
        write_optional_symbol_id(out, enm.symbol_id);
        write_u32(out, static_cast<uint32_t>(enm.variants.size()));
        for (const auto& v : enm.variants) {
            write_str(out, v);
        }
    }
}

void ModuleArtifact::write_funcs(std::ostream& out,
                                 const std::unordered_map<std::string, ResolvedFunc>& funcs,
                                 const std::string& module_name) {
    write_u32(out, static_cast<uint32_t>(funcs.size()));
    for (const auto& [name, func] : funcs) {
        write_str(out, func.name);
        const std::string& mod = func.module_name.empty() ? module_name : func.module_name;
        write_str(out, mod);
        write_str(out, func.canonical_id);
        write_optional_symbol_id(out, func.symbol_id);
        write_bool(out, func.is_pub);
        write_bool(out, func.is_extern);
        write_bool(out, func.is_stdlib);
        write_bool(out, func.effect_summary.has_value());
        if (func.effect_summary.has_value()) {
            write_string_set(out, *func.effect_summary);
        }
        write_u32(out, static_cast<uint32_t>(func.params.size()));
        for (const auto& p : func.params) {
            write_str(out, p.name);
            write_type_info(out, p.type);
            write_field_access(out, p.reads);
        }
        write_bool(out, func.stage_translatable);
        write_str(out, func.stage_blocker);
        write_str(out, func.fragment_only_call);
        bool has_ret = func.return_type.has_value();
        write_bool(out, has_ret);
        if (has_ret) {
            write_type_info(out, *func.return_type);
        }
    }
}

void ModuleArtifact::write_events(std::ostream& out,
                                  const std::unordered_map<std::string, ResolvedEvent>& events,
                                  const std::string& module_name) {
    write_u32(out, static_cast<uint32_t>(events.size()));
    for (const auto& [name, event] : events) {
        write_str(out, event.name);
        write_str(out, event.module_name.empty() ? module_name : event.module_name);
        write_str(out, event.canonical_id);
        write_optional_symbol_id(out, event.symbol_id);
        write_bool(out, event.is_pub);
        write_bool(out, event.is_external);
        write_u32(out, static_cast<uint32_t>(event.fields.size()));
        for (const auto& field : event.fields) {
            write_field(out, field);
        }
    }
}

void ModuleArtifact::write_phases(std::ostream& out,
                                  const std::unordered_map<std::string, ResolvedPhase>& phases,
                                  const std::string& module_name) {
    write_u32(out, static_cast<uint32_t>(phases.size()));
    for (const auto& [name, phase] : phases) {
        write_str(out, phase.name);
        write_str(out, phase.module_name.empty() ? module_name : phase.module_name);
        write_str(out, phase.canonical_id);
        write_optional_symbol_id(out, phase.symbol_id);
        write_bool(out, phase.is_pub);
        write_bool(out, phase.has_every);
        write_bool(out, phase.has_max);
        write_u32(out, static_cast<uint32_t>(phase.fields.size()));
        for (const auto& field : phase.fields) {
            write_field(out, field);
        }
        write_u32(out, static_cast<uint32_t>(phase.from_sources.size()));
        for (const auto& trigger : phase.from_sources) {
            write_trigger(out, trigger);
        }
        write_u32(out, static_cast<uint32_t>(phase.after_phases.size()));
        for (const auto& trigger : phase.after_phases) {
            write_trigger(out, trigger);
        }
        write_symbol_vector(out, phase.upstream_phases);
        write_optional_symbol_id(out, phase.runtime_root);
        write_bool(out, phase.every_seconds.has_value());
        if (phase.every_seconds.has_value()) {
            write_double(out, *phase.every_seconds);
            write_i64(out, phase.every_units.value_or(0));
        }
        write_bool(out, phase.max_repetitions.has_value());
        if (phase.max_repetitions.has_value()) {
            write_i64(out, *phase.max_repetitions);
        }
        write_phase_rate(out, phase.rate);
    }
}

void ModuleArtifact::write_string_set(std::ostream& out, const std::unordered_set<std::string>& values) {
    std::vector<std::string> ordered(values.begin(), values.end());
    std::ranges::sort(ordered);
    ModuleArtifact::write_u32(out, static_cast<uint32_t>(ordered.size()));
    for (const auto& value : ordered) {
        ModuleArtifact::write_str(out, value);
    }
}

void ModuleArtifact::write_symbol_set(std::ostream& out, const std::unordered_set<SymbolId>& values) {
    std::vector<SymbolId> ordered(values.begin(), values.end());
    std::ranges::sort(ordered, [](const SymbolId& left, const SymbolId& right) {
        return make_canonical_id(left) < make_canonical_id(right);
    });
    write_u32(out, static_cast<uint32_t>(ordered.size()));
    for (const auto& value : ordered) {
        write_symbol_id(out, value);
    }
}

void ModuleArtifact::write_symbol_vector(std::ostream& out, const std::vector<SymbolId>& values) {
    write_u32(out, static_cast<uint32_t>(values.size()));
    for (const auto& value : values) {
        write_symbol_id(out, value);
    }
}

void ModuleArtifact::write_entity_targets(std::ostream& out, const std::vector<EntityTarget>& targets) {
    write_u32(out, static_cast<uint32_t>(targets.size()));
    for (const auto& target : targets) {
        write_u8(out, static_cast<uint8_t>(target.kind));
        write_u64(out, static_cast<uint64_t>(target.binding_index));
        write_optional_symbol_id(out, target.symbol);
    }
}

void ModuleArtifact::write_feed(std::ostream& out, const FeedNode& node) {  // NOLINT(misc-no-recursion) -- the tree mirrors the handler body
    write_u8(out, static_cast<uint8_t>(node.kind));
    write_optional_symbol_id(out, node.symbol);
    write_u8(out, static_cast<uint8_t>(node.command));
    write_bool(out, node.targeted);
    write_bool(out, node.returns);
    write_u32(out, static_cast<uint32_t>(node.children.size()));
    for (const auto& child : node.children) {
        write_feed(out, child);
    }
}

void ModuleArtifact::write_field_access(std::ostream& out, const FieldAccess& access) {
    write_bool(out, access.all);
    write_u32(out, static_cast<uint32_t>(access.fields.size()));
    for (const auto& field : access.fields) {
        write_str(out, field);
    }
}

void ModuleArtifact::write_field_table(std::ostream& out, const std::unordered_map<SymbolId, FieldAccess>& table) {
    const auto ordered = sorted_by_canonical_id(table);
    write_u32(out, static_cast<uint32_t>(ordered.size()));
    for (const auto* entry : ordered) {
        write_symbol_id(out, entry->first);
        write_field_access(out, entry->second);
    }
}

void ModuleArtifact::write_write_kinds(
    std::ostream& out, const std::unordered_map<SymbolId, std::map<std::string, FieldWriteKind>>& table) {
    const auto ordered = sorted_by_canonical_id(table);
    write_u32(out, static_cast<uint32_t>(ordered.size()));
    for (const auto* entry : ordered) {
        write_symbol_id(out, entry->first);
        write_u32(out, static_cast<uint32_t>(entry->second.size()));
        for (const auto& [field, kind] : entry->second) {
            write_str(out, field);
            write_u8(out, static_cast<uint8_t>(kind.kind));
            write_u8(out, static_cast<uint8_t>(kind.op));
        }
    }
}

void ModuleArtifact::write_named_field_table(std::ostream& out, const NamedFieldTable& table) {
    const auto ordered = sorted_by_canonical_id(table);
    write_u32(out, static_cast<uint32_t>(ordered.size()));
    for (const auto* entry : ordered) {
        write_symbol_id(out, entry->first);
        write_field_table(out, entry->second);
    }
}

void ModuleArtifact::write_entities(std::ostream& out, const std::unordered_map<std::string, ImportedEntity>& entities) {
    std::vector<const ImportedEntity*> ordered;
    ordered.reserve(entities.size());
    for (const auto& entry : entities) {
        ordered.push_back(&entry.second);
    }
    std::ranges::sort(ordered, [](const auto* left, const auto* right) { return left->name < right->name; });
    write_u32(out, static_cast<uint32_t>(ordered.size()));
    for (const auto* entity : ordered) {
        write_str(out, entity->name);
        write_str(out, entity->module_name);
        write_symbol_id(out, entity->symbol_id);
        write_symbol_vector(out, entity->traits);
    }
}

void ModuleArtifact::write_string_vector(std::ostream& out, const std::vector<std::string>& values) {
    write_u32(out, static_cast<uint32_t>(values.size()));
    for (const auto& value : values) {
        write_str(out, value);
    }
}

void ModuleArtifact::write_dep_graph(std::ostream& out, const std::vector<RuleDependency>& graph) {
    write_u32(out, static_cast<uint32_t>(graph.size()));
    for (const auto& dep : graph) {
        write_str(out, dep.rule_name);
        write_optional_symbol_id(out, dep.rule_id);
        // reads
        write_u32(out, static_cast<uint32_t>(dep.reads.size()));
        for (const auto& r : dep.reads) {
            write_str(out, r);
        }
        // writes
        write_u32(out, static_cast<uint32_t>(dep.writes.size()));
        for (const auto& w : dep.writes) {
            write_str(out, w);
        }
        // emits
        write_u32(out, static_cast<uint32_t>(dep.emits.size()));
        for (const auto& e : dep.emits) {
            write_str(out, e);
        }
        // after_rules (canonical rule IDs, task 4.3)
        write_u32(out, static_cast<uint32_t>(dep.after_rules.size()));
        for (const auto& a : dep.after_rules) {
            write_str(out, a);
        }
        write_symbol_vector(out, dep.resolved_after_rule_ids);
    }
}

void ModuleArtifact::write_expr_path(std::ostream& out, const ExprPath& path) {
    write_u32(out, static_cast<uint32_t>(path.size()));
    for (const auto step : path) {
        write_u8(out, step);
    }
}

void ModuleArtifact::write_equality_key(std::ostream& out, const EqualityJoinKey& key) {
    write_u64(out, static_cast<uint64_t>(key.predicate_index));
    write_u64(out, static_cast<uint64_t>(key.binding));
    write_expr_path(out, key.member);
    write_expr_path(out, key.query);
    write_u8(out, static_cast<uint8_t>(key.domain));
    write_optional_symbol_id(out, key.trait);
    write_str(out, key.field);
    write_str(out, key.container);
}

void ModuleArtifact::write_equality_join(std::ostream& out, const std::optional<EqualityJoinPlan>& join) {
    write_bool(out, join.has_value());
    if (!join.has_value()) {
        return;
    }
    const auto& plan = *join;
    write_u32(out, static_cast<uint32_t>(plan.lookup_sides.size()));
    for (const auto side : plan.lookup_sides) {
        write_u64(out, static_cast<uint64_t>(side));
    }
    const auto write_keys = [&](const std::vector<EqualityJoinKey>& keys) {
        write_u32(out, static_cast<uint32_t>(keys.size()));
        for (const auto& key : keys) {
            write_equality_key(out, key);
        }
    };
    write_keys(plan.keys);
    write_u32(out, static_cast<uint32_t>(plan.branches.size()));
    for (const auto& branch : plan.branches) {
        write_keys(branch);
    }
}

void ModuleArtifact::write_pair_plan(std::ostream& out, const PairPlan& plan) {
    write_u8(out, static_cast<uint8_t>(plan.kind));
    const auto write_rows = [&](const std::optional<RelationRowsPlan>& rows) {
        write_bool(out, rows.has_value());
        if (rows.has_value()) {
            write_u64(out, static_cast<uint64_t>(rows->predicate_index));
            write_expr_path(out, rows->test);
            write_bool(out, rows->left_is_from);
        }
    };
    const auto write_optional_expression = [&](const std::shared_ptr<const ExprNode>& expression) {
        write_bool(out, expression != nullptr);
        if (expression != nullptr) {
            write_expression(out, *expression);
        }
    };
    write_rows(plan.rows);
    write_u32(out, static_cast<uint32_t>(plan.union_branches.size()));
    for (const auto& branch : plan.union_branches) {
        write_bool(out, branch.identity.has_value());
        if (branch.identity.has_value()) {
            write_equality_key(out, *branch.identity);
        }
        write_rows(branch.rows);
    }
    write_bool(out, plan.grid.has_value());
    if (plan.grid.has_value()) {
        write_u64(out, static_cast<uint64_t>(plan.grid->region_binding));
        write_symbol_id(out, plan.grid->trait);
        write_str(out, plan.grid->container);
        write_u32(out, static_cast<uint32_t>(plan.grid->axes.size()));
        for (const auto& axis : plan.grid->axes) {
            write_str(out, axis.field);
            write_u8(out, static_cast<uint8_t>(axis.domain));
            write_optional_expression(axis.lo);
            write_optional_expression(axis.hi);
            write_optional_expression(axis.center);
        }
        write_optional_expression(plan.grid->radius_sq);
    }
    write_bool(out, plan.bounded.has_value());
    if (plan.bounded.has_value()) {
        write_u64(out, static_cast<uint64_t>(plan.bounded->binding));
        write_u64(out, static_cast<uint64_t>(plan.bounded->bound));
    }
    write_location(out, plan.location);
    write_bool(out, plan.warned);
}

void ModuleArtifact::write_tree_access(std::ostream& out, const std::optional<TreeAccess>& access) {
    write_bool(out, access.has_value());
    if (!access.has_value()) {
        return;
    }
    const auto write_binding = [&out](const std::optional<std::size_t>& binding) {
        write_bool(out, binding.has_value());
        write_u64(out, static_cast<uint64_t>(binding.value_or(0)));
    };
    write_binding(access->target);
    write_u8(out, static_cast<uint8_t>(access->step));
    write_location(out, access->join);
    write_u32(out, static_cast<uint32_t>(access->reads.size()));
    for (const auto& read : access->reads) {
        write_symbol_id(out, read.trait);
        write_binding(read.binding);
        write_location(out, read.location);
        write_bool(out, read.kept);
    }
    write_u32(out, static_cast<uint32_t>(access->blockers.size()));
    for (const auto& blocker : access->blockers) {
        write_str(out, blocker.reason);
        write_location(out, blocker.location);
    }
}

void ModuleArtifact::write_contract(std::ostream& out, const HandlerContract& contract) {
    write_u8(out, static_cast<uint8_t>(contract.domain_kind));
    write_symbol_vector(out, contract.selection);
    write_symbol_vector(out, contract.exclusion);
    write_u32(out, static_cast<uint32_t>(contract.pair_bindings.size()));
    for (const auto& binding : contract.pair_bindings) {
        write_str(out, binding.name);
        write_symbol_vector(out, binding.required_traits);
        write_symbol_vector(out, binding.excluded_traits);
        write_optional_symbol_id(out, binding.relation);
    }
    write_symbol_set(out, contract.reads);
    write_u32(out, static_cast<uint32_t>(contract.bound_reads.size()));
    for (const auto& access : contract.bound_reads) {
        write_u64(out, static_cast<uint64_t>(access.binding_index));
        write_symbol_id(out, access.trait);
    }
    write_symbol_set(out, contract.writes);
    write_symbol_set(out, contract.storage_writes);
    write_field_table(out, contract.read_fields);
    write_field_table(out, contract.write_fields);
    write_write_kinds(out, contract.write_kinds);
    write_symbol_set(out, contract.projects);
    write_symbol_set(out, contract.observed_membership);
    write_symbol_set(out, contract.own_row_traits);
    write_named_field_table(out, contract.named_reads);
    write_named_field_table(out, contract.named_writes);
    write_u32(out, static_cast<uint32_t>(contract.named_requirements.size()));
    for (const auto& requirement : contract.named_requirements) {
        write_symbol_id(out, requirement.entity);
        write_symbol_id(out, requirement.trait);
    }
    write_symbol_set(out, contract.emits);
    write_u32(out, static_cast<uint32_t>(contract.commands.size()));
    for (const auto& command : contract.commands) {
        write_u8(out, static_cast<uint8_t>(command.kind));
        write_optional_symbol_id(out, command.target);
        write_bool(out, command.patched.has_value());
        if (command.patched.has_value()) {
            write_field_access(out, *command.patched);
        }
        write_entity_targets(out, command.entities);
        write_u32(out, static_cast<uint32_t>(command.sources.size()));
        for (const auto& source : command.sources) {
            write_str(out, source.variant);
            write_location(out, source.location);
        }
        write_u32(out, static_cast<uint32_t>(command.sites.size()));
        for (const auto& site : command.sites) {
            write_location(out, site);
        }
        write_bool(out, command.attaches);
        write_bool(out, command.sure_ends.from);
        write_bool(out, command.sure_ends.to);
    }
    write_symbol_vector(out, contract.native_spawns);
    write_feed(out, contract.feed);
    write_u32(out, static_cast<uint32_t>(contract.projections.size()));
    for (const auto& projection : contract.projections) {
        write_symbol_id(out, projection.trait);
        write_entity_targets(out, projection.entities);
        write_field_access(out, projection.fields);
    }
    write_string_set(out, contract.effects);
    write_string_set(out, contract.effect_acts);
    write_u8(out, static_cast<uint8_t>(contract.iteration_order));
    for (const auto& flags :
         {contract.binding_order.seen, contract.binding_order.by_commands, contract.binding_order.kept_rows}) {
        write_bool(out, flags[0]);
        write_bool(out, flags[1]);
    }
    write_bool(out, contract.prefix_fold.has_value());
    if (contract.prefix_fold.has_value()) {
        write_location(out, contract.prefix_fold->older);
        write_bool(out, contract.prefix_fold->newest_first);
        write_str(out, contract.prefix_fold->blocker);
        write_location(out, contract.prefix_fold->blocker_location);
    }
    write_tree_access(out, contract.tree_access);
    write_u32(out, static_cast<uint32_t>(contract.older_calls.size()));
    for (const auto& location : contract.older_calls) {
        write_location(out, location);
    }
    write_u32(out, static_cast<uint32_t>(contract.world_scans.size()));
    for (const auto& scan : contract.world_scans) {
        write_symbol_id(out, scan.callee);
        write_symbol_vector(out, scan.filter);
        write_location(out, scan.location);
        write_bool(out, scan.enclosing.has_value());
        if (scan.enclosing.has_value()) {
            write_u64(out, static_cast<uint64_t>(*scan.enclosing));
        }
    }
    write_u32(out, static_cast<uint32_t>(contract.ordered_queries.size()));
    for (const auto& query : contract.ordered_queries) {
        write_symbol_id(out, query.callee);
        write_symbol_vector(out, query.required);
        write_symbol_vector(out, query.excluded);
    }
    write_u32(out, static_cast<uint32_t>(contract.key_lookups.size()));
    for (const auto& lookup : contract.key_lookups) {
        write_str(out, lookup.key);
        write_location(out, lookup.location);
    }

    write_bool(out, contract.spatial_join.has_value());
    if (contract.spatial_join.has_value()) {
        const auto& plan = *contract.spatial_join;
        const auto write_shape = [&out](const SpatialShape& shape) {
            write_u64(out, static_cast<uint64_t>(shape.binding_index));
            write_u8(out, static_cast<uint8_t>(shape.kind));
            write_u32(out, static_cast<uint32_t>(shape.slots.size()));
            for (const auto& slot : shape.slots) {
                write_expr_path(out, slot);
            }
        };
        write_u8(out, static_cast<uint8_t>(plan.dimension));
        write_shape(plan.left);
        write_shape(plan.right);
        write_u64(out, static_cast<uint64_t>(plan.matched_predicate_index));
        write_u8(out, static_cast<uint8_t>(plan.source));
    }

    write_equality_join(out, contract.equality_join);
    write_pair_plan(out, contract.pair_plan);

    write_bool(out, contract.reduction.has_value());
    if (contract.reduction.has_value()) {
        const auto& plan = *contract.reduction;
        write_bool(out, plan.group_binding.has_value());
        write_u64(out, static_cast<uint64_t>(plan.group_binding.value_or(0)));
        write_u32(out, static_cast<uint32_t>(plan.reducers.size()));
        for (const auto kind : plan.reducers) {
            write_u8(out, static_cast<uint8_t>(kind));
        }
    }

    for (const auto* stages : {&contract.staging.where, &contract.staging.order_by, &contract.staging.reducers}) {
        write_u32(out, static_cast<uint32_t>(stages->size()));
        for (const auto stage : *stages) {
            write_u8(out, static_cast<uint8_t>(stage));
        }
    }
}

void ModuleArtifact::write_handler_contracts(std::ostream& out, const std::vector<InferredHandlerContract>& contracts) {
    write_u32(out, static_cast<uint32_t>(contracts.size()));
    for (const auto& contract : contracts) {
        write_symbol_id(out, contract.rule);
        write_trigger(out, contract.trigger);
        write_contract(out, contract);
    }
}

void ModuleArtifact::write_execution_graph(std::ostream& out, const ExecutionGraph& graph) {
    write_u32(out, static_cast<uint32_t>(graph.phases.size()));
    for (const auto& phase : graph.phases) {
        write_symbol_id(out, phase.phase);
        write_u32(out, static_cast<uint32_t>(phase.source_dependencies.size()));
        for (const auto& trigger : phase.source_dependencies) {
            write_trigger(out, trigger);
        }
        write_symbol_vector(out, phase.completion_dependencies);
        write_u32(out, static_cast<uint32_t>(phase.fields.size()));
        for (const auto& field : phase.fields) {
            write_field(out, field);
        }
        write_optional_symbol_id(out, phase.runtime_root);
        write_bool(out, phase.every_seconds.has_value());
        if (phase.every_seconds.has_value()) {
            write_double(out, *phase.every_seconds);
            write_i64(out, phase.every_units.value_or(0));
        }
        write_bool(out, phase.max_repetitions.has_value());
        if (phase.max_repetitions.has_value()) {
            write_i64(out, *phase.max_repetitions);
        }
        write_phase_rate(out, phase.rate);
        write_declaration_order(out, phase.declaration_order);
    }

    write_u32(out, static_cast<uint32_t>(graph.handlers.size()));
    for (const auto& handler : graph.handlers) {
        write_handler_identity(out, handler.identity);
        write_u8(out, static_cast<uint8_t>(handler.implementation));
        write_contract(out, handler.contract);
        write_u32(out, static_cast<uint32_t>(handler.explicit_after.size()));
        for (const auto& identity : handler.explicit_after) {
            write_handler_identity(out, identity);
        }
        write_optional_symbol_id(out, handler.group);
        write_optional_symbol_id(out, handler.kept);
        write_declaration_order(out, handler.declaration_order);
        write_location(out, handler.location);
    }

    write_u32(out, static_cast<uint32_t>(graph.drawing_rules.size()));
    for (const auto& plan : graph.drawing_rules) {
        write_symbol_id(out, plan.rule);
        write_handler_identity(out, plan.vertex_handler);
        write_handler_identity(out, plan.fragment_handler);
    }

    write_u32(out, static_cast<uint32_t>(graph.schedule_edges.size()));
    for (const auto& edge : graph.schedule_edges) {
        write_handler_identity(out, edge.before);
        write_handler_identity(out, edge.after);
        write_u8(out, static_cast<uint8_t>(edge.kind));
        write_u8(out, static_cast<uint8_t>(edge.orientation));
        write_symbol_vector(out, edge.trait_provenance);
        write_u32(out, static_cast<uint32_t>(edge.field_provenance.size()));
        for (const auto& provenance : edge.field_provenance) {
            write_symbol_id(out, provenance.trait);
            write_field_access(out, provenance.access);
        }
        write_string_vector(out, edge.effect_provenance);
        write_string_vector(out, edge.channel_provenance);
    }

    write_u32(out, static_cast<uint32_t>(graph.phase_barriers.size()));
    for (const auto& edge : graph.phase_barriers) {
        write_symbol_id(out, edge.upstream_phase);
        write_handler_identity(out, edge.downstream_handler);
    }

    write_u32(out, static_cast<uint32_t>(graph.event_flows.size()));
    for (const auto& edge : graph.event_flows) {
        write_handler_identity(out, edge.producer);
        write_symbol_id(out, edge.event);
        write_handler_identity(out, edge.consumer);
        write_bool(out, edge.delayed);
    }

    write_u32(out, static_cast<uint32_t>(graph.lifecycle_flows.size()));
    for (const auto& edge : graph.lifecycle_flows) {
        write_handler_identity(out, edge.producer);
        write_symbol_id(out, edge.trait);
        write_bool(out, edge.added);
        write_handler_identity(out, edge.consumer);
        write_bool(out, edge.delayed);
    }

    write_u32(out, static_cast<uint32_t>(graph.activation_depths.size()));
    for (const auto& depth : graph.activation_depths) {
        write_u8(out, static_cast<uint8_t>(depth.kind));
        write_optional_symbol_id(out, depth.symbol);
        write_u32(out, depth.depth);
        write_bool(out, depth.produces_delays);
    }

    write_u32(out, static_cast<uint32_t>(graph.stable_topological_order.size()));
    for (const auto& identity : graph.stable_topological_order) {
        write_handler_identity(out, identity);
    }

    write_u32(out, static_cast<uint32_t>(graph.dependency_levels.size()));
    for (const auto& level : graph.dependency_levels) {
        write_trigger(out, level.activation);
        write_u64(out, level.index);
        write_u32(out, static_cast<uint32_t>(level.handlers.size()));
        for (const auto& identity : level.handlers) {
            write_handler_identity(out, identity);
        }
    }
    write_u32(out, static_cast<uint32_t>(graph.tree_walks.size()));
    for (const auto& walk : graph.tree_walks) {
        write_bool(out, walk.parents_first);
        write_u32(out, static_cast<uint32_t>(walk.handlers.size()));
        for (const auto& identity : walk.handlers) {
            write_handler_identity(out, identity);
        }
    }
    write_group_facts(out, graph);
}

void ModuleArtifact::write_group_facts(std::ostream& out, const ExecutionGraph& graph) {
    write_u32(out, static_cast<uint32_t>(graph.group_declarations.size()));
    for (const auto& group : graph.group_declarations) {
        write_symbol_id(out, group.group);
        write_symbol_id(out, group.phase);
        write_bool(out, group.is_pub);
        write_location(out, group.location);
        write_u32(out, static_cast<uint32_t>(group.after_groups.size()));
        for (const auto& after : group.after_groups) {
            write_symbol_id(out, after);
        }
    }

    write_u32(out, static_cast<uint32_t>(graph.group_orderings.size()));
    for (const auto& ordering : graph.group_orderings) {
        write_handler_identity(out, ordering.handler);
        write_symbol_id(out, ordering.group);
        write_u8(out, static_cast<uint8_t>(ordering.direction));
        write_location(out, ordering.location);
    }

    write_u32(out, static_cast<uint32_t>(graph.module_imports.size()));
    for (const auto& entry : graph.module_imports) {
        write_str(out, entry.module);
        write_str(out, entry.imported);
    }
}

void ModuleArtifact::write_string_pool(std::ostream& out, const StringPool& pool) {
    // We can't directly iterate over private maps, so we use size=0 as a sentinel.
    // In practice the string pool is used internally; for artifact purposes we
    // serialize a count of 0 and rebuild on load.
    write_u32(out, 0);
    // Future: serialize pool entries if direct access is added.
    (void)pool;
}

// ── Read helpers ─────────────────────────────────────────────────────────────

uint8_t ModuleArtifact::read_u8(std::istream& in) {
    return binary_io::read_uint<uint8_t>(in);
}

uint32_t ModuleArtifact::read_u32(std::istream& in) {
    return binary_io::read_uint<uint32_t>(in);
}

uint64_t ModuleArtifact::read_u64(std::istream& in) {
    return binary_io::read_uint<uint64_t>(in);
}

int64_t ModuleArtifact::read_i64(std::istream& in) {
    return static_cast<int64_t>(read_u64(in));
}

double ModuleArtifact::read_double(std::istream& in) {
    return std::bit_cast<double>(read_u64(in));
}

bool ModuleArtifact::read_bool(std::istream& in) {
    return read_u8(in) != 0;
}

std::string ModuleArtifact::read_str(std::istream& in) {
    return binary_io::read_string(in);
}

SymbolId ModuleArtifact::read_symbol_id(std::istream& in) {
    return SymbolId{.kind       = static_cast<SymbolKind>(read_u8(in)),
                    .module     = ModuleId{.name = read_str(in)},
                    .local_name = read_str(in)};
}

std::optional<SymbolId> ModuleArtifact::read_optional_symbol_id(std::istream& in) {
    if (!read_bool(in)) {
        return std::nullopt;
    }
    return read_symbol_id(in);
}

std::optional<PhaseRate> ModuleArtifact::read_phase_rate(std::istream& in) {
    if (!read_bool(in)) {
        return std::nullopt;
    }
    PhaseRate rate;
    rate.entity = read_symbol_id(in);
    rate.trait  = read_symbol_id(in);
    rate.field  = read_str(in);
    return rate;
}

ScheduleEdgeOrientation ModuleArtifact::read_orientation(std::istream& in) {
    const auto value = static_cast<ScheduleEdgeOrientation>(read_u8(in));
    switch (value) {
        case ScheduleEdgeOrientation::Explicit:
        case ScheduleEdgeOrientation::WriterBeforeReader:
        case ScheduleEdgeOrientation::ImporterBeforePublicGroup:
        case ScheduleEdgeOrientation::DerivationAfterWriters:
            return value;
    }
    in.setstate(std::ios::failbit);
    return ScheduleEdgeOrientation::Explicit;
}

ResolvedHandlerTrigger ModuleArtifact::read_trigger(std::istream& in) {
    const auto kind = read_u8(in);
    if (kind > static_cast<uint8_t>(HandlerTriggerKind::TraitRemoved)) {
        in.setstate(std::ios::failbit);
    }
    return ResolvedHandlerTrigger{.kind = static_cast<HandlerTriggerKind>(kind), .symbol = read_symbol_id(in)};
}

HandlerIdentity ModuleArtifact::read_handler_identity(std::istream& in) {
    return HandlerIdentity{.rule = read_symbol_id(in), .trigger = read_trigger(in)};
}

DeclarationOrder ModuleArtifact::read_declaration_order(std::istream& in) {
    return DeclarationOrder{
        .module_index = read_u64(in), .declaration_index = read_u64(in), .handler_index = read_u64(in)};
}

SourceLocation ModuleArtifact::read_location(std::istream& in) {
    auto filename     = read_str(in);
    const auto line   = static_cast<int>(read_i64(in));
    const auto column = static_cast<int>(read_i64(in));
    return SourceLocation{std::move(filename), line, column};
}

TypeInfo ModuleArtifact::read_type_info(std::istream& in) {
    TypeInfo t;
    t.kind       = static_cast<TypeKind>(read_u8(in));
    t.name       = read_str(in);
    t.is_let     = read_bool(in);
    t.is_persist = read_bool(in);
    t.is_pub     = read_bool(in);

    bool has_symbol_id = read_bool(in);
    if (has_symbol_id) {
        SymbolId sym;
        sym.kind        = static_cast<SymbolKind>(read_u8(in));
        sym.module.name = read_str(in);
        sym.local_name  = read_str(in);
        t.symbol_id     = sym;
    }

    bool has_element = read_bool(in);
    if (has_element) {
        t.element = std::make_shared<TypeInfo>(read_type_info(in));
    }

    uint32_t param_count = read_u32(in);
    t.params.reserve(param_count);
    for (uint32_t i = 0; i < param_count; ++i) {
        t.params.push_back(read_type_info(in));
    }

    bool has_ret = read_bool(in);
    if (has_ret) {
        t.ret = std::make_shared<TypeInfo>(read_type_info(in));
    }

    return t;
}

ResolvedField ModuleArtifact::read_field(std::istream& in) {
    ResolvedField field;
    field.name               = read_str(in);
    field.is_let             = read_bool(in);
    field.is_var             = read_bool(in);
    field.is_persist         = read_bool(in);
    field.is_pub             = read_bool(in);
    field.has_default        = read_bool(in);
    field.is_synthesized     = read_bool(in);
    field.is_completion_only = read_bool(in);
    field.is_cell            = read_bool(in);
    field.type               = read_type_info(in);
    if (read_bool(in)) {
        PhaseFieldSource binding;
        binding.kind   = read_bool(in) ? PhaseFieldSource::Kind::UpstreamPhase : PhaseFieldSource::Kind::RootEvent;
        binding.source = read_symbol_id(in);
        binding.member = read_str(in);
        field.source_binding = binding;
    }
    if (read_bool(in)) {
        ResolvedFieldRange range;
        range.lo         = read_expression(in);
        range.hi         = read_expression(in);
        range.containers = read_symbol_vector(in);
        field.range      = std::move(range);
    }
    if (read_bool(in)) {
        ResolvedFieldClamp clamp;
        for (auto* bound : {&clamp.min, &clamp.max}) {
            if (!read_bool(in)) {
                continue;
            }
            ResolvedClampBound side;
            side.expr      = read_expression(in);
            side.let_field = read_str(in);
            *bound         = std::move(side);
        }
        field.clamp = std::move(clamp);
    }
    return field;
}

std::unordered_map<std::string, ResolvedTrait> ModuleArtifact::read_traits(std::istream& in) {
    std::unordered_map<std::string, ResolvedTrait> traits;
    uint32_t count = read_u32(in);
    for (uint32_t i = 0; i < count; ++i) {
        ResolvedTrait trait;
        trait.name           = read_str(in);
        trait.module_name    = read_str(in);
        trait.canonical_id   = read_str(in);
        trait.symbol_id      = read_optional_symbol_id(in);
        trait.is_pub         = read_bool(in);
        trait.is_stdlib      = read_bool(in);
        trait.is_single      = read_bool(in);
        if (read_bool(in)) {
            trait.kept_by = read_str(in);
        }
        trait.state          = read_optional_symbol_id(in);
        if (read_bool(in)) {
            auto holder     = read_symbol_id(in);
            trait.lost_link = LostLink{.holder = std::move(holder), .field = read_str(in)};
        }
        uint32_t field_count = read_u32(in);
        trait.fields.reserve(field_count);
        for (uint32_t j = 0; j < field_count; ++j) {
            trait.fields.push_back(read_field(in));
        }
        const uint32_t dimension_count = read_u32(in);
        for (uint32_t j = 0; j < dimension_count; ++j) {
            ResolvedDimension dimension;
            dimension.name = read_str(in);
            dimension.type = read_type_info(in);
            if (read_bool(in)) {
                ResolvedFieldRange range;
                range.lo        = read_expression(in);
                range.hi        = read_expression(in);
                dimension.range = std::move(range);
            }
            trait.dimensions.push_back(std::move(dimension));
        }
        traits[trait.name] = std::move(trait);
    }
    return traits;
}

std::unordered_map<std::string, ResolvedRelation> ModuleArtifact::read_relations(std::istream& in) {
    std::unordered_map<std::string, ResolvedRelation> relations;
    const uint32_t count = read_u32(in);
    for (uint32_t i = 0; i < count && in.good(); ++i) {
        ResolvedRelation relation;
        relation.name         = read_str(in);
        relation.module_name  = read_str(in);
        relation.canonical_id = read_str(in);
        relation.symbol_id    = read_optional_symbol_id(in);
        relation.is_pub       = read_bool(in);
        for (auto* end : {&relation.from, &relation.to}) {
            end->trait = read_symbol_id(in);
            end->one   = read_bool(in);
        }
        if (read_bool(in)) {
            relation.kept_by = read_str(in);
        }
        const uint32_t field_count = read_u32(in);
        for (uint32_t j = 0; j < field_count && in.good(); ++j) {
            relation.fields.push_back(read_field(in));
        }
        if (read_bool(in)) {
            ResolvedDerivation derivation;
            derivation.kind   = static_cast<DerivationKind>(read_u8(in));
            derivation.source = read_symbol_id(in);
            if (read_bool(in)) {
                derivation.cost_field = read_str(in);
            }
            relation.derivation = std::move(derivation);
        }
        relations[relation.name] = std::move(relation);
    }
    return relations;
}

std::unordered_map<std::string, ResolvedStruct> ModuleArtifact::read_structs(std::istream& in) {
    std::unordered_map<std::string, ResolvedStruct> structs;
    uint32_t count = read_u32(in);
    for (uint32_t i = 0; i < count; ++i) {
        ResolvedStruct strct;
        strct.name           = read_str(in);
        strct.module_name    = read_str(in);
        strct.canonical_id   = read_str(in);
        strct.symbol_id      = read_optional_symbol_id(in);
        uint32_t field_count = read_u32(in);
        strct.fields.reserve(field_count);
        for (uint32_t j = 0; j < field_count; ++j) {
            strct.fields.push_back(read_field(in));
        }
        structs[strct.name] = std::move(strct);
    }
    return structs;
}

std::unordered_map<std::string, ResolvedEnum> ModuleArtifact::read_enums(std::istream& in) {
    std::unordered_map<std::string, ResolvedEnum> enums;
    uint32_t count = read_u32(in);
    for (uint32_t i = 0; i < count; ++i) {
        ResolvedEnum enm;
        enm.name           = read_str(in);
        enm.module_name    = read_str(in);
        enm.canonical_id   = read_str(in);
        enm.symbol_id      = read_optional_symbol_id(in);
        uint32_t var_count = read_u32(in);
        enm.variants.reserve(var_count);
        for (uint32_t j = 0; j < var_count; ++j) {
            enm.variants.push_back(read_str(in));
        }
        enums[enm.name] = std::move(enm);
    }
    return enums;
}

std::unordered_map<std::string, ResolvedFunc> ModuleArtifact::read_funcs(std::istream& in) {
    std::unordered_map<std::string, ResolvedFunc> funcs;
    uint32_t count = read_u32(in);
    for (uint32_t i = 0; i < count; ++i) {
        ResolvedFunc func;
        func.name         = read_str(in);
        func.module_name  = read_str(in);
        func.canonical_id = read_str(in);
        func.symbol_id    = read_optional_symbol_id(in);
        func.is_pub       = read_bool(in);
        func.is_extern    = read_bool(in);
        func.is_stdlib    = read_bool(in);
        if (read_bool(in)) {
            func.effect_summary = read_string_set(in);
        }
        uint32_t param_count = read_u32(in);
        func.params.reserve(param_count);
        for (uint32_t j = 0; j < param_count; ++j) {
            ResolvedParam p;
            p.name  = read_str(in);
            p.type  = read_type_info(in);
            p.reads = read_field_access(in);
            func.params.push_back(std::move(p));
        }
        func.stage_translatable = read_bool(in);
        func.stage_blocker      = read_str(in);
        func.fragment_only_call = read_str(in);
        bool has_ret            = read_bool(in);
        if (has_ret) {
            func.return_type = read_type_info(in);
        }
        funcs[func.name] = std::move(func);
    }
    return funcs;
}

std::unordered_map<std::string, ResolvedEvent> ModuleArtifact::read_events(std::istream& in) {
    std::unordered_map<std::string, ResolvedEvent> events;
    const auto count = read_u32(in);
    for (uint32_t i = 0; i < count; ++i) {
        ResolvedEvent event;
        event.name             = read_str(in);
        event.module_name      = read_str(in);
        event.canonical_id     = read_str(in);
        event.symbol_id        = read_optional_symbol_id(in);
        event.is_pub           = read_bool(in);
        event.is_external      = read_bool(in);
        const auto field_count = read_u32(in);
        event.fields.reserve(field_count);
        for (uint32_t j = 0; j < field_count; ++j) {
            event.fields.push_back(read_field(in));
        }
        events[event.name] = std::move(event);
    }
    return events;
}

std::unordered_map<std::string, ResolvedPhase> ModuleArtifact::read_phases(std::istream& in) {
    std::unordered_map<std::string, ResolvedPhase> phases;
    const auto count = read_u32(in);
    for (uint32_t i = 0; i < count; ++i) {
        ResolvedPhase phase;
        phase.name             = read_str(in);
        phase.module_name      = read_str(in);
        phase.canonical_id     = read_str(in);
        phase.symbol_id        = read_optional_symbol_id(in);
        phase.is_pub           = read_bool(in);
        phase.has_every        = read_bool(in);
        phase.has_max          = read_bool(in);
        const auto field_count = read_u32(in);
        phase.fields.reserve(field_count);
        for (uint32_t j = 0; j < field_count; ++j) {
            phase.fields.push_back(read_field(in));
        }
        const auto source_count = read_u32(in);
        phase.from_sources.reserve(source_count);
        for (uint32_t j = 0; j < source_count; ++j) {
            phase.from_sources.push_back(read_trigger(in));
        }
        const auto after_count = read_u32(in);
        phase.after_phases.reserve(after_count);
        for (uint32_t j = 0; j < after_count; ++j) {
            phase.after_phases.push_back(read_trigger(in));
        }
        phase.upstream_phases = read_symbol_vector(in);
        phase.runtime_root    = read_optional_symbol_id(in);
        if (read_bool(in)) {
            phase.every_seconds = read_double(in);
            phase.every_units   = read_i64(in);
        }
        if (read_bool(in)) {
            phase.max_repetitions = read_i64(in);
        }
        phase.rate = read_phase_rate(in);
        phases[phase.name] = std::move(phase);
    }
    return phases;
}

std::unordered_set<std::string> ModuleArtifact::read_string_set(std::istream& in) {
    std::unordered_set<std::string> values;
    uint32_t count = ModuleArtifact::read_u32(in);
    for (uint32_t i = 0; i < count; ++i) {
        values.insert(ModuleArtifact::read_str(in));
    }
    return values;
}

std::unordered_set<SymbolId> ModuleArtifact::read_symbol_set(std::istream& in) {
    std::unordered_set<SymbolId> values;
    const auto count = read_u32(in);
    for (uint32_t i = 0; i < count; ++i) {
        values.insert(read_symbol_id(in));
    }
    return values;
}

std::vector<SymbolId> ModuleArtifact::read_symbol_vector(std::istream& in) {
    std::vector<SymbolId> values;
    const auto count = read_u32(in);
    values.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        values.push_back(read_symbol_id(in));
    }
    return values;
}

std::vector<EntityTarget> ModuleArtifact::read_entity_targets(std::istream& in) {
    std::vector<EntityTarget> targets;
    const auto count = read_u32(in);
    for (uint32_t i = 0; i < count && in.good(); ++i) {
        EntityTarget target{.kind = static_cast<EntityTargetKind>(read_u8(in))};
        target.binding_index = static_cast<std::size_t>(read_u64(in));
        target.symbol        = read_optional_symbol_id(in);
        targets.push_back(std::move(target));
    }
    return targets;
}

FeedNode ModuleArtifact::read_feed(std::istream& in) {  // NOLINT(misc-no-recursion) -- the tree mirrors the handler body
    FeedNode node{.kind = static_cast<FeedKind>(read_u8(in))};
    node.symbol      = read_optional_symbol_id(in);
    node.command     = static_cast<HandlerCommandKind>(read_u8(in));
    node.targeted    = read_bool(in);
    node.returns     = read_bool(in);
    const auto count = read_u32(in);
    for (uint32_t i = 0; i < count && in.good(); ++i) {
        node.children.push_back(read_feed(in));
    }
    return node;
}

FieldAccess ModuleArtifact::read_field_access(std::istream& in) {
    FieldAccess access;
    access.all       = read_bool(in);
    const auto count = read_u32(in);
    for (uint32_t i = 0; i < count && in.good(); ++i) {
        access.fields.insert(read_str(in));
    }
    return access;
}

std::unordered_map<SymbolId, FieldAccess> ModuleArtifact::read_field_table(std::istream& in) {
    std::unordered_map<SymbolId, FieldAccess> table;
    const auto count = read_u32(in);
    for (uint32_t i = 0; i < count && in.good(); ++i) {
        auto trait   = read_symbol_id(in);
        table[trait] = read_field_access(in);
    }
    return table;
}

std::unordered_map<SymbolId, std::map<std::string, FieldWriteKind>> ModuleArtifact::read_write_kinds(std::istream& in) {
    std::unordered_map<SymbolId, std::map<std::string, FieldWriteKind>> table;
    const auto count = read_u32(in);
    for (uint32_t i = 0; i < count && in.good(); ++i) {
        auto& fields            = table[read_symbol_id(in)];
        const auto fields_count = read_u32(in);
        for (uint32_t j = 0; j < fields_count && in.good(); ++j) {
            auto field      = read_str(in);
            const auto kind = static_cast<WriteKind>(read_u8(in));
            fields[std::move(field)] = FieldWriteKind{.kind = kind, .op = static_cast<JoinOp>(read_u8(in))};
        }
    }
    return table;
}

NamedFieldTable ModuleArtifact::read_named_field_table(std::istream& in) {
    NamedFieldTable table;
    const auto count = read_u32(in);
    for (uint32_t i = 0; i < count && in.good(); ++i) {
        auto entity   = read_symbol_id(in);
        table[entity] = read_field_table(in);
    }
    return table;
}

std::unordered_map<std::string, ImportedEntity> ModuleArtifact::read_entities(std::istream& in) {
    std::unordered_map<std::string, ImportedEntity> entities;
    const auto count = read_u32(in);
    for (uint32_t i = 0; i < count && in.good(); ++i) {
        ImportedEntity entity;
        entity.name           = read_str(in);
        entity.module_name    = read_str(in);
        entity.symbol_id      = read_symbol_id(in);
        entity.traits         = read_symbol_vector(in);
        entities[entity.name] = std::move(entity);
    }
    return entities;
}

std::vector<std::string> ModuleArtifact::read_string_vector(std::istream& in) {
    std::vector<std::string> values;
    const auto count = read_u32(in);
    values.reserve(count);
    for (uint32_t i = 0; i < count && in.good(); ++i) {
        values.push_back(read_str(in));
    }
    return values;
}

std::vector<RuleDependency> ModuleArtifact::read_dep_graph(std::istream& in) {
    std::vector<RuleDependency> graph;
    uint32_t count = read_u32(in);
    graph.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        RuleDependency dep;
        dep.rule_name = read_str(in);
        dep.rule_id   = read_optional_symbol_id(in);

        uint32_t reads_count = read_u32(in);
        for (uint32_t j = 0; j < reads_count; ++j) {
            dep.reads.insert(read_str(in));
        }

        uint32_t writes_count = read_u32(in);
        for (uint32_t j = 0; j < writes_count; ++j) {
            dep.writes.insert(read_str(in));
        }

        uint32_t emits_count = read_u32(in);
        for (uint32_t j = 0; j < emits_count; ++j) {
            dep.emits.insert(read_str(in));
        }

        uint32_t after_count = read_u32(in);
        dep.after_rules.reserve(after_count);
        for (uint32_t j = 0; j < after_count; ++j) {
            dep.after_rules.push_back(read_str(in));
        }
        dep.resolved_after_rule_ids = read_symbol_vector(in);

        graph.push_back(std::move(dep));
    }
    return graph;
}

ExprPath ModuleArtifact::read_expr_path(std::istream& in) {
    ExprPath path(read_u32(in));
    for (auto& step : path) {
        step = read_u8(in);
    }
    return path;
}

EqualityJoinKey ModuleArtifact::read_equality_key(std::istream& in) {
    EqualityJoinKey key;
    key.predicate_index = static_cast<std::size_t>(read_u64(in));
    key.binding         = static_cast<std::size_t>(read_u64(in));
    key.member          = read_expr_path(in);
    key.query           = read_expr_path(in);
    key.domain          = static_cast<KeyDomain>(read_u8(in));
    key.trait           = read_optional_symbol_id(in);
    key.field           = read_str(in);
    key.container       = read_str(in);
    return key;
}

std::optional<EqualityJoinPlan> ModuleArtifact::read_equality_join(std::istream& in) {
    if (!read_bool(in)) {
        return std::nullopt;
    }
    EqualityJoinPlan plan;
    plan.lookup_sides.resize(read_u32(in));
    for (auto& side : plan.lookup_sides) {
        side = static_cast<std::size_t>(read_u64(in));
    }
    const auto read_keys = [&](std::vector<EqualityJoinKey>& keys) {
        keys.resize(read_u32(in));
        for (auto& key : keys) {
            key = read_equality_key(in);
        }
    };
    read_keys(plan.keys);
    plan.branches.resize(read_u32(in));
    for (auto& branch : plan.branches) {
        read_keys(branch);
    }
    return plan;
}

PairPlan ModuleArtifact::read_pair_plan(std::istream& in) {
    PairPlan plan;
    plan.kind            = static_cast<PairPlanKind>(read_u8(in));
    const auto read_rows = [&]() -> std::optional<RelationRowsPlan> {
        if (!read_bool(in)) {
            return std::nullopt;
        }
        RelationRowsPlan rows;
        rows.predicate_index = static_cast<std::size_t>(read_u64(in));
        rows.test            = read_expr_path(in);
        rows.left_is_from    = read_bool(in);
        return rows;
    };
    const auto read_optional_expression = [&]() -> std::shared_ptr<const ExprNode> {
        return read_bool(in) ? std::shared_ptr<const ExprNode>(read_expression(in)) : nullptr;
    };
    plan.rows = read_rows();
    plan.union_branches.resize(read_u32(in));
    for (auto& branch : plan.union_branches) {
        if (read_bool(in)) {
            branch.identity = read_equality_key(in);
        }
        branch.rows = read_rows();
    }
    if (read_bool(in)) {
        GridRegionPlan grid;
        grid.region_binding = static_cast<std::size_t>(read_u64(in));
        grid.trait          = read_symbol_id(in);
        grid.container      = read_str(in);
        grid.axes.resize(read_u32(in));
        for (auto& axis : grid.axes) {
            axis.field  = read_str(in);
            axis.domain = static_cast<KeyDomain>(read_u8(in));
            axis.lo     = read_optional_expression();
            axis.hi     = read_optional_expression();
            axis.center = read_optional_expression();
        }
        grid.radius_sq = read_optional_expression();
        plan.grid      = std::move(grid);
    }
    if (read_bool(in)) {
        BoundedProductPlan bounded;
        bounded.binding = static_cast<std::size_t>(read_u64(in));
        bounded.bound   = static_cast<std::size_t>(read_u64(in));
        plan.bounded    = bounded;
    }
    plan.location = read_location(in);
    plan.warned   = read_bool(in);
    return plan;
}

std::optional<TreeAccess> ModuleArtifact::read_tree_access(std::istream& in) {
    if (!read_bool(in)) {
        return std::nullopt;
    }
    const auto read_binding = [&in]() {
        const bool set     = read_bool(in);
        const auto binding = static_cast<std::size_t>(read_u64(in));
        return set ? std::optional(binding) : std::nullopt;
    };
    TreeAccess access;
    access.target         = read_binding();
    access.step           = static_cast<TreeStep>(read_u8(in));
    access.join           = read_location(in);
    const auto read_count = read_u32(in);
    for (uint32_t i = 0; i < read_count && in.good(); ++i) {
        TreeRead read{.trait = read_symbol_id(in)};
        read.binding  = read_binding();
        read.location = read_location(in);
        read.kept     = read_bool(in);
        access.reads.push_back(std::move(read));
    }
    const auto blocker_count = read_u32(in);
    for (uint32_t i = 0; i < blocker_count && in.good(); ++i) {
        auto reason = read_str(in);
        access.blockers.push_back(WalkBlocker{.reason = std::move(reason), .location = read_location(in)});
    }
    return access;
}

HandlerContract ModuleArtifact::read_contract(std::istream& in) {
    HandlerContract contract;
    contract.domain_kind = static_cast<HandlerDomainKind>(read_u8(in));
    contract.selection   = read_symbol_vector(in);
    contract.exclusion   = read_symbol_vector(in);

    const auto binding_count = read_u32(in);
    contract.pair_bindings.reserve(binding_count);
    for (uint32_t i = 0; i < binding_count; ++i) {
        RelationBinding binding;
        binding.name            = read_str(in);
        binding.required_traits = read_symbol_vector(in);
        binding.excluded_traits = read_symbol_vector(in);
        binding.relation        = read_optional_symbol_id(in);
        contract.pair_bindings.push_back(std::move(binding));
    }

    contract.reads = read_symbol_set(in);

    const auto bound_read_count = read_u32(in);
    contract.bound_reads.reserve(bound_read_count);
    for (uint32_t i = 0; i < bound_read_count; ++i) {
        BoundTraitAccess access;
        access.binding_index = static_cast<std::size_t>(read_u64(in));
        access.trait         = read_symbol_id(in);
        contract.bound_reads.push_back(access);
    }

    contract.writes          = read_symbol_set(in);
    contract.storage_writes  = read_symbol_set(in);
    contract.read_fields     = read_field_table(in);
    contract.write_fields    = read_field_table(in);
    contract.write_kinds     = read_write_kinds(in);
    contract.projects        = read_symbol_set(in);
    contract.observed_membership = read_symbol_set(in);
    contract.own_row_traits      = read_symbol_set(in);
    contract.named_reads     = read_named_field_table(in);
    contract.named_writes    = read_named_field_table(in);
    const auto requirement_count = read_u32(in);
    for (uint32_t i = 0; i < requirement_count && in.good(); ++i) {
        NamedRequirement requirement{.entity = read_symbol_id(in), .trait = read_symbol_id(in)};
        contract.named_requirements.push_back(std::move(requirement));
    }
    contract.emits           = read_symbol_set(in);
    const auto command_count = read_u32(in);
    contract.commands.reserve(command_count);
    for (uint32_t i = 0; i < command_count; ++i) {
        InferredHandlerCommand command{.kind   = static_cast<HandlerCommandKind>(read_u8(in)),
                                       .target = read_optional_symbol_id(in)};
        if (read_bool(in)) {
            command.patched = read_field_access(in);
        }
        command.entities   = read_entity_targets(in);
        const auto sources = read_u32(in);
        for (uint32_t j = 0; j < sources && in.good(); ++j) {
            auto variant = read_str(in);
            command.sources.push_back(TransitionSource{.variant = std::move(variant), .location = read_location(in)});
        }
        const auto sites = read_u32(in);
        for (uint32_t j = 0; j < sites && in.good(); ++j) {
            command.sites.push_back(read_location(in));
        }
        command.attaches       = read_bool(in);
        command.sure_ends.from = read_bool(in);
        command.sure_ends.to   = read_bool(in);
        contract.commands.push_back(std::move(command));
    }
    contract.native_spawns      = read_symbol_vector(in);
    contract.feed               = read_feed(in);
    const auto projection_count = read_u32(in);
    for (uint32_t i = 0; i < projection_count && in.good(); ++i) {
        InferredProjection projection{.trait = read_symbol_id(in)};
        projection.entities = read_entity_targets(in);
        projection.fields   = read_field_access(in);
        contract.projections.push_back(std::move(projection));
    }
    contract.effects         = read_string_set(in);
    contract.effect_acts     = read_string_set(in);
    contract.iteration_order = static_cast<IterationOrder>(read_u8(in));
    for (auto* flags :
         {&contract.binding_order.seen, &contract.binding_order.by_commands, &contract.binding_order.kept_rows}) {
        (*flags)[0] = read_bool(in);
        (*flags)[1] = read_bool(in);
    }
    if (read_bool(in)) {
        contract.prefix_fold.emplace();
        contract.prefix_fold->older            = read_location(in);
        contract.prefix_fold->newest_first     = read_bool(in);
        contract.prefix_fold->blocker          = read_str(in);
        contract.prefix_fold->blocker_location = read_location(in);
    }
    contract.tree_access = read_tree_access(in);
    const auto older_count = read_u32(in);
    for (uint32_t i = 0; i < older_count && in.good(); ++i) {
        contract.older_calls.push_back(read_location(in));
    }
    const auto scan_count = read_u32(in);
    for (uint32_t i = 0; i < scan_count && in.good(); ++i) {
        WorldScan scan;
        scan.callee   = read_symbol_id(in);
        scan.filter   = read_symbol_vector(in);
        scan.location = read_location(in);
        if (read_bool(in)) {
            scan.enclosing = static_cast<std::size_t>(read_u64(in));
        }
        contract.world_scans.push_back(std::move(scan));
    }
    const auto query_count = read_u32(in);
    for (uint32_t i = 0; i < query_count && in.good(); ++i) {
        OrderedQuery query{.callee = read_symbol_id(in)};
        query.required = read_symbol_vector(in);
        query.excluded = read_symbol_vector(in);
        contract.ordered_queries.push_back(std::move(query));
    }
    const auto lookup_count = read_u32(in);
    for (uint32_t i = 0; i < lookup_count && in.good(); ++i) {
        KeyLookup lookup;
        lookup.key      = read_str(in);
        lookup.location = read_location(in);
        contract.key_lookups.push_back(std::move(lookup));
    }

    if (read_bool(in)) {
        const auto read_shape = [&in]() {
            SpatialShape shape;
            shape.binding_index    = static_cast<std::size_t>(read_u64(in));
            shape.kind             = static_cast<SpatialShapeKind>(read_u8(in));
            const auto slot_count = read_u32(in);
            shape.slots.resize(slot_count);
            for (auto& slot : shape.slots) {
                slot = read_expr_path(in);
            }
            return shape;
        };
        SpatialJoinPlan plan;
        plan.dimension               = static_cast<SpatialJoinDimension>(read_u8(in));
        plan.left                    = read_shape();
        plan.right                   = read_shape();
        plan.matched_predicate_index = static_cast<std::size_t>(read_u64(in));
        plan.source                  = static_cast<SpatialJoinSource>(read_u8(in));
        contract.spatial_join        = std::move(plan);
    }

    contract.equality_join = read_equality_join(in);
    contract.pair_plan     = read_pair_plan(in);

    if (read_bool(in)) {
        ReductionPlan plan;
        const bool grouped  = read_bool(in);
        const auto binding  = static_cast<std::size_t>(read_u64(in));
        plan.group_binding  = grouped ? std::optional<std::size_t>{binding} : std::nullopt;
        plan.reducers.resize(read_u32(in));
        for (auto& kind : plan.reducers) {
            kind = static_cast<ReducerKind>(read_u8(in));
        }
        contract.reduction = std::move(plan);
    }

    for (auto* stages : {&contract.staging.where, &contract.staging.order_by, &contract.staging.reducers}) {
        stages->resize(read_u32(in));
        for (auto& stage : *stages) {
            stage = static_cast<ClauseStage>(read_u8(in));
        }
    }

    return contract;
}

std::vector<InferredHandlerContract> ModuleArtifact::read_handler_contracts(std::istream& in) {
    std::vector<InferredHandlerContract> contracts;
    const auto count = read_u32(in);
    contracts.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        InferredHandlerContract contract;
        contract.rule                           = read_symbol_id(in);
        contract.trigger                        = read_trigger(in);
        static_cast<HandlerContract&>(contract) = read_contract(in);
        contracts.push_back(std::move(contract));
    }
    return contracts;
}

ExecutionGraph ModuleArtifact::read_execution_graph(std::istream& in) {
    ExecutionGraph graph;
    const auto phase_count = read_u32(in);
    graph.phases.reserve(phase_count);
    for (uint32_t i = 0; i < phase_count; ++i) {
        PhasePlan phase;
        phase.phase             = read_symbol_id(in);
        const auto source_count = read_u32(in);
        phase.source_dependencies.reserve(source_count);
        for (uint32_t j = 0; j < source_count; ++j) {
            phase.source_dependencies.push_back(read_trigger(in));
        }
        phase.completion_dependencies = read_symbol_vector(in);
        const auto field_count        = read_u32(in);
        phase.fields.reserve(field_count);
        for (uint32_t j = 0; j < field_count; ++j) {
            phase.fields.push_back(read_field(in));
        }
        phase.runtime_root = read_optional_symbol_id(in);
        if (read_bool(in)) {
            phase.every_seconds = read_double(in);
            phase.every_units   = read_i64(in);
        }
        if (read_bool(in)) {
            phase.max_repetitions = read_i64(in);
        }
        phase.rate = read_phase_rate(in);
        phase.declaration_order = read_declaration_order(in);
        graph.phases.push_back(std::move(phase));
    }

    const auto handler_count = read_u32(in);
    graph.handlers.reserve(handler_count);
    for (uint32_t i = 0; i < handler_count; ++i) {
        HandlerNode handler;
        handler.identity       = read_handler_identity(in);
        handler.implementation = static_cast<HandlerImplementationKind>(read_u8(in));
        handler.contract       = read_contract(in);
        const auto after_count = read_u32(in);
        handler.explicit_after.reserve(after_count);
        for (uint32_t j = 0; j < after_count; ++j) {
            handler.explicit_after.push_back(read_handler_identity(in));
        }
        handler.group             = read_optional_symbol_id(in);
        handler.kept              = read_optional_symbol_id(in);
        handler.declaration_order = read_declaration_order(in);
        handler.location          = read_location(in);
        graph.handlers.push_back(std::move(handler));
    }

    const auto drawing_rule_count = read_u32(in);
    graph.drawing_rules.reserve(drawing_rule_count);
    for (uint32_t i = 0; i < drawing_rule_count; ++i) {
        DrawingRulePlan plan;
        plan.rule             = read_symbol_id(in);
        plan.vertex_handler   = read_handler_identity(in);
        plan.fragment_handler = read_handler_identity(in);
        graph.drawing_rules.push_back(std::move(plan));
    }

    const auto schedule_count = read_u32(in);
    graph.schedule_edges.reserve(schedule_count);
    for (uint32_t i = 0; i < schedule_count; ++i) {
        ScheduleEdge edge;
        edge.before             = read_handler_identity(in);
        edge.after              = read_handler_identity(in);
        edge.kind               = static_cast<ScheduleEdgeKind>(read_u8(in));
        edge.orientation        = read_orientation(in);
        edge.trait_provenance   = read_symbol_vector(in);
        const auto field_count  = read_u32(in);
        edge.field_provenance.reserve(field_count);
        for (uint32_t j = 0; j < field_count && in.good(); ++j) {
            auto trait = read_symbol_id(in);
            edge.field_provenance.push_back(
                FieldProvenance{.trait = std::move(trait), .access = read_field_access(in)});
        }
        edge.effect_provenance  = read_string_vector(in);
        edge.channel_provenance = read_string_vector(in);
        graph.schedule_edges.push_back(std::move(edge));
    }

    const auto barrier_count = read_u32(in);
    graph.phase_barriers.reserve(barrier_count);
    for (uint32_t i = 0; i < barrier_count; ++i) {
        graph.phase_barriers.push_back(
            PhaseBarrierEdge{.upstream_phase = read_symbol_id(in), .downstream_handler = read_handler_identity(in)});
    }

    const auto flow_count = read_u32(in);
    graph.event_flows.reserve(flow_count);
    for (uint32_t i = 0; i < flow_count; ++i) {
        graph.event_flows.push_back(EventFlowEdge{.producer = read_handler_identity(in),
                                                  .event    = read_symbol_id(in),
                                                  .consumer = read_handler_identity(in),
                                                  .delayed  = read_bool(in)});
    }

    const auto lifecycle_count = read_u32(in);
    graph.lifecycle_flows.reserve(lifecycle_count);
    for (uint32_t i = 0; i < lifecycle_count; ++i) {
        graph.lifecycle_flows.push_back(LifecycleFlowEdge{.producer = read_handler_identity(in),
                                                          .trait    = read_symbol_id(in),
                                                          .added    = read_bool(in),
                                                          .consumer = read_handler_identity(in),
                                                          .delayed  = read_bool(in)});
    }

    const auto depth_count = read_u32(in);
    graph.activation_depths.reserve(depth_count);
    for (uint32_t i = 0; i < depth_count; ++i) {
        graph.activation_depths.push_back(ActivationDepth{.kind            = static_cast<ActivationRootKind>(read_u8(in)),
                                                          .symbol          = read_optional_symbol_id(in),
                                                          .depth           = read_u32(in),
                                                          .produces_delays = read_bool(in)});
    }

    const auto order_count = read_u32(in);
    graph.stable_topological_order.reserve(order_count);
    for (uint32_t i = 0; i < order_count; ++i) {
        graph.stable_topological_order.push_back(read_handler_identity(in));
    }

    const auto level_count = read_u32(in);
    graph.dependency_levels.reserve(level_count);
    for (uint32_t i = 0; i < level_count; ++i) {
        DependencyLevel level;
        level.activation = read_trigger(in);
        level.index      = read_u64(in);
        const auto count = read_u32(in);
        level.handlers.reserve(count);
        for (uint32_t j = 0; j < count; ++j) {
            level.handlers.push_back(read_handler_identity(in));
        }
        graph.dependency_levels.push_back(std::move(level));
    }
    const auto walk_count = read_u32(in);
    for (uint32_t i = 0; i < walk_count && in.good(); ++i) {
        TreeWalk walk{.parents_first = read_bool(in)};
        const auto count = read_u32(in);
        for (uint32_t j = 0; j < count && in.good(); ++j) {
            walk.handlers.push_back(read_handler_identity(in));
        }
        graph.tree_walks.push_back(std::move(walk));
    }
    read_group_facts(in, graph);
    return graph;
}

void ModuleArtifact::read_group_facts(std::istream& in, ExecutionGraph& graph) {
    const auto group_count = read_u32(in);
    graph.group_declarations.reserve(group_count);
    for (uint32_t i = 0; i < group_count; ++i) {
        GroupDeclaration group;
        group.group    = read_symbol_id(in);
        group.phase    = read_symbol_id(in);
        group.is_pub   = read_bool(in);
        group.location = read_location(in);
        const auto after_count = read_u32(in);
        group.after_groups.reserve(after_count);
        for (uint32_t j = 0; j < after_count; ++j) {
            group.after_groups.push_back(read_symbol_id(in));
        }
        graph.group_declarations.push_back(std::move(group));
    }

    const auto ordering_count = read_u32(in);
    graph.group_orderings.reserve(ordering_count);
    for (uint32_t i = 0; i < ordering_count; ++i) {
        GroupOrdering ordering;
        ordering.handler     = read_handler_identity(in);
        ordering.group       = read_symbol_id(in);
        const auto direction = read_u8(in);
        if (direction > static_cast<uint8_t>(GroupOrderingDirection::After)) {
            in.setstate(std::ios::failbit);
        }
        ordering.direction = static_cast<GroupOrderingDirection>(direction);
        ordering.location  = read_location(in);
        graph.group_orderings.push_back(std::move(ordering));
    }

    const auto import_count = read_u32(in);
    graph.module_imports.reserve(import_count);
    for (uint32_t i = 0; i < import_count; ++i) {
        ModuleImport entry;
        entry.module   = read_str(in);
        entry.imported = read_str(in);
        graph.module_imports.push_back(std::move(entry));
    }
}

StringPool ModuleArtifact::read_string_pool(std::istream& in) {
    StringPool pool;
    uint32_t count = read_u32(in);
    for (uint32_t i = 0; i < count; ++i) {
        auto s = read_str(in);
        pool.intern(s);
    }
    return pool;
}

// ── Save ─────────────────────────────────────────────────────────────────────

bool ModuleArtifact::save(const DecoratedProgram& program,
                          const std::string& module_name,
                          const fs::path& build_dir,
                          bool create_dir) {
    if (create_dir && !fs::exists(build_dir)) {
        std::error_code ec;
        fs::create_directories(build_dir, ec);
        if (ec) {
            errors_.error({}, "cannot create build dir: " + build_dir.string() + ": " + ec.message());
            return false;
        }
    }

    auto output = build_dir / artifact_filename(module_name);

    std::ofstream out(output, std::ios::binary);
    if (!out) {
        errors_.error({}, "cannot write artifact: " + output.string());
        return false;
    }

    // Header
    out.write(MAGIC, 4);
    write_u8(out, CURRENT_VERSION);
    write_str(out, module_name);

    // Sections
    write_traits(out, program.traits, module_name);
    write_states(out, program.states);
    write_relations(out, program.relations);
    write_u32(out, static_cast<uint32_t>(program.imported_keepers.size()));
    for (const auto& [relation, rule] : program.imported_keepers) {
        write_str(out, relation);
        write_symbol_id(out, rule);
    }
    write_structs(out, program.structs, module_name);
    write_enums(out, program.enums, module_name);
    write_funcs(out, program.funcs, module_name);
    write_events(out, program.events, module_name);
    write_phases(out, program.phases, module_name);
    write_string_set(out, program.pub_templates);
    write_string_set(out, program.non_pub_templates);
    write_string_set(out, program.pub_events);
    write_entities(out, program.pub_entities);
    write_dep_graph(out, program.dependency_graph);
    write_handler_contracts(out, program.handler_contracts);
    write_execution_graph(out, program.execution_graph);
    write_string_pool(out, program.string_pool);
    write_template_metadata(out, program);
    write_persistence_metadata(out, program.persistence);
    write_consts(out, program);
    write_u32(out, static_cast<uint32_t>(program.pub_assets.size()));
    for (const auto& [name, kind] : program.pub_assets) {
        write_str(out, name);
        write_u8(out, static_cast<uint8_t>(kind));
    }
    write_u32(out, static_cast<uint32_t>(program.inputs.size()));
    for (const auto& [name, input] : program.inputs) {
        write_str(out, name);
        write_u8(out, static_cast<uint8_t>(input.type));
        write_bool(out, input.is_pub);
    }

    return out.good();
}

// ── Load ─────────────────────────────────────────────────────────────────────

std::optional<DecoratedProgram> ModuleArtifact::load(const fs::path& path, std::string& module_name_out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        errors_.error({}, "cannot read artifact: " + path.string());
        return std::nullopt;
    }

    // Validate magic
    std::array<char, 4> magic = {};
    in.read(magic.data(), 4);
    if (std::memcmp(magic.data(), MAGIC, 4) != 0) {
        errors_.error({}, "invalid artifact format in '" + path.filename().string() + "'");
        return std::nullopt;
    }

    // Validate version
    uint8_t version = read_u8(in);
    if (version != CURRENT_VERSION) {
        errors_.error({},
                      "incompatible module artifact version in '" + path.filename().string() + "'; please recompile");
        return std::nullopt;
    }

    module_name_out = read_str(in);

    DecoratedProgram program;
    program.module_name       = module_name_out;
    program.traits            = read_traits(in);
    program.states            = read_states(in);
    program.relations         = read_relations(in);
    const auto keeper_count   = read_u32(in);
    for (uint32_t i = 0; i < keeper_count && in.good(); ++i) {
        auto relation                       = read_str(in);
        program.imported_keepers[relation] = read_symbol_id(in);
    }
    program.structs           = read_structs(in);
    program.enums             = read_enums(in);
    program.funcs             = read_funcs(in);
    program.events            = read_events(in);
    program.phases            = read_phases(in);
    program.pub_templates     = read_string_set(in);
    program.non_pub_templates = read_string_set(in);
    program.pub_events        = read_string_set(in);
    program.pub_entities      = read_entities(in);
    program.dependency_graph  = read_dep_graph(in);
    program.handler_contracts = read_handler_contracts(in);
    program.execution_graph   = read_execution_graph(in);
    program.string_pool       = read_string_pool(in);
    read_template_metadata(in, program);
    program.persistence       = read_persistence_metadata(in);
    read_consts(in, program);
    const auto asset_count = read_u32(in);
    for (uint32_t i = 0; i < asset_count && in.good(); ++i) {
        auto name                = read_str(in);
        program.pub_assets[name] = static_cast<TypeKind>(read_u8(in));
    }
    const auto input_count = read_u32(in);
    for (uint32_t i = 0; i < input_count && in.good(); ++i) {
        const auto name      = read_str(in);
        const auto type      = static_cast<TypeKind>(read_u8(in));
        program.inputs[name] = {.type = type, .is_pub = read_bool(in)};
    }
    program.ast               = nullptr;  // not serialized

    if (!in.good()) {
        errors_.error({}, "malformed or truncated artifact: " + path.string());
        return std::nullopt;
    }

    return program;
}

// ── Extract pub symbols ───────────────────────────────────────────────────────

namespace {
template <bool PublicOnly, typename Declarations>
void export_declarations(const Declarations& source,
                         Declarations& target,
                         SymbolKind kind,
                         const std::string& module_name) {
    for (const auto& [name, original] : source) {
        if constexpr (PublicOnly) {
            if (!original.is_pub) {
                continue;
            }
        }
        auto declaration         = original;
        const auto symbol        = declaration.symbol_id.value_or(make_symbol_id(kind, module_name, name));
        declaration.symbol_id    = symbol;
        declaration.module_name  = symbol.module.name;
        declaration.canonical_id = make_canonical_id(symbol);
        declaration.name         = symbol.local_name;
        target[name]             = std::move(declaration);
    }
}
}  // namespace

std::optional<ImportedSymbols> ModuleArtifact::extract_pub_symbols(const fs::path& path) {
    std::string module_name;
    auto program = load(path, module_name);
    if (!program) {
        return std::nullopt;
    }

    return extract_pub_symbols(module_name, *program);
}

ImportedSymbols ModuleArtifact::extract_pub_symbols(const std::string& module_name, const DecoratedProgram& program) {
    ImportedSymbols symbols;
    symbols.module_name = module_name;
    symbols.consts      = program.consts;
    symbols.assets      = program.pub_assets;
    symbols.inputs      = program.inputs;

    export_declarations<true>(program.traits, symbols.traits, SymbolKind::Trait, module_name);
    symbols.states = program.states;
    std::erase_if(symbols.states, [](const auto& entry) { return !entry.second.is_pub; });
    symbols.relations = program.relations;
    std::erase_if(symbols.relations, [](const auto& entry) { return !entry.second.is_pub; });
    export_declarations<false>(program.structs, symbols.structs, SymbolKind::Struct, module_name);
    export_declarations<false>(program.enums, symbols.enums, SymbolKind::Enum, module_name);
    export_declarations<true>(program.funcs, symbols.funcs, SymbolKind::Func, module_name);

    for (const auto& tmpl_name : program.pub_templates) {
        symbols.templates[tmpl_name] = exported_template(program, module_name, tmpl_name);
    }

    for (const auto& dep : program.dependency_graph) {
        const auto symbol = dep.rule_id.value_or(make_symbol_id(SymbolKind::Rule, module_name, dep.rule_name));
        ImportedRule rule;
        rule.name                    = symbol.local_name;
        rule.module_name             = symbol.module.name;
        rule.canonical_id            = make_canonical_id(symbol);
        rule.symbol_id               = symbol;
        rule.after_rules             = dep.after_rules;
        symbols.rules[dep.rule_name] = rule;
    }

    symbols.entities = program.pub_entities;

    for (const auto& [name, event] : program.events) {
        if (!event.is_pub) {
            continue;
        }
        const auto symbol = event.symbol_id.value_or(make_symbol_id(SymbolKind::Event, module_name, name));
        symbols.events.insert(name);
        symbols.event_symbols[name] = ImportedEvent{.name         = symbol.local_name,
                                                    .module_name  = symbol.module.name,
                                                    .canonical_id = make_canonical_id(symbol),
                                                    .symbol_id    = symbol,
                                                    .fields       = event.fields,
                                                    .is_external  = event.is_external};
    }

    for (const auto& [name, phase] : program.phases) {
        if (!phase.is_pub) {
            continue;
        }
        const auto symbol           = phase.symbol_id.value_or(make_symbol_id(SymbolKind::Phase, module_name, name));
        symbols.phase_symbols[name] = ImportedPhase{.name            = symbol.local_name,
                                                    .module_name     = symbol.module.name,
                                                    .canonical_id    = make_canonical_id(symbol),
                                                    .symbol_id       = symbol,
                                                    .fields          = phase.fields,
                                                    .upstream_phases = phase.upstream_phases,
                                                    .runtime_root    = phase.runtime_root,
                                                    .every_seconds   = phase.every_seconds,
                                                    .every_units     = phase.every_units,
                                                    .max_repetitions = phase.max_repetitions};
    }

    for (const auto& group : program.execution_graph.group_declarations) {
        symbols.groups[group.group.local_name] = group;
    }

    return symbols;
}

void ModuleArtifact::write_enum_member(std::ostream& out, const std::optional<ResolvedEnumMember>& member) {
    write_bool(out, member.has_value());
    if (!member.has_value()) {
        return;
    }
    write_symbol_id(out, member->enum_id);
    write_str(out, member->member);
    write_i64(out, member->index);
}

// Expression kinds go on the wire as ExprNode::Variant indices, so reordering
// the variant silently reinterprets every previously written artifact.
template <std::size_t Index, typename Alternative>
constexpr bool expr_alternative_is = std::is_same_v<std::variant_alternative_t<Index, ExprNode::Variant>, Alternative>;
static_assert(expr_alternative_is<0, LiteralExpr>);
static_assert(expr_alternative_is<1, IdentExpr>);
// 2, 10 and 11 have no encoding; expression_is_serializable rejects them by
// type, so their indices are pinned too.
static_assert(expr_alternative_is<2, SelfExpr>);
static_assert(expr_alternative_is<10, SpawnExpr>);
static_assert(expr_alternative_is<11, QueryCallExpr>);
static_assert(expr_alternative_is<3, BinaryExpr>);
static_assert(expr_alternative_is<4, UnaryExpr>);
static_assert(expr_alternative_is<5, CallExpr>);
static_assert(expr_alternative_is<6, MemberExpr>);
static_assert(expr_alternative_is<7, MatchExpr>);
static_assert(expr_alternative_is<8, IfExpr>);
static_assert(expr_alternative_is<9, ListExpr>);
static_assert(expr_alternative_is<12, TraitAccessExpr>);
// A relation test only appears in `where:` / `when:`, which artifacts don't hold.
static_assert(expr_alternative_is<13, RelationTestExpr>);

namespace {

// write_expression fails the stream on an alternative it has no encoding for,
// which would abort the whole artifact rather than just drop one blueprint.
bool expression_is_serializable(const ExprNode& expression) {
    bool serializable = true;
    visit_expression(expression, [&serializable](const ExprNode& node) {
        serializable = serializable && !std::holds_alternative<SelfExpr>(node.expr) &&
                       !std::holds_alternative<SpawnExpr>(node.expr) &&
                       !std::holds_alternative<QueryCallExpr>(node.expr) &&
                       !std::holds_alternative<RelationTestExpr>(node.expr);
    });
    return serializable;
}

bool traits_are_serializable(const std::vector<ArchetypeTraitEntry>& traits) {
    return std::ranges::all_of(traits, [](const auto& trait) {
        return std::ranges::all_of(trait.assignments,
                                   [](const auto& assignment) { return expression_is_serializable(*assignment.value); });
    });
}

bool children_are_serializable(const std::vector<ChildArchetypeNode>& children) {
    return std::ranges::all_of(children, [](const auto& child) {
        return traits_are_serializable(child.traits) && children_are_serializable(child.children);
    });
}

bool blueprint_is_serializable(const TemplateNode& blueprint) {
    return traits_are_serializable(blueprint.traits) && children_are_serializable(blueprint.children) &&
           std::ranges::all_of(blueprint.initializers, [](const auto& slot) {
               return slot.value == nullptr || expression_is_serializable(*slot.value);
           });
}

}  // namespace

void ModuleArtifact::write_expression(std::ostream& out, const ExprNode& expression) {
    write_u8(out, static_cast<uint8_t>(expression.expr.index()));
    write_location(out, expression.location);
    auto expressions = [&](const auto& values) {
        write_u32(out, static_cast<uint32_t>(values.size()));
        for (const auto& value : values) {
            write_expression(out, *value);
        }
    };
    std::visit([&](const auto& node) {
        using Node = std::decay_t<decltype(node)>;
        if constexpr (std::is_same_v<Node, LiteralExpr>) {
            write_u8(out, static_cast<uint8_t>(node.kind));
            write_str(out, node.value);
        } else if constexpr (std::is_same_v<Node, IdentExpr>) {
            write_str(out, node.name);
            write_bool(out, node.template_slot.has_value());
            write_u64(out, node.template_slot.value_or(0));
            write_type_info(out, node.template_type);
            write_optional_symbol_id(out, node.resolved_entity_id);
            write_optional_symbol_id(out, node.resolved_const_id);
            write_optional_symbol_id(out, node.resolved_input_id);
        } else if constexpr (std::is_same_v<Node, BinaryExpr>) {
            write_str(out, node.op);
            write_expression(out, *node.left);
            write_expression(out, *node.right);
            write_u8(out, static_cast<uint8_t>(node.operands));
        } else if constexpr (std::is_same_v<Node, UnaryExpr>) {
            write_str(out, node.op);
            write_expression(out, *node.operand);
            write_u8(out, static_cast<uint8_t>(node.operands));
        } else if constexpr (std::is_same_v<Node, CallExpr>) {
            write_optional_symbol_id(out, node.resolved_callee_id);
            write_optional_symbol_id(out, node.resolved_struct_id);
            write_expression(out, *node.callee);
            expressions(node.args);
            write_u32(out, static_cast<uint32_t>(node.arg_names.size()));
            for (const auto& name : node.arg_names) {
                write_str(out, name);
            }
        } else if constexpr (std::is_same_v<Node, MemberExpr>) {
            write_expression(out, *node.object);
            write_str(out, node.member);
            write_enum_member(out, node.resolved_enum_member);
            write_optional_symbol_id(out, node.resolved_entity_id);
            write_optional_symbol_id(out, node.resolved_const_id);
            write_optional_symbol_id(out, node.resolved_phase_dt);
            write_optional_symbol_id(out, node.resolved_asset_id);
            write_bool(out, node.resolved_asset_type.has_value());
            write_u8(out, static_cast<uint8_t>(node.resolved_asset_type.value_or(TypeKind::Unknown)));
            write_optional_symbol_id(out, node.resolved_input_id);
            write_u8(out, static_cast<uint8_t>(node.resolved_input_type.value_or(TypeKind::Unknown)));
        } else if constexpr (std::is_same_v<Node, IfExpr>) {
            write_expression(out, *node.condition);
            write_expression(out, *node.then_expr);
            write_expression(out, *node.else_expr);
        } else if constexpr (std::is_same_v<Node, ListExpr>) {
            expressions(node.elements);
        } else if constexpr (std::is_same_v<Node, TraitAccessExpr>) {
            write_expression(out, *node.object);
            write_str(out, node.trait_name);
            write_optional_symbol_id(out, node.resolved_trait_id);
            write_optional_symbol_id(out, node.resolved_entity_id);
            write_bool(out, node.pair_binding_index.has_value());
            write_u64(out, static_cast<uint64_t>(node.pair_binding_index.value_or(0)));
            write_bool(out, node.cell);
            write_bool(out, node.short_form);
            write_bool(out, node.carrier_self);
            expressions(node.cell_keys);
        } else if constexpr (std::is_same_v<Node, MatchExpr>) {
            write_expression(out, *node.subject);
            write_u32(out, static_cast<uint32_t>(node.arms.size()));
            for (const auto& arm : node.arms) {
                write_expression(out, *arm.pattern);
                write_expression(out, *arm.body);
            }
        } else {
            out.setstate(std::ios::failbit);
        }
    }, expression.expr);
}

std::unique_ptr<ExprNode> ModuleArtifact::read_expression(std::istream& in) {
    const auto kind = read_u8(in);
    const auto location = read_location(in);
    auto wrap = [&](auto node) {
        node.location = location;
        return std::make_unique<ExprNode>(ExprNode::Variant{std::move(node)}, location);
    };
    auto expressions = [&]() {
        std::vector<std::unique_ptr<ExprNode>> values;
        const auto count = read_u32(in);
        for (uint32_t i = 0; i < count && in.good(); ++i) {
            values.push_back(read_expression(in));
        }
        return values;
    };
    switch (kind) {
        case 0: {
            LiteralExpr node;
            node.kind = static_cast<LiteralExpr::Kind>(read_u8(in));
            node.value = read_str(in);
            return wrap(std::move(node));
        }
        case 1: {
            IdentExpr node;
            node.name = read_str(in);
            const auto has_slot = read_bool(in);
            const auto index = read_u64(in);
            if (has_slot) {
                node.template_slot = static_cast<std::size_t>(index);
            }
            node.template_type = read_type_info(in);
            node.resolved_entity_id = read_optional_symbol_id(in);
            node.resolved_const_id = read_optional_symbol_id(in);
            node.resolved_input_id = read_optional_symbol_id(in);
            return wrap(std::move(node));
        }
        case 3: {
            BinaryExpr node;
            node.op = read_str(in);
            node.left = read_expression(in);
            node.right = read_expression(in);
            node.operands = static_cast<ArithmeticOperands>(read_u8(in));
            return wrap(std::move(node));
        }
        case 4: {
            UnaryExpr node;
            node.op = read_str(in);
            node.operand = read_expression(in);
            node.operands = static_cast<ArithmeticOperands>(read_u8(in));
            return wrap(std::move(node));
        }
        case 5: {
            CallExpr node;
            node.resolved_callee_id = read_optional_symbol_id(in);
            node.resolved_struct_id = read_optional_symbol_id(in);
            node.callee = read_expression(in);
            node.args = expressions();
            const auto names = read_u32(in);
            for (uint32_t i = 0; i < names && in.good(); ++i) {
                node.arg_names.push_back(read_str(in));
            }
            return wrap(std::move(node));
        }
        case 6: {
            MemberExpr node;
            node.object = read_expression(in);
            node.member = read_str(in);
            if (read_bool(in)) {
                ResolvedEnumMember member;
                member.enum_id = read_symbol_id(in);
                member.member = read_str(in);
                member.index = static_cast<int32_t>(read_i64(in));
                node.resolved_enum_member = std::move(member);
            }
            node.resolved_entity_id = read_optional_symbol_id(in);
            node.resolved_const_id = read_optional_symbol_id(in);
            node.resolved_phase_dt = read_optional_symbol_id(in);
            node.resolved_asset_id = read_optional_symbol_id(in);
            const bool has_asset_type = read_bool(in);
            const auto asset_type     = static_cast<TypeKind>(read_u8(in));
            if (has_asset_type) {
                node.resolved_asset_type = asset_type;
            }
            node.resolved_input_id = read_optional_symbol_id(in);
            const auto input_type  = static_cast<TypeKind>(read_u8(in));
            if (node.resolved_input_id.has_value()) {
                node.resolved_input_type = input_type;
            }
            return wrap(std::move(node));
        }
        case 7: {
            MatchExpr node;
            node.subject = read_expression(in);
            const auto count = read_u32(in);
            for (uint32_t i = 0; i < count && in.good(); ++i) {
                MatchArm arm;
                arm.pattern = read_expression(in);
                arm.body = read_expression(in);
                arm.location = location;
                node.arms.push_back(std::move(arm));
            }
            return wrap(std::move(node));
        }
        case 8: {
            IfExpr node;
            node.condition = read_expression(in);
            node.then_expr = read_expression(in);
            node.else_expr = read_expression(in);
            return wrap(std::move(node));
        }
        case 9:
            return wrap(ListExpr{.elements = expressions()});
        case 12: {
            TraitAccessExpr node;
            node.object = read_expression(in);
            node.trait_name = read_str(in);
            node.resolved_trait_id = read_optional_symbol_id(in);
            node.resolved_entity_id = read_optional_symbol_id(in);
            const auto has_binding = read_bool(in);
            const auto binding = read_u64(in);
            if (has_binding) {
                node.pair_binding_index = static_cast<std::size_t>(binding);
            }
            node.cell       = read_bool(in);
            node.short_form   = read_bool(in);
            node.carrier_self = read_bool(in);
            node.cell_keys    = expressions();
            return wrap(std::move(node));
        }
        default:
            in.setstate(std::ios::failbit);
            return nullptr;
    }
}

void ModuleArtifact::write_archetype_traits(std::ostream& out, const std::vector<ArchetypeTraitEntry>& traits) {
    write_u32(out, static_cast<uint32_t>(traits.size()));
    for (const auto& trait : traits) {
        write_str(out, trait.trait_name);
        write_optional_symbol_id(out, trait.resolved_trait_id);
        write_location(out, trait.location);
        write_u32(out, static_cast<uint32_t>(trait.assignments.size()));
        for (const auto& assignment : trait.assignments) {
            write_str(out, assignment.name);
            write_location(out, assignment.location);
            write_expression(out, *assignment.value);
        }
    }
}

std::vector<ArchetypeTraitEntry> ModuleArtifact::read_archetype_traits(std::istream& in) {
    std::vector<ArchetypeTraitEntry> traits;
    const auto count = read_u32(in);
    for (uint32_t i = 0; i < count && in.good(); ++i) {
        ArchetypeTraitEntry trait;
        trait.trait_name = read_str(in);
        trait.resolved_trait_id = read_optional_symbol_id(in);
        trait.location = read_location(in);
        const auto fields = read_u32(in);
        for (uint32_t j = 0; j < fields && in.good(); ++j) {
            FieldAssignment assignment;
            assignment.name = read_str(in);
            assignment.location = read_location(in);
            assignment.value = read_expression(in);
            trait.assignments.push_back(std::move(assignment));
        }
        traits.push_back(std::move(trait));
    }
    return traits;
}

void ModuleArtifact::write_archetype_children(std::ostream& out, const std::vector<ChildArchetypeNode>& children) {
    write_u32(out, static_cast<uint32_t>(children.size()));
    for (const auto& child : children) {
        write_str(out, child.role);
        write_location(out, child.location);
        write_archetype_traits(out, child.traits);
        write_archetype_children(out, child.children);
    }
}

std::vector<ChildArchetypeNode> ModuleArtifact::read_archetype_children(std::istream& in) {
    std::vector<ChildArchetypeNode> children;
    const auto count = read_u32(in);
    for (uint32_t i = 0; i < count && in.good(); ++i) {
        ChildArchetypeNode child;
        child.role = read_str(in);
        child.location = read_location(in);
        child.traits = read_archetype_traits(in);
        child.children = read_archetype_children(in);
        children.push_back(std::move(child));
    }
    return children;
}

void ModuleArtifact::write_template_metadata(std::ostream& out, const DecoratedProgram& program) {
    // template_parameters also holds every imported template, keyed by its
    // qualified spelling. Re-encoding those would store a second, staleable copy
    // of another module's blueprints; this module only speaks for its own.
    const auto is_local = [](const std::string& name) { return !name.contains('.'); };
    const auto local_count =
        std::ranges::count_if(program.template_parameters, [&](const auto& entry) { return is_local(entry.first); });
    write_u32(out, static_cast<uint32_t>(local_count));
    for (const auto& [name, parameters] : program.template_parameters) {
        if (!is_local(name)) {
            continue;
        }
        write_str(out, name);
        write_u32(out, static_cast<uint32_t>(parameters.size()));
        for (const auto& parameter : parameters) {
            write_str(out, parameter.name);
            write_type_info(out, parameter.type);
            write_location(out, parameter.location);
            const bool has_default =
                parameter.default_value != nullptr && expression_is_serializable(*parameter.default_value);
            write_bool(out, has_default);
            if (has_default) {
                write_expression(out, *parameter.default_value);
            }
        }
        const auto found = program.template_blueprints.find(name);
        const auto* blueprint = found == program.template_blueprints.end() ? nullptr : found->second.get();
        // A blueprint the expression encoder cannot represent is dropped rather
        // than failing the stream: importers already handle a missing blueprint,
        // but a failed stream loses the whole artifact.
        if (blueprint != nullptr && !blueprint_is_serializable(*blueprint)) {
            blueprint = nullptr;
        }
        write_bool(out, blueprint != nullptr);
        if (blueprint == nullptr) {
            continue;
        }
        write_optional_symbol_id(out, blueprint->resolved_template_id);
        write_archetype_traits(out, blueprint->traits);
        write_archetype_children(out, blueprint->children);
        write_u32(out, static_cast<uint32_t>(blueprint->initializers.size()));
        for (const auto& slot : blueprint->initializers) {
            write_u64(out, slot.index);
            write_type_info(out, slot.type);
            write_bool(out, slot.value != nullptr);
            if (slot.value != nullptr) {
                write_expression(out, *slot.value);
            }
        }
    }
}

void ModuleArtifact::write_persistence_metadata(std::ostream& out, const ModulePersistenceMetadata& metadata) {
    write_bool(out, metadata.attaches_persistent_trait);
    write_u32(out, static_cast<uint32_t>(metadata.archetypes.size()));
    for (const auto& archetype : metadata.archetypes) {
        write_symbol_id(out, archetype.node.archetype);
        write_string_vector(out, archetype.node.role_path);
        write_u32(out, static_cast<uint32_t>(archetype.baseline_traits.size()));
        for (const auto& baseline : archetype.baseline_traits) {
            write_symbol_id(out, baseline.trait);
            write_string_vector(out, baseline.assigned_fields);
        }
        write_string_vector(out, archetype.parameters);
        write_string_vector(out, archetype.child_roles);
        write_bool(out, archetype.declares_persistent_trait);
    }
}

ModulePersistenceMetadata ModuleArtifact::read_persistence_metadata(std::istream& in) {
    ModulePersistenceMetadata metadata;
    metadata.attaches_persistent_trait = read_bool(in);
    const auto archetype_count         = read_u32(in);
    for (uint32_t i = 0; i < archetype_count && in.good(); ++i) {
        PersistenceArchetypeDescriptor archetype;
        archetype.node.archetype  = read_symbol_id(in);
        archetype.node.role_path  = read_string_vector(in);
        const auto baseline_count = read_u32(in);
        archetype.baseline_traits.reserve(baseline_count);
        for (uint32_t b = 0; b < baseline_count && in.good(); ++b) {
            PersistenceBaselineTrait baseline;
            baseline.trait           = read_symbol_id(in);
            baseline.assigned_fields = read_string_vector(in);
            archetype.baseline_traits.push_back(std::move(baseline));
        }
        archetype.parameters                = read_string_vector(in);
        archetype.child_roles               = read_string_vector(in);
        archetype.declares_persistent_trait = read_bool(in);
        metadata.archetypes.push_back(std::move(archetype));
    }
    return metadata;
}

void ModuleArtifact::read_template_metadata(std::istream& in, DecoratedProgram& program) {
    const auto count = read_u32(in);
    for (uint32_t i = 0; i < count && in.good(); ++i) {
        const auto name = read_str(in);
        const auto parameter_count = read_u32(in);
        auto& parameters = program.template_parameters[name];
        for (uint32_t j = 0; j < parameter_count && in.good(); ++j) {
            ResolvedTemplateParameter parameter;
            parameter.name = read_str(in);
            parameter.type = read_type_info(in);
            parameter.location = read_location(in);
            if (read_bool(in)) {
                parameter.default_value = read_expression(in);
            }
            parameters.push_back(std::move(parameter));
        }
        if (!read_bool(in)) {
            continue;
        }
        auto blueprint = std::make_shared<TemplateNode>();
        blueprint->name = name;
        blueprint->resolved_template_id = read_optional_symbol_id(in);
        blueprint->traits = read_archetype_traits(in);
        blueprint->children = read_archetype_children(in);
        const auto slot_count = read_u32(in);
        for (uint32_t j = 0; j < slot_count && in.good(); ++j) {
            InitializerSlot slot;
            slot.index = static_cast<std::size_t>(read_u64(in));
            slot.type = read_type_info(in);
            if (read_bool(in)) {
                slot.value = read_expression(in);
            }
            blueprint->initializers.push_back(std::move(slot));
        }
        program.template_blueprints[name] = std::move(blueprint);
    }
}

}  // namespace cactus
