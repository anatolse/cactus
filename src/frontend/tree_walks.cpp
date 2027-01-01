#include "frontend/tree_walks.hpp"

#include "common/ast_expressions.hpp"
#include "common/joined.hpp"
#include "common/strong_components.hpp"
#include "frontend/hierarchy_forest.hpp"

#include <algorithm>
#include <array>
#include <deque>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <unordered_set>
#include <utility>
#include <variant>

namespace cactus {

namespace {

const ExprNode* other_side(const BinaryExpr& equality, const ExprNode& side) {
    return &side == equality.left.get() ? equality.right.get() : equality.left.get();
}

// The binding whose `Parent.parent` the expression reads.
std::optional<std::size_t> parent_link_holder(const ExprNode& expr) {
    const auto path = trait_field_path(expr);
    if (!path.has_value() || path->second != std::vector<std::string>{"parent"} ||
        !path->first->resolved_trait_id.has_value() || !is_hierarchy_trait(*path->first->resolved_trait_id)) {
        return std::nullopt;
    }
    return path->first->pair_binding_index;
}

bool names_binding(const ExprNode& expr, const std::string& binding) {
    const auto* ident = std::get_if<IdentExpr>(&expr.expr);
    return ident != nullptr && ident->name == binding && !ident->resolved_entity_id.has_value();
}

struct ParentJoin {
    std::size_t child = 0;
    SourceLocation location;
};

std::optional<ParentJoin> find_parent_join(const RuleNode& rule, const HandlerContract& contract) {
    if (!rule.where_clause.has_value()) {
        return std::nullopt;
    }
    for (const auto& predicate : rule.where_clause->predicates) {
        for (const auto& path : chain_paths(*predicate, {}, "and")) {
            const auto& operand  = *resolve_expr_path(*predicate, path);
            const auto* equality = std::get_if<BinaryExpr>(&operand.expr);
            if (equality == nullptr || equality->op != "==") {
                continue;
            }
            for (const auto* side : {equality->left.get(), equality->right.get()}) {
                const auto child = parent_link_holder(*side);
                if (child.has_value() &&
                    names_binding(*other_side(*equality, *side), contract.pair_bindings[1 - *child].name)) {
                    return ParentJoin{.child = *child, .location = equality->location};
                }
            }
        }
    }
    return std::nullopt;
}

// The keyword of a statement that changes the world; empty for any other.
struct ChangeName {
    std::string_view operator()(const EmitStmt& /*stmt*/) const { return "emit"; }
    std::string_view operator()(const SpawnStmt& /*stmt*/) const { return "spawn"; }
    std::string_view operator()(const DestroyStmt& /*stmt*/) const { return "destroy"; }
    std::string_view operator()(const LoadStmt& /*stmt*/) const { return "load"; }
    std::string_view operator()(const AddTraitStmt& /*stmt*/) const { return "add"; }
    std::string_view operator()(const RemoveTraitStmt& /*stmt*/) const { return "remove"; }
    std::string_view operator()(const SetTraitStmt& /*stmt*/) const { return "set"; }
    std::string_view operator()(const AddRelationStmt& /*stmt*/) const { return "add"; }
    std::string_view operator()(const RemoveRelationStmt& /*stmt*/) const { return "remove"; }
    template <typename Stmt>
    std::string_view operator()(const Stmt& /*stmt*/) const {
        return {};
    }
};

class AccessCollector {
public:
    AccessCollector(const RuleNode& rule, const EventHandlerNode& handler, const HandlerContract& contract)
        : rule_(&rule)
        , handler_(&handler)
        , contract_(&contract) {}

    TreeAccess collect() {
        find_target();
        if (const auto join = find_parent_join(*rule_, *contract_)) {
            access_.step = join->child == access_.target ? TreeStep::Parent : TreeStep::Child;
            access_.join = join->location;
        }
        collect_reads();
        check_clauses();
        check_body();
        return std::move(access_);
    }

private:
    void find_target() {
        for (const auto& projection : contract_->projections) {
            for (const auto& entity : projection.entities) {
                if (entity.kind == EntityTargetKind::PairBinding && !access_.target.has_value()) {
                    access_.target = entity.binding_index;
                }
            }
        }
    }

