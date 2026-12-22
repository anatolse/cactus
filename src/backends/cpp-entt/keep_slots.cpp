#include "backends/cpp-entt/keep_slots.hpp"

#include "backends/cpp-entt/type_utils.hpp"
#include "frontend/projection_fusion.hpp"

#include <algorithm>
#include <utility>

namespace cactus {

namespace {

const KeepSlotPlan*& active_plan() {
    thread_local const KeepSlotPlan* plan = nullptr;
    return plan;
}

void sort_unique(std::vector<std::uint32_t>& slots) {
    std::ranges::sort(slots);
    const auto [first, last] = std::ranges::unique(slots);
    slots.erase(first, last);
}

const char* feed_end(KeepSlotPlan::RelationRead read) {
    switch (read) {
        case KeepSlotPlan::RelationRead::Whole:
            return nullptr;
        case KeepSlotPlan::RelationRead::From:
            return "From";
        case KeepSlotPlan::RelationRead::To:
            return "To";
        case KeepSlotPlan::RelationRead::BothEnds:
            return "BothEnds";
        case KeepSlotPlan::RelationRead::Row:
            return "Row";
    }
    std::unreachable();
}

KeepSlotPlan::RelationRead bound_read(const std::vector<RelationEnds>& ends, const SymbolId& relation) {
    const auto found = std::ranges::find(ends, relation, &RelationEnds::relation);
    if (found == ends.end()) {
        return KeepSlotPlan::RelationRead::Whole;
    }
    if (found->from && found->to) {
        return KeepSlotPlan::RelationRead::BothEnds;
    }
    return found->from ? KeepSlotPlan::RelationRead::From : KeepSlotPlan::RelationRead::To;
}

struct Keeper {
    const HandlerNode* handler = nullptr;
    SymbolId kept;
};

// Keep rules written in Cactus with what each keeps, in canonical order.
std::vector<Keeper> keep_handlers(const DecoratedProgram& program) {
    std::vector<Keeper> keepers;
    for (const auto& handler : program.execution_graph.handlers) {
        if (handler.kept.has_value() && handler.implementation == HandlerImplementationKind::Cactus) {
            keepers.push_back({.handler = &handler, .kept = *handler.kept});
        }
    }
    std::ranges::sort(keepers, {}, [](const Keeper& keeper) { return keeper.handler->identity.canonical_id(); });
    return keepers;
}

struct IncrementalHandler {
    const HandlerNode* handler = nullptr;
    HandlerEvaluation evaluation;
    KeepInputs inputs;  // with the `var` fields it writes among `fields`
    std::vector<RelationEnds> ends;
};

// A fused projection reports no change of its own, so its reader follows what the projector reads.
void add_fused_sources(KeepInputs& inputs,
                       const DecoratedProgram& program,
                       const HandlerIdentity& reader,
                       const TraitLookup& find_trait,
                       const RelationLookup& find_relation) {
    for (const auto* plan : fused_reads_of(program, reader)) {
        const auto projector = std::ranges::find(program.execution_graph.handlers, plan->projector, &HandlerNode::identity);
        const auto sources   = keep_inputs(projector->contract, find_trait, find_relation);
        std::ranges::copy(sources.traits, std::back_inserter(inputs.traits));
        std::ranges::copy(sources.fields, std::back_inserter(inputs.fields));
    }
}

// Phase handlers that run only for what changed, in canonical order, with what they read and write.
// A fold member's fold fields are its fold's to follow, not its own.
std::vector<IncrementalHandler> incremental_handlers(const DecoratedProgram& program,
                                                     const std::unordered_map<SymbolId, const RuleNode*>& rules,
                                                     const TraitLookup& find_trait,
                                                     const HandlerLookups& lookups,
                                                     const FieldFolds& folds) {
    std::vector<IncrementalHandler> found;
    for (const auto& handler : program.execution_graph.handlers) {
        const auto rule  = rules.find(handler.identity.rule);
        const auto level = classify_phase_handler(handler, rule == rules.end() ? nullptr : rule->second, lookups);
        if (!level.has_value() || level->level == HandlerLevel::EveryActivation) {
            continue;
        }
        auto inputs = keep_inputs(handler.contract, find_trait, lookups.find_relation);
        std::ranges::copy(written_fields(handler.contract, find_trait), std::back_inserter(inputs.fields));
        add_fused_sources(inputs, program, handler.identity, find_trait, lookups.find_relation);
        if (const auto* fold = folds.find(handler.identity)) {
            std::erase_if(inputs.fields, [&](const TraitFieldRef& field) { return std::ranges::contains(fold->fields, field); });
        }
        const auto* node = level->level == HandlerLevel::Delta ? rule_handler(*rule->second, handler.identity.trigger)
                                                               : nullptr;
        auto ends        = node == nullptr ? std::vector<RelationEnds>{}
                                           : handler_relation_ends(*rule->second, *node, handler.contract,
                                                                   lookups.find_relation);
        found.push_back(
            {.handler = &handler, .evaluation = *level, .inputs = std::move(inputs), .ends = std::move(ends)});
    }
    std::ranges::sort(found, {}, [](const IncrementalHandler& entry) { return entry.handler->identity.canonical_id(); });
    return found;
}

}  // namespace

KeepSlotPlan::KeepSlotPlan(const DecoratedProgram& program) {
    const auto find_trait = [&](const SymbolId& trait) {
        return EnttCodegenUtils::find_trait(program, make_canonical_id(trait));
    };
    const auto lookups = handler_lookups(
        program, [&](const SymbolId& relation) { return EnttCodegenUtils::find_relation(program, relation); });
    const auto& find_relation = lookups.find_relation;
    std::vector<std::pair<Keeper, KeepInputs>> inputs;
    for (const auto& keeper : keep_handlers(program)) {
        auto read = keep_inputs(keeper.handler->contract, find_trait, find_relation);
        add_slots(read, keeper.kept);
        inputs.emplace_back(keeper, std::move(read));
    }
    const auto rules = rules_by_id(program.ast);
    const auto folds = field_folds(program, find_trait, lookups);
    auto handlers    = incremental_handlers(program, rules, find_trait, lookups, folds);
    for (const auto& entry : handlers) {
        add_input_slots(entry.inputs);
    }
    for (const auto& fold : folds.folds) {
        add_input_slots({.fields = fold.fields});
    }
    for (auto& [canonical, entry] : traits_) {
        entry.second = static_cast<std::uint32_t>(slot_count_++);
    }
    for (auto& [key, slot] : fields_) {
        slot = static_cast<std::uint32_t>(slot_count_++);
    }
    for (auto& [canonical, entry] : relations_) {
        entry.second = static_cast<std::uint32_t>(slot_count_++);
    }
    for (const auto& [keeper, read] : inputs) {
        auto keep       = make_keep(read, keeper.kept);
        const auto rule = rules.find(keeper.handler->identity.rule);
        if (rule != rules.end()) {
            keep.evaluation = classify_keep(*rule->second, keeper.handler->contract, find_relation);
        }
        const bool delta = rule != rules.end() && keep.evaluation.level == KeepLevel::Delta;
        // A delta keep over a relation's rows re-evaluates the rows that changed.
        const auto row_domain = delta && rule->second->rows.has_value() ? std::optional{rule->second->rows->relation}
                                                                        : std::nullopt;
        const auto ends = delta ? keep_relation_ends(*rule->second, keeper.handler->contract, find_relation)
                                : std::vector<RelationEnds>{};
        keep.relations = relation_inputs(read, row_domain, ends);
        // A join plan's run seeds from the changed rows of every relation it reads.
        if (delta && keep_join_plan(*rule->second, keeper.handler->contract, find_relation).has_value()) {
            for (auto& input : keep.relations) {
                input.read = RelationRead::Row;
            }
        }
        keeps_.emplace(keeper.handler->identity, std::move(keep));
    }
    for (auto& entry : handlers) {
        Handler handler{.index      = static_cast<std::uint32_t>(keeps_.size() + handlers_.size()),
                        .slots      = input_slots(entry.inputs),
                        .relations  = relation_inputs(entry.inputs, std::nullopt, entry.ends),
                        .evaluation = std::move(entry.evaluation)};
        std::ranges::copy(handler.slots, std::back_inserter(watched_));
        handlers_.emplace(entry.handler->identity, std::move(handler));
    }
    add_folds(folds);
    sort_unique(watched_);
}

void KeepSlotPlan::add_folds(const FieldFolds& folds) {
    for (const auto& fold : folds.folds) {
        Fold planned{.index         = static_cast<std::uint32_t>(keeps_.size() + handlers_.size() + folds_.size()),
                     .members       = fold.members,
                     .fields        = fold.fields,
                     .member_fields = fold.member_fields};
        for (const auto& field : fold.fields) {
            planned.field_slots.push_back(fields_.at(keep_field_key(field)));
        }
        std::ranges::copy(planned.field_slots, std::back_inserter(watched_));
        for (std::size_t position = 0; position < fold.members.size(); ++position) {
            auto& handler         = handlers_.at(fold.members[position]);
            handler.fold          = folds_.size();
            handler.fold_position = position;
        }
        folds_.push_back(std::move(planned));
    }
}

void KeepSlotPlan::add_input_slots(const KeepInputs& read) {
    for (const auto& trait : read.traits) {
        traits_.try_emplace(make_canonical_id(trait), trait, 0);
    }
    for (const auto& field : read.fields) {
        fields_.try_emplace(keep_field_key(field), 0);
    }
    for (const auto& relation : read.relations) {
        relations_.try_emplace(make_canonical_id(relation), relation, 0);
    }
}

void KeepSlotPlan::add_slots(const KeepInputs& read, const SymbolId& kept) {
    add_input_slots(read);
    if (kept.kind != SymbolKind::Relation) {
        traits_.try_emplace(make_canonical_id(kept), kept, 0);
    }
}

std::vector<std::uint32_t> KeepSlotPlan::input_slots(const KeepInputs& read) const {
    std::vector<std::uint32_t> slots;
    slots.reserve(read.traits.size() + read.fields.size());
    for (const auto& trait : read.traits) {
        slots.push_back(traits_.at(make_canonical_id(trait)).second);
    }
    for (const auto& field : read.fields) {
        slots.push_back(fields_.at(keep_field_key(field)));
    }
    sort_unique(slots);
    return slots;
}

std::vector<KeepSlotPlan::RelationInput> KeepSlotPlan::relation_inputs(const KeepInputs& read,
                                                                        const std::optional<SymbolId>& row_domain,
                                                                        const std::vector<RelationEnds>& ends) const {
    std::vector<RelationInput> inputs;
    inputs.reserve(read.relations.size());
    for (const auto& relation : read.relations) {
        inputs.push_back({.slot = relations_.at(make_canonical_id(relation)).second,
                          .read = relation == row_domain ? RelationRead::Row : bound_read(ends, relation)});
    }
    return inputs;
}

KeepSlotPlan::Keep KeepSlotPlan::make_keep(const KeepInputs& read, const SymbolId& kept) const {
    Keep keep{.index = static_cast<std::uint32_t>(keeps_.size()), .slots = input_slots(read)};
    if (kept.kind == SymbolKind::Relation) {
        keep.output_relation = kept;
    } else {
        keep.output_slot = traits_.at(make_canonical_id(kept)).second;
    }
    return keep;
}

const KeepSlotPlan::Keep* KeepSlotPlan::keep(const HandlerIdentity& handler) const {
    const auto found = keeps_.find(handler);
    return found == keeps_.end() ? nullptr : &found->second;
}

const KeepSlotPlan::Handler* KeepSlotPlan::handler(const HandlerIdentity& handler) const {
    const auto found = handlers_.find(handler);
    return found == handlers_.end() ? nullptr : &found->second;
}

bool KeepSlotPlan::watched_by_handlers(std::uint32_t slot) const {
    return std::ranges::binary_search(watched_, slot);
}

std::optional<std::uint32_t> KeepSlotPlan::trait_slot(const SymbolId& trait) const {
    const auto found = traits_.find(make_canonical_id(trait));
    return found == traits_.end() ? std::nullopt : std::optional{found->second.second};
}

std::vector<std::uint32_t> KeepSlotPlan::write_slots(const SymbolId& trait,
                                                     const std::optional<std::string>& field) const {
    const auto canonical = make_canonical_id(trait);
    std::vector<std::uint32_t> slots;
    if (field.has_value()) {
        if (const auto found = fields_.find({canonical, *field}); found != fields_.end()) {
            slots.push_back(found->second);
        }
        return slots;
    }
    for (auto it = fields_.lower_bound({canonical, std::string{}}); it != fields_.end() && it->first.first == canonical;
         ++it) {
        slots.push_back(it->second);
    }
    if (const auto slot = trait_slot(trait)) {
        slots.push_back(*slot);
    }
    return slots;
}

std::vector<std::uint32_t> KeepSlotPlan::contract_write_slots(const HandlerContract& contract) const {
    std::vector<std::uint32_t> slots;
    for (const auto& trait : contract.writes) {
        const auto& access = field_access(contract.write_fields, trait);
        if (access.all) {
            std::ranges::copy(write_slots(trait, std::nullopt), std::back_inserter(slots));
            continue;
        }
        for (const auto& field : access.fields) {
            std::ranges::copy(write_slots(trait, field), std::back_inserter(slots));
        }
    }
    sort_unique(slots);
    return slots;
}

// Compares each tracked trait's `let` fields and the `var` fields some unit reads, which are
// what a direct host write could hide from a reader.
std::string KeepSlotPlan::emit_host_write_check(const DecoratedProgram& program) const {
    std::vector<std::uint32_t> slots;
    slots.reserve(fields_.size() + traits_.size());
    for (const auto& [key, slot] : fields_) {
        slots.push_back(slot);
    }
    std::string compares;
    std::string copies;
    for (const auto& [canonical, entry] : traits_) {
        const auto& [trait, slot] = entry;
        slots.push_back(slot);
        const auto* resolved = EnttCodegenUtils::find_trait(program, canonical);
        if (resolved == nullptr) {
            continue;
        }
        std::string differs;
        for (const auto& field : resolved->fields) {
            const bool read = field.is_let || fields_.contains({canonical, field.name});
            if (!read || field.is_cell || field.is_synthesized) {
                continue;
            }
            const auto name = cpp_escaped(field.name);
            differs.append("            if (!same_host_value(before.").append(name).append(", after.").append(name);
            differs.append(")) {\n                return \"").append(field.name).append("\";\n");
            differs += "            }\n";
        }
        if (differs.empty()) {
            continue;
        }
        const auto cpp = EnttCodegenUtils::trait_cpp_name(trait, trait.local_name, program);
        copies.append("        copy_host_shadow<").append(cpp).append(">(registry);\n");
        compares.append("    compare_host_shadow<").append(cpp).append(">(registry, *seen, \"").append(canonical);
        compares.append("\", [](const ").append(cpp).append("& before, const ").append(cpp);
        compares.append("& after) -> const char* {\n").append(differs);
        compares += "            return nullptr;\n        });\n";
    }
    sort_unique(slots);
    std::string out = "#ifdef CACTUS_INCREMENTAL_CHECK\n";
    out += "inline void generated_check_host_writes(entt::registry& registry, HostCheckPoint point) {\n";
    out += "    static constexpr std::array<std::uint32_t, " + std::to_string(slots.size()) + "> tracked{";
    for (std::size_t index = 0; index < slots.size(); ++index) {
        out += (index == 0 ? "" : ", ") + std::to_string(slots[index]);
    }
    out += "};\n";
    out += "    const auto seen = host_writes_seen(registry, generated_change_feeds(registry), tracked, point);\n";
    out += "    if (point == HostCheckPoint::End) {\n";
    out += copies;
    out += "        return;\n";
    out += "    }\n";
    out += "    if (!seen.has_value()) {\n";
    out += "        return;\n";
    out += "    }\n";
    out += compares;
    out += "}\n";
    out += "#endif\n\n";
    return out;
}

std::string KeepSlotPlan::emit_setup(const DecoratedProgram& program) const {
    if (empty()) {
        return {};
    }
    std::string out = "namespace cactus::runtime::entt_backend {\n";
    out += "inline void generated_attach_relations([[maybe_unused]] entt::registry& registry, [[maybe_unused]] "
           "ChangeFeeds& feeds) {\n";
    for (const auto& [canonical, entry] : relations_) {
        out += "    uncompacted_relation_store<" + EnttCodegenUtils::relation_cpp_name(entry.first) +
               ">(registry).attach(feeds, " + std::to_string(entry.second) + ");\n";
    }
    out += "}\n\n";
    out += "inline ChangeFeeds& generated_change_feeds(entt::registry& registry) {\n";
    out += "    auto& feeds = change_feeds(registry);\n";
    out += "    if (feeds.planned()) {\n";
    out += "        return feeds;\n";
    out += "    }\n";
    out += "    feeds.plan(" + std::to_string(slot_count_) + ", " +
           std::to_string(keeps_.size() + handlers_.size() + folds_.size()) + ");\n";
    // An index that follows one of these traits reads its planned slot.
    for (const auto& [canonical, entry] : traits_) {
        out += "    feeds.name_trait(entt::type_hash<" +
               EnttCodegenUtils::trait_cpp_name(entry.first, entry.first.local_name, program) +
               ">::value(), " + std::to_string(entry.second) + ");\n";
    }
    // A full unit only needs to learn that something changed.
    const auto emit_read = [&](std::uint32_t slot, std::uint32_t reader, bool whole, const char* end) {
        out += std::string(whole ? "    feeds.read_whole(" : "    feeds.read(") + std::to_string(slot) + ", " +
               std::to_string(reader) + (whole || end == nullptr ? "" : std::string(", FeedEnd::") + end) + ");\n";
    };
    const auto emit_reads = [&](std::uint32_t reader,
                                const std::vector<std::uint32_t>& slots,
                                const std::vector<RelationInput>& relations,
                                bool whole) {
        for (const auto slot : slots) {
            emit_read(slot, reader, whole, nullptr);
        }
        for (const auto& relation : relations) {
            emit_read(relation.slot, reader, whole || relation.read == RelationRead::Whole, feed_end(relation.read));
        }
    };
    std::vector<const Keep*> ordered;
    ordered.reserve(keeps_.size());
    for (const auto& [identity, keep] : keeps_) {
        ordered.push_back(&keep);
    }
    std::ranges::sort(ordered, {}, &Keep::index);
    for (const auto* keep : ordered) {
        emit_reads(keep->index, keep->slots, keep->relations, keep->evaluation.level != KeepLevel::Delta);
    }
    std::vector<const Handler*> handlers;
    handlers.reserve(handlers_.size());
    for (const auto& [identity, handler] : handlers_) {
        handlers.push_back(&handler);
    }
    std::ranges::sort(handlers, {}, &Handler::index);
    for (const auto* handler : handlers) {
        emit_reads(handler->index, handler->slots, handler->relations, handler->evaluation.level == HandlerLevel::Full);
    }
    for (const auto& fold : folds_) {
        emit_reads(fold.index, fold.field_slots, {}, false);
    }
    out += "    generated_attach_relations(registry, feeds);\n";
    out += "    return feeds;\n";
    out += "}\n\n";
    out += emit_host_write_check(program);
    out += "inline void generated_connect_keep_inputs(entt::registry& registry) {\n";
    out += "#ifdef CACTUS_INCREMENTAL_CHECK\n";
    out += "    host_write_check() = &generated_check_host_writes;\n";
    out += "#endif\n";
    out += "    auto& feeds = generated_change_feeds(registry);\n";
    for (const auto& [canonical, entry] : traits_) {
        out += "    follow_planned_trait<" +
               EnttCodegenUtils::trait_cpp_name(entry.first, entry.first.local_name, program) +
               ">(registry, feeds, " + std::to_string(entry.second) + ");\n";
    }
    out += "    generated_attach_relations(registry, feeds);\n";
    out += "}\n";
    out += "}  // namespace cactus::runtime::entt_backend\n\n";
    return out;
}

std::string KeepSlotPlan::touches(const std::vector<std::uint32_t>& slots,
                                  const std::string& indent,
                                  const std::string& entity,
                                  std::optional<std::uint32_t> writer) {
    std::string arguments = entity.empty() ? std::string{} : ", " + entity;
    if (writer.has_value()) {
        arguments += (entity.empty() ? ", std::nullopt, " : ", ") + std::to_string(*writer) + "U";
    }
    std::string out;
    for (const auto slot : slots) {
        out.append(indent).append("cactus::runtime::entt_backend::generated_change_feeds(registry).touch(");
        out.append(std::to_string(slot)).append(arguments).append(");\n");
    }
    return out;
}

KeepSlotScope::KeepSlotScope(const KeepSlotPlan& plan) : previous_(std::exchange(active_plan(), &plan)) {}

KeepSlotScope::~KeepSlotScope() {
    active_plan() = previous_;
}

const KeepSlotPlan* KeepSlotScope::active() {
    return active_plan();
}

}  // namespace cactus
