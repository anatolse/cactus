#pragma once

#include "common/error_reporter.hpp"
#include "common/types.hpp"
#include "frontend/semantic_analyzer.hpp"

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace cactus {

// Note: ImportedSymbols is defined in semantic_analyzer.hpp (included above).

/// Serializes and deserializes a compiled module's `DecoratedProgram` to/from
/// a `.cmod` binary artifact file.
///
/// Binary format:
///   [magic: "CMOD"][version: uint8][module_name: str]
///   [declarations][legacy dependency graph][handler contracts]
///   [handler execution graph][string pool]
///
/// The `ProgramNode* ast` pointer is NOT serialized — it is left null after
/// deserialization. Callers that need the AST must re-parse from source.
class ModuleArtifact {
public:
    static constexpr uint8_t CURRENT_VERSION = 77;
    static constexpr const char* MAGIC       = "CMOD";

    explicit ModuleArtifact(ErrorReporter& errors);

    /// Save `program` to `build_dir/<module_name>.cmod`.
    /// Creates `build_dir` if it does not exist (when create_dir == true).
    bool save(const DecoratedProgram& program,
              const std::string& module_name,
              const std::filesystem::path& build_dir,
              bool create_dir = true);

    /// Load a `.cmod` file. Returns nullopt on error.
    /// Populates `module_name_out` with the serialized module name.
    std::optional<DecoratedProgram> load(const std::filesystem::path& path, std::string& module_name_out);

    /// Extract only pub symbols from a `.cmod` file without loading the full program.
    std::optional<ImportedSymbols> extract_pub_symbols(const std::filesystem::path& path);

    static ImportedSymbols extract_pub_symbols(const std::string& module_name, const DecoratedProgram& program);

    /// Convert module_name to artifact filename: "enemies.walker" → "enemies.walker.cmod"
    static std::filesystem::path artifact_filename(const std::string& module_name);

private:
    // ── Write helpers ───────────────────────────────────────────────────────
    static void write_u8(std::ostream& out, uint8_t v);
    static void write_u32(std::ostream& out, uint32_t v);
    static void write_u64(std::ostream& out, uint64_t v);
    static void write_i64(std::ostream& out, int64_t v);
    static void write_double(std::ostream& out, double v);
    static void write_bool(std::ostream& out, bool v);
    static void write_str(std::ostream& out, const std::string& s);
    static void write_symbol_id(std::ostream& out, const SymbolId& symbol);
    static void write_optional_symbol_id(std::ostream& out, const std::optional<SymbolId>& symbol);
    static void write_phase_rate(std::ostream& out, const std::optional<PhaseRate>& rate);
    static void write_trigger(std::ostream& out, const ResolvedHandlerTrigger& trigger);
    static void write_handler_identity(std::ostream& out, const HandlerIdentity& identity);
    static void write_declaration_order(std::ostream& out, const DeclarationOrder& order);
    static void write_location(std::ostream& out, const SourceLocation& location);
    void write_type_info(std::ostream& out, const TypeInfo& t);
    void write_field(std::ostream& out, const ResolvedField& field);
    void write_expression(std::ostream& out, const ExprNode& expression);
    void write_consts(std::ostream& out, const DecoratedProgram& program);
    void read_consts(std::istream& in, DecoratedProgram& program);
    static void write_enum_member(std::ostream& out, const std::optional<ResolvedEnumMember>& member);
    std::unique_ptr<ExprNode> read_expression(std::istream& in);
    void write_template_metadata(std::ostream& out, const DecoratedProgram& program);
    void read_template_metadata(std::istream& in, DecoratedProgram& program);
    static void write_persistence_metadata(std::ostream& out, const ModulePersistenceMetadata& metadata);
    static ModulePersistenceMetadata read_persistence_metadata(std::istream& in);
    void write_archetype_traits(std::ostream& out, const std::vector<ArchetypeTraitEntry>& traits);
    std::vector<ArchetypeTraitEntry> read_archetype_traits(std::istream& in);
    void write_archetype_children(std::ostream& out, const std::vector<ChildArchetypeNode>& children);
    std::vector<ChildArchetypeNode> read_archetype_children(std::istream& in);

    void write_traits(std::ostream& out,
                      const std::unordered_map<std::string, ResolvedTrait>& traits,
                      const std::string& module_name);
    static void write_states(std::ostream& out, const std::unordered_map<std::string, ResolvedState>& states);
    void write_relations(std::ostream& out, const std::unordered_map<std::string, ResolvedRelation>& relations);
    void write_structs(std::ostream& out,
                       const std::unordered_map<std::string, ResolvedStruct>& structs,
                       const std::string& module_name);
    static void write_enums(std::ostream& out,
                            const std::unordered_map<std::string, ResolvedEnum>& enums,
                            const std::string& module_name);
    void write_funcs(std::ostream& out,
                     const std::unordered_map<std::string, ResolvedFunc>& funcs,
                     const std::string& module_name);
    void write_events(std::ostream& out,
                      const std::unordered_map<std::string, ResolvedEvent>& events,
                      const std::string& module_name);
    void write_phases(std::ostream& out,
                      const std::unordered_map<std::string, ResolvedPhase>& phases,
                      const std::string& module_name);
    static void write_string_set(std::ostream& out, const std::unordered_set<std::string>& values);
    static void write_symbol_set(std::ostream& out, const std::unordered_set<SymbolId>& values);
    static void write_symbol_vector(std::ostream& out, const std::vector<SymbolId>& values);
    static void write_field_access(std::ostream& out, const FieldAccess& access);
    static void write_entity_targets(std::ostream& out, const std::vector<EntityTarget>& targets);
    static void write_feed(std::ostream& out, const FeedNode& node);
    static void write_field_table(std::ostream& out, const std::unordered_map<SymbolId, FieldAccess>& table);
    static void write_write_kinds(std::ostream& out,
                                  const std::unordered_map<SymbolId, std::map<std::string, FieldWriteKind>>& table);
    static void write_named_field_table(std::ostream& out, const NamedFieldTable& table);
    static void write_entities(std::ostream& out, const std::unordered_map<std::string, ImportedEntity>& entities);
    static void write_string_vector(std::ostream& out, const std::vector<std::string>& values);
    static void write_dep_graph(std::ostream& out, const std::vector<RuleDependency>& graph);
    static void write_tree_access(std::ostream& out, const std::optional<TreeAccess>& access);
    void write_contract(std::ostream& out, const HandlerContract& contract);
    void write_pair_plan(std::ostream& out, const PairPlan& plan);
    static void write_expr_path(std::ostream& out, const ExprPath& path);
    static void write_equality_key(std::ostream& out, const EqualityJoinKey& key);
    static void write_equality_join(std::ostream& out, const std::optional<EqualityJoinPlan>& join);
    void write_handler_contracts(std::ostream& out, const std::vector<InferredHandlerContract>& contracts);
    void write_execution_graph(std::ostream& out, const ExecutionGraph& graph);
    static void write_group_facts(std::ostream& out, const ExecutionGraph& graph);
    static void write_string_pool(std::ostream& out, const StringPool& pool);

    // ── Read helpers ────────────────────────────────────────────────────────
    static uint8_t read_u8(std::istream& in);
    static uint32_t read_u32(std::istream& in);
    static uint64_t read_u64(std::istream& in);
    static int64_t read_i64(std::istream& in);
    static double read_double(std::istream& in);
    static bool read_bool(std::istream& in);
    static std::string read_str(std::istream& in);
    static SymbolId read_symbol_id(std::istream& in);
    static std::optional<SymbolId> read_optional_symbol_id(std::istream& in);
    static std::optional<PhaseRate> read_phase_rate(std::istream& in);
    static ResolvedHandlerTrigger read_trigger(std::istream& in);
    static HandlerIdentity read_handler_identity(std::istream& in);
    static DeclarationOrder read_declaration_order(std::istream& in);
    static ScheduleEdgeOrientation read_orientation(std::istream& in);
    static SourceLocation read_location(std::istream& in);
    TypeInfo read_type_info(std::istream& in);
    ResolvedField read_field(std::istream& in);

    std::unordered_map<std::string, ResolvedTrait> read_traits(std::istream& in);
    static std::unordered_map<std::string, ResolvedState> read_states(std::istream& in);
    std::unordered_map<std::string, ResolvedRelation> read_relations(std::istream& in);
    std::unordered_map<std::string, ResolvedStruct> read_structs(std::istream& in);
    static std::unordered_map<std::string, ResolvedEnum> read_enums(std::istream& in);
    std::unordered_map<std::string, ResolvedFunc> read_funcs(std::istream& in);
    std::unordered_map<std::string, ResolvedEvent> read_events(std::istream& in);
    std::unordered_map<std::string, ResolvedPhase> read_phases(std::istream& in);
    static std::unordered_set<std::string> read_string_set(std::istream& in);
    static std::unordered_set<SymbolId> read_symbol_set(std::istream& in);
    static std::vector<SymbolId> read_symbol_vector(std::istream& in);
    static FieldAccess read_field_access(std::istream& in);
    static std::vector<EntityTarget> read_entity_targets(std::istream& in);
    static FeedNode read_feed(std::istream& in);
    static std::unordered_map<SymbolId, FieldAccess> read_field_table(std::istream& in);
    static std::unordered_map<SymbolId, std::map<std::string, FieldWriteKind>> read_write_kinds(std::istream& in);
    static NamedFieldTable read_named_field_table(std::istream& in);
    static std::unordered_map<std::string, ImportedEntity> read_entities(std::istream& in);
    static std::vector<std::string> read_string_vector(std::istream& in);
    static std::vector<RuleDependency> read_dep_graph(std::istream& in);
    static std::optional<TreeAccess> read_tree_access(std::istream& in);
    HandlerContract read_contract(std::istream& in);
    PairPlan read_pair_plan(std::istream& in);
    static ExprPath read_expr_path(std::istream& in);
    static EqualityJoinKey read_equality_key(std::istream& in);
    static std::optional<EqualityJoinPlan> read_equality_join(std::istream& in);
    std::vector<InferredHandlerContract> read_handler_contracts(std::istream& in);
    ExecutionGraph read_execution_graph(std::istream& in);
    static void read_group_facts(std::istream& in, ExecutionGraph& graph);
    static StringPool read_string_pool(std::istream& in);

    ErrorReporter& errors_;
};

}  // namespace cactus