    void add_read(const SymbolId& trait,
                  std::optional<std::size_t> binding,
                  const SourceLocation& location,
                  bool kept = false) {
        if (trait.kind == SymbolKind::Trait && std::ranges::none_of(access_.reads, [&](const TreeRead& read) {
                return read.trait == trait && read.binding == binding;
            })) {
            access_.reads.push_back(TreeRead{.trait = trait, .binding = binding, .location = location, .kept = kept});
        }
    }

    void block(std::string reason, const SourceLocation& location) {
        access_.blockers.push_back(WalkBlocker{.reason = std::move(reason), .location = location});
    }

    void read_expression(const ExprNode& root) {
        visit_expression(root, [&](const ExprNode& node) {
            if (const auto* access = std::get_if<TraitAccessExpr>(&node.expr)) {
                if (assigned_.contains(access)) {
                    return;
                }
                if (access->link_target.has_value()) {
                    add_read(*access->link_target, std::nullopt, access->location);
                } else if (access->resolved_trait_id.has_value()) {
                    add_read(*access->resolved_trait_id, access->pair_binding_index, access->location);
                }
            } else if (const auto* query = std::get_if<QueryCallExpr>(&node.expr)) {
                for (const auto& filter : query->filters) {
                    if (filter.resolved_trait_id.has_value()) {
                        add_read(*filter.resolved_trait_id, std::nullopt, filter.location);
                    }
                }
            }
        });
    }

    void read_clauses() {
        const auto read = [&](const ExprNode& expr) { read_expression(expr); };
        const auto read_all = [&](const auto& clause) {
            if (clause.has_value()) {
                for (const auto& predicate : clause->predicates) {
                    read(*predicate);
                }
            }
        };
        read_all(rule_->where_clause);
        read_all(rule_->when_clause);
        if (rule_->reduce.has_value()) {
            for_each_reducer_expr(*rule_->reduce, read);
        }
        for (const auto& key : rule_->order_by) {
            read(*key.expression);
        }
    }

    // An entity that carries the trait keeps it when the rule projects the trait onto it.
    [[nodiscard]] bool keeps_trait(const SymbolId& trait, std::size_t binding) const {
        const auto found = std::ranges::find(contract_->projections, trait, &InferredProjection::trait);
        return found != contract_->projections.end() &&
               found->entities ==
                   std::vector{EntityTarget{.kind = EntityTargetKind::PairBinding, .binding_index = binding}};
    }

    void collect_reads() {
        std::unordered_set<SymbolId> written;
        for_each_statement(handler_->body, [&](const StmtNode& stmt) {
            const auto* assign = std::get_if<VarAssign>(&stmt.stmt);
            const auto target  = assign == nullptr ? std::nullopt : assign_trait_target(*assign);
            if (target.has_value() && target->first->resolved_trait_id.has_value()) {
                assigned_.insert(target->first);
                written.insert(*target->first->resolved_trait_id);
            }
        });
        for_each_statement_expression(handler_->body, [&](const ExprNode& expr) { read_expression(expr); });
        for_each_statement(handler_->body, [&](const StmtNode& stmt) {
            if (const auto* match = std::get_if<MatchStmt>(&stmt.stmt)) {
                for (const auto& arm : match->arms) {
                    if (arm.resolved_trait_id.has_value()) {
                        add_read(*arm.resolved_trait_id, matched_binding(*contract_, *match), arm.location);
                    }
                }
            }
        });
        read_clauses();
        for (std::size_t index = 0; index < rule_->pairs->bindings.size(); ++index) {
            const auto& binding = rule_->pairs->bindings[index];
            for (const auto* entries : {&binding.traits, &binding.exclude.entries}) {
                for (const auto& entry : *entries) {
                    if (entry.resolved_trait_id.has_value()) {
                        const bool kept = entries == &binding.traits && keeps_trait(*entry.resolved_trait_id, index);
                        add_read(*entry.resolved_trait_id, index, entry.location, kept);
                    }
                }
            }
        }
        // A read with no site above, such as one a native function makes.
        std::map<std::string, const SymbolId*> left;  // by canonical id, for a stable order
        for (const auto* traits : {&contract_->reads, &contract_->observed_membership}) {
            for (const auto& trait : *traits) {
                if (!written.contains(trait) && !std::ranges::contains(access_.reads, trait, &TreeRead::trait)) {
                    left.emplace(make_canonical_id(trait), &trait);
                }
            }
        }
        for (const auto& [name, trait] : left) {
            add_read(*trait, std::nullopt, handler_->location);
        }
    }

