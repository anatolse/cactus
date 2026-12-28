#pragma once

#include "frontend/ast.hpp"
#include "frontend/cost_report.hpp"
#include "frontend/semantic_analyzer.hpp"

#include <functional>
#include <string>

namespace cactus {

class EnttSystemEmitter {
public:
    static std::string emit_func(const FuncNode& func, const DecoratedProgram& program);
    // Only funcs whose trait or event parameters match `reference_params`: those need the
    // component and event structs declared first.
    static std::string emit_func_declaration(const FuncNode& func, const DecoratedProgram& program, bool reference_params);
    // With `printed`, records the method of each pass it prints, by handler canonical id.
    static std::string emit_system(const RuleNode& sys, const DecoratedProgram& program, PassMethods* printed = nullptr);
    // The value a fused projector would project onto a row, computed from the row's components.
    static std::string emit_fused_value(const FusionPlan& plan, const DecoratedProgram& program);
    // C++ conditions and value of a fused trait at a live `entity`: whether it has one, and the value.
    struct FusedEntry {
        std::string present;
        std::string value;
    };
    static FusedEntry fused_entry(const FusionPlan& plan, const DecoratedProgram& program, const std::string& entity);
    // Lowers an expression of the row the domain loop is at.
    using RowValue = std::function<std::string(const ExprNode&)>;
    // What a drawing rule's domain loop runs per row. With each trait's component and alias bound,
    // `count_row` runs, then `select_row` leaves out rows; rows failing `where:` are then skipped and
    // `body` runs. A loop that met its rows out of key order runs `rewind`, then `body` again for
    // each selected row in key order, without counting it again.
    struct DrawnRows {
        std::string count_row;
        std::string select_row;
        std::string rewind;
        std::function<std::string(const RowValue&)> body;
    };
    // A loop over `rule`'s unary domain: every `each:` trait, no `without:` trait, in `order by:`
    // order, else oldest first.
    static std::string emit_domain_rows(const RuleNode& rule, const DecoratedProgram& program, const DrawnRows& drawn);
    // Puts the storage the domain loop walks back in creation order; emitted before anything binds a
    // component. Empty when the loop walks no storage.
    static std::string emit_draw_walk_start(const RuleNode& rule, const DecoratedProgram& program);
    // A drawing rule's guards before it draws: its named entities alive and bound, and its `when:`.
    static std::string emit_draw_prelude(const RuleNode& rule, const DecoratedProgram& program);
    // The active viewport's OnlyIn/Exclusive test, declared as `selection`, and the check that leaves
    // out an `entity` it does not draw by `exit` ("return" or "continue"); both empty when no entity
    // or viewport may use them.
    struct ViewSelection {
        std::string declaration;
        std::string skip;
    };
    static ViewSelection emit_view_selection(const DecoratedProgram& program,
                                             const std::string& exit,
                                             const std::string& indent);
    // `template_names` and `spawn_template`: the program's public templates, reached by name.
    static std::string emit_named_templates(const DecoratedProgram& program);
    // Lowers an expression that reads no row, such as a named entity's field.
    static std::string emit_world_value(const ExprNode& expr, const DecoratedProgram& program);
    static std::string emit_extern_system(const ExternRuleNode& sys, const DecoratedProgram& program);
    // Whether a stdlib extern rule's generated body reports each entity whose written field changed.
    static bool reports_own_writes(const ExternRuleNode& sys);
    static bool requires_entt_hierarchy_helpers(const DecoratedProgram& program);
    static std::string emit_entt_hierarchy_helpers(const DecoratedProgram& program);
    // Names each spatial index's static store; same bounds code and overlapping archetypes share one.
    static void assign_static_stores(std::string& code);
};

}  // namespace cactus