    [[nodiscard]] std::string target_name() const {
        return access_.target.has_value() ? contract_->pair_bindings[*access_.target].name : "<target>";
    }

    void check_clauses() {
        const auto clause = [&](bool present, const std::string& name, const auto& location) {
            if (present) {
                block("has `" + name + "`, which a walk cannot have", location());
            }
        };
        clause(rule_->limit.has_value(), "limit:", [&] { return rule_->limit->location; });
        clause(!rule_->order_by.empty(), "order by:", [&] { return rule_->order_by.front().location; });
        clause(rule_->keep.has_value(), "keep", [&] { return rule_->keep->location; });
        if (access_.step == TreeStep::Child && !rule_->reduce.has_value()) {
            block("runs once for each child, so it needs `reduce per " + target_name() + ":`", handler_->location);
        }
        if (!handler_->resolved_trigger.has_value() || handler_->resolved_trigger->kind != HandlerTriggerKind::Phase) {
            block("runs on `" + handler_->event_name + "`, but a walk needs a phase", handler_->location);
        }
    }

    void block_statement(const std::string& spelling, const SourceLocation& location) {
        block("has `" + spelling + "`, but it may only project to its target", location);
    }

    [[nodiscard]] bool projects_to_target(const ProjectTraitStmt& project) const {
        return access_.target.has_value() && project.target_expr.has_value() &&
               names_binding(**project.target_expr, target_name());
    }

    void check_statement(const StmtNode& stmt) {
        if (const auto* assign = std::get_if<VarAssign>(&stmt.stmt)) {
            if (assign->target != nullptr) {
                block_statement(expression_spelling(*assign->target, assign->name) + " " + assign->op, stmt.location);
            }
        } else if (const auto* project = std::get_if<ProjectTraitStmt>(&stmt.stmt)) {
            if (!projects_to_target(*project)) {
                block_statement("project " + project->trait_name + "` to another entity than `" + target_name(),
                                stmt.location);
            }
        } else if (const auto name = std::visit(ChangeName{}, stmt.stmt); !name.empty()) {
            block_statement(std::string(name), stmt.location);
        }
    }

    void check_body() {
        const auto before = access_.blockers.size();
        for_each_statement(handler_->body, [&](const StmtNode& stmt) { check_statement(stmt); });
        for_each_statement_expression(handler_->body, [&](const ExprNode& root) {
            visit_expression(root, [&](const ExprNode& node) {
                const auto* call = std::get_if<CallExpr>(&node.expr);
                if (std::holds_alternative<SpawnExpr>(node.expr)) {
                    block_statement("spawn", node.location);
                } else if (call != nullptr && call->resolved_callee_id.has_value() &&
                           stdlib_function_acts(*call->resolved_callee_id)) {
                    block_statement(expression_spelling(node, "call"), node.location);
                }
            });
        });
        const bool acts = !contract_->writes.empty() || !contract_->commands.empty() || !contract_->emits.empty() ||
                          !contract_->effect_acts.empty() || !contract_->native_spawns.empty();
        if (acts && access_.blockers.size() == before) {
            block("changes the world, but it may only project to its target", handler_->location);
        }
    }

    const RuleNode* rule_;
    const EventHandlerNode* handler_;
    const HandlerContract* contract_;
    TreeAccess access_;
    std::set<const TraitAccessExpr*> assigned_;  // the left sides of assignments, which are no reads
};

// Whether `reader` can see what `producer` projects.
bool reads_projection(const HandlerContract& reader, const HandlerContract& producer) {
    return std::ranges::any_of(producer.projects, [&](const SymbolId& trait) {
        if (reader.observes_membership(trait)) {
            return true;
        }
        return reader.reads.contains(trait) &&
               overlapping_fields(producer.projected_fields(trait), field_access(reader.read_fields, trait)).has_value();
    });
}

bool reads_own_projection(const HandlerContract& contract) {
    return contract.tree_access.has_value() && std::ranges::any_of(contract.tree_access->reads, [&](const TreeRead& read) {
               return !read.kept && contract.projects.contains(read.trait);
           });
}

TreeStep step_of(const TreeAccess& access, const TreeRead& read) {
    return read.binding.has_value() && read.binding != access.target ? access.step : TreeStep::None;
}

// The members of each cycle of `edges`, ascending; the cycles by their first member.
std::vector<std::vector<std::size_t>> edge_cycles(const std::vector<std::vector<StrongComponents::NodeIndex>>& edges) {
    const StrongComponents strong(edges);
    std::vector<std::vector<std::size_t>> cycles(edges.size());
    for (std::size_t index = 0; index < edges.size(); ++index) {
        cycles[strong.components()[index]].push_back(index);
    }
    std::erase_if(cycles, [&](const std::vector<std::size_t>& members) {
        return members.empty() ||
               (members.size() == 1 && !std::ranges::contains(edges[members.front()], members.front()));
    });
    std::ranges::sort(cycles, {}, [](const std::vector<std::size_t>& members) { return members.front(); });
    return cycles;
}

std::string at(const SourceLocation& location) {
    std::ostringstream text;
    text << " at " << location;
    return text.str();
}

class WalkCheck {
public:
    WalkCheck(const ExecutionGraph& graph, const std::vector<std::size_t>& members) {
        for (const auto member : members) {
            handlers_.push_back(&graph.handlers[member]);
        }
    }

    [[nodiscard]] bool takes_a_step() const {
        return std::ranges::any_of(handlers_, [&](const HandlerNode* handler) {
            const auto& access = handler->contract.tree_access;
            return access.has_value() && std::ranges::any_of(access->reads, [&](const TreeRead& read) {
                       return inner(read.trait) && step_of(*access, read) != TreeStep::None;
                   });
        });
    }

    // Reports the reads and clauses that keep the cycle from being a walk.
    bool check(ErrorReporter& errors) {
        for (const auto* handler : handlers_) {
            if (handler->contract.tree_access.has_value()) {
                check_reads(*handler, *handler->contract.tree_access);
            } else {
                fail(name(*handler) + " reads " + inner_reads(*handler) + " without a `Parent` step", handler->location);
            }
        }
        if (first_[0].has_value() && first_[1].has_value()) {
            fail(first_[0]->first + " and " + first_[1]->first + " go in both directions", first_[1]->second);
        }
        const bool reads_fit = reasons_.empty();
        for (const auto* handler : handlers_) {
            if (handler->contract.tree_access.has_value()) {
                for (const auto& blocker : handler->contract.tree_access->blockers) {
                    fail(name(*handler) + " " + blocker.reason, blocker.location);
                }
            }
        }
        if (reasons_.empty()) {
            return true;
        }
        std::vector<std::string> names;
        std::ranges::transform(handlers_, std::back_inserter(names), [](const auto* handler) { return name(*handler); });
        const auto header = names.size() == 1 ? names.front() + " reads its own projection"
                                              : joined(names, " and ") + " read each other's projections";
        errors.error(*location_,
                     header +
                         (reads_fit ? ", so it is a walk along `Parent`: "
                                    : "; each such read must go one `Parent` step, and all in one direction: ") +
                         joined(reasons_, "; "));
        return false;
    }

    [[nodiscard]] bool parents_first() const { return first_[0].has_value(); }

private:
    static std::string name(const HandlerNode& handler) { return "'" + make_canonical_id(handler.identity.rule) + "'"; }

    [[nodiscard]] bool inner(const SymbolId& trait) const { return projectors(trait) > 0; }

    [[nodiscard]] std::ptrdiff_t projectors(const SymbolId& trait) const {
        return std::ranges::count_if(handlers_,
                                     [&](const auto* handler) { return handler->contract.projects.contains(trait); });
    }

    [[nodiscard]] std::string inner_reads(const HandlerNode& reader) const {
        std::set<std::string> names;
        for (const auto* producer : handlers_) {
            for (const auto& trait : producer->contract.projects) {
                if (producer != &reader &&
                    (reader.contract.reads.contains(trait) || reader.contract.observes_membership(trait))) {
                    names.insert("`" + trait.local_name + "`");
                }
            }
        }
        return joined({names.begin(), names.end()}, ", ");
    }

    void fail(std::string reason, const SourceLocation& location) {
        if (!location_.has_value()) {
            location_ = location;
        }
        reasons_.push_back(std::move(reason) + at(location));
    }

    void check_reads(const HandlerNode& handler, const TreeAccess& access) {
        for (const auto& read : access.reads) {
            if (!inner(read.trait) || (read.kept && projectors(read.trait) == 1)) {
                continue;
            }
            const auto what = name(handler) + " reads `" + read.trait.local_name + "`";
            if (!read.binding.has_value()) {
                fail(what + " through neither binding", read.location);
                continue;
            }
            const auto& bindings = handler.contract.pair_bindings;
            const auto& binding  = bindings[*read.binding].name;
            if (read.binding == access.target) {
                fail(what + " of the target `" + binding + "`", read.location);
                continue;
            }
            if (access.step == TreeStep::None) {
                fail(what + " of `" + binding + "`, which is neither the parent nor a child of the target" +
                         (access.target.has_value() ? " `" + bindings[*access.target].name + "`" : ""),
                     read.location);
                continue;
            }
            const bool parent = access.step == TreeStep::Parent;
            auto& first       = first_.at(parent ? 0 : 1);
            if (!first.has_value()) {
                first.emplace(what + " of the " + (parent ? "parent `" : "child `") + binding + "`", read.location);
            }
        }
    }

    std::vector<const HandlerNode*> handlers_;
    std::array<std::optional<std::pair<std::string, SourceLocation>>, 2> first_;  // to the parent, to a child
    std::vector<std::string> reasons_;
    std::optional<SourceLocation> location_;
};

}  // namespace

std::optional<TreeAccess> derive_tree_access(const RuleNode& rule,
                                             const EventHandlerNode& handler,
                                             const HandlerContract& contract) {
    if (!rule.pairs.has_value() || contract.pair_bindings.size() != 2 || contract.projections.empty()) {
        return std::nullopt;
    }
    return AccessCollector(rule, handler, contract).collect();
}

std::vector<ProjectionCycle> find_projection_cycles(const ExecutionGraph& graph, ErrorReporter& errors) {
    std::vector<std::vector<StrongComponents::NodeIndex>> edges(graph.handlers.size());
    std::vector<std::size_t> projectors;
    for (std::size_t index = 0; index < graph.handlers.size(); ++index) {
        if (!graph.handlers[index].contract.projects.empty()) {
            projectors.push_back(index);
        }
    }
    for (const auto reader : projectors) {
        for (const auto producer : projectors) {
            const auto& left  = graph.handlers[reader];
            const auto& right = graph.handlers[producer];
            if (reader == producer ? reads_own_projection(left.contract)
                                   : left.identity.trigger == right.identity.trigger &&
                                         reads_projection(left.contract, right.contract)) {
                edges[reader].push_back(static_cast<StrongComponents::NodeIndex>(producer));
            }
        }
    }
    std::vector<ProjectionCycle> cycles;
    for (auto& members : edge_cycles(edges)) {
        WalkCheck walk(graph, members);
        if (members.size() == 1 || walk.takes_a_step()) {
            const bool valid = walk.check(errors);
            cycles.push_back(
                ProjectionCycle{.members = std::move(members), .valid = valid, .parents_first = walk.parents_first()});
        }
    }
    return cycles;
}

namespace {

using Followers = std::map<std::string, std::vector<HandlerIdentity>>;  // by canonical id

// A path of schedule edges from one rule of a walk through handlers outside it to another rule.
std::vector<std::string> path_back(const Followers& followers, const std::map<std::string, std::size_t>& walk_of, std::size_t walk) {
    const auto inside = [&](const std::string& id) {
        const auto found = walk_of.find(id);
        return found != walk_of.end() && found->second == walk;
    };
    for (const auto& [start, unused] : walk_of) {
        if (!inside(start)) {
            continue;
        }
        std::set<std::string> seen;
        std::deque<std::vector<std::string>> pending{{start}};
        while (!pending.empty()) {
            const auto path = std::move(pending.front());
            pending.pop_front();
            const auto next = followers.find(path.back());
            if (next == followers.end()) {
                continue;
            }
            for (const auto& follower : next->second) {
                auto longer = path;
                longer.push_back(follower.canonical_id());
                if (!inside(longer.back())) {
                    if (seen.insert(longer.back()).second) {
                        pending.push_back(std::move(longer));
                    }
                } else if (path.size() > 1) {
                    return longer;
                }
            }
        }
    }
    return {};
}

}  // namespace

void order_walks_as_one_step(ExecutionGraph& graph, const std::vector<ProjectionCycle>& cycles, ErrorReporter& errors) {
    std::map<std::string, std::size_t> walk_of;
    for (std::size_t walk = 0; walk < cycles.size(); ++walk) {
        if (cycles[walk].valid && cycles[walk].members.size() > 1) {
            for (const auto member : cycles[walk].members) {
                walk_of.emplace(graph.handlers[member].identity.canonical_id(), walk);
            }
        }
    }
    if (walk_of.empty()) {
        return;
    }
    Followers followers;
    std::set<std::pair<std::string, std::string>> ordered;
    for (const auto& edge : graph.schedule_edges) {
        if (ordered.emplace(edge.before.canonical_id(), edge.after.canonical_id()).second) {
            followers[edge.before.canonical_id()].push_back(edge.after);
        }
    }
    std::set<std::size_t> broken;
    for (std::size_t walk = 0; walk < cycles.size(); ++walk) {
        if (const auto path = path_back(followers, walk_of, walk); !path.empty()) {
            errors.error({},
                         "handler cycle: " + joined(path, " -> ") + "; '" + path.front() + "' and '" + path.back() +
                             "' belong to one walk along `Parent`, which runs as one step");
            broken.insert(walk);
        }
    }
    const auto members_of = [&](const HandlerIdentity& handler) {
        const auto found = walk_of.find(handler.canonical_id());
        std::vector<HandlerIdentity> members;
        if (found == walk_of.end() || broken.contains(found->second)) {
            members.push_back(handler);
            return members;
        }
        for (const auto member : cycles[found->second].members) {
            members.push_back(graph.handlers[member].identity);
        }
        return members;
    };
    std::vector<ScheduleEdge> added;
    for (const auto& edge : graph.schedule_edges) {
        const auto before = walk_of.find(edge.before.canonical_id());
        const auto after  = walk_of.find(edge.after.canonical_id());
        if (before != walk_of.end() && after != walk_of.end() && before->second == after->second) {
            continue;
        }
        for (const auto& first : members_of(edge.before)) {
            for (const auto& second : members_of(edge.after)) {
                if (ordered.emplace(first.canonical_id(), second.canonical_id()).second) {
                    added.push_back(ScheduleEdge{.before      = first,
                                                 .after       = second,
                                                 .kind        = ScheduleEdgeKind::TreeWalk,
                                                 .orientation = edge.orientation});
                }
            }
        }
    }
    std::ranges::move(added, std::back_inserter(graph.schedule_edges));
}

void record_tree_walks(ExecutionGraph& graph, const std::vector<ProjectionCycle>& cycles) {
    graph.tree_walks.clear();
    for (const auto& cycle : cycles) {
        if (!cycle.valid) {
            continue;
        }
        TreeWalk walk{.parents_first = cycle.parents_first};
        for (const auto& identity : graph.stable_topological_order) {
            if (std::ranges::any_of(cycle.members, [&](std::size_t member) {
                    return graph.handlers[member].identity == identity;
                })) {
                walk.handlers.push_back(identity);
            }
        }
        graph.tree_walks.push_back(std::move(walk));
    }
}

const TreeWalk* tree_walk_of(const ExecutionGraph& graph, const HandlerIdentity& handler) {
    const auto found = std::ranges::find_if(
        graph.tree_walks, [&](const TreeWalk& walk) { return std::ranges::contains(walk.handlers, handler); });
    return found == graph.tree_walks.end() ? nullptr : &*found;
}

std::string_view walk_direction(const TreeWalk& walk) {
    return walk.parents_first ? "parents first" : "children first";
}

}  // namespace cactus
