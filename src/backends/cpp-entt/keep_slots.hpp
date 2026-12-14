#pragma once

#include "frontend/field_folds.hpp"
#include "frontend/keep_inputs.hpp"
#include "frontend/semantic_analyzer.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cactus {

// The change feed slots a program plans so that a keep rule or a phase handler
// learns what changed since its last run: one slot per trait they read, changed
// by every membership change and host patch, one per `var` field they read or a
// handler writes, changed at every write site, and one per relation they read.
class KeepSlotPlan {
public:
    // What a reader learns of a relation slot's row change: only that one happened, an end's entity, or the row.
    enum class RelationRead : std::uint8_t { Whole, From, To, BothEnds, Row };

    struct RelationInput {
        std::uint32_t slot = 0;
        RelationRead read  = RelationRead::Whole;
    };

    struct Keep {
        std::uint32_t index = 0;
        std::vector<std::uint32_t> slots;  // sorted
        std::vector<RelationInput> relations;
        // What it keeps: a change it did not make itself, by host code, makes it run again.
        std::optional<std::uint32_t> output_slot;
        std::optional<SymbolId> output_relation;
        KeepEvaluation evaluation;
    };

    // A delta or full phase handler; its index follows the keeps'.
    struct Handler {
        std::uint32_t index = 0;
        std::vector<std::uint32_t> slots;  // what it reads and writes, sorted
        std::vector<RelationInput> relations;
        HandlerEvaluation evaluation;
        std::optional<std::size_t> fold;  // its field fold, in folds()
        std::size_t fold_position = 0;    // among the fold's members
    };

    // A field fold; its reader, which learns outside writes of its fields, follows the handlers'.
    struct Fold {
        std::uint32_t index = 0;
        std::vector<HandlerIdentity> members;
        std::vector<TraitFieldRef> fields;
        std::vector<std::vector<std::size_t>> member_fields;  // per member, the fields it writes
        std::vector<std::uint32_t> field_slots;               // one per field
    };

    explicit KeepSlotPlan(const DecoratedProgram& program);

    [[nodiscard]] bool empty() const {
        return keeps_.empty() && handlers_.empty() && folds_.empty();
    }
    [[nodiscard]] const Keep* keep(const HandlerIdentity& handler) const;
    [[nodiscard]] const Handler* handler(const HandlerIdentity& handler) const;
    [[nodiscard]] const std::vector<Fold>& folds() const { return folds_; }
    // Whether a handler reads or writes `slot`: a write there compares before it touches.
    [[nodiscard]] bool watched_by_handlers(std::uint32_t slot) const;
    [[nodiscard]] std::optional<std::uint32_t> trait_slot(const SymbolId& trait) const;
    // The slots a write of `field` (every field when unset) of `trait` changes.
    [[nodiscard]] std::vector<std::uint32_t> write_slots(const SymbolId& trait,
                                                         const std::optional<std::string>& field) const;
    // The slots of every tracked field `contract` writes.
    [[nodiscard]] std::vector<std::uint32_t> contract_write_slots(const HandlerContract& contract) const;

    // The program's change feeds and the storage signals that change trait slots.
    [[nodiscard]] std::string emit_setup(const DecoratedProgram& program) const;

    // `generated_change_feeds(registry).touch(...)` for each slot, one statement per line.
    // With `entity`, a delta unit that reads a slot re-evaluates only that entity's rows;
    // with `writer`, the writing handler's own unit is left alone.
    [[nodiscard]] static std::string touches(const std::vector<std::uint32_t>& slots,
                                             const std::string& indent,
                                             const std::string& entity = {},
                                             std::optional<std::uint32_t> writer = std::nullopt);

private:
    [[nodiscard]] std::string emit_host_write_check(const DecoratedProgram& program) const;
    void add_input_slots(const KeepInputs& read);
    void add_folds(const FieldFolds& folds);
    void add_slots(const KeepInputs& read, const SymbolId& kept);
    [[nodiscard]] std::vector<std::uint32_t> input_slots(const KeepInputs& read) const;
    [[nodiscard]] std::vector<RelationInput> relation_inputs(const KeepInputs& read,
                                                             const std::optional<SymbolId>& row_domain,
                                                             const std::vector<RelationEnds>& ends) const;
    [[nodiscard]] Keep make_keep(const KeepInputs& read, const SymbolId& kept) const;

    std::unordered_map<HandlerIdentity, Keep, HandlerIdentityHash> keeps_;
    std::unordered_map<HandlerIdentity, Handler, HandlerIdentityHash> handlers_;
    std::vector<Fold> folds_;
    std::vector<std::uint32_t> watched_;  // sorted
    std::map<std::string, std::pair<SymbolId, std::uint32_t>> traits_;  // by canonical id
    std::map<std::pair<std::string, std::string>, std::uint32_t> fields_;
    std::map<std::string, std::pair<SymbolId, std::uint32_t>> relations_;  // by canonical id
    std::size_t slot_count_ = 0;
};

// Scoped, not a parameter: statement rewriting reaches write sites with partial context.
class KeepSlotScope {
public:
    explicit KeepSlotScope(const KeepSlotPlan& plan);
    KeepSlotScope(const KeepSlotScope&)            = delete;
    KeepSlotScope& operator=(const KeepSlotScope&) = delete;
    KeepSlotScope(KeepSlotScope&&)                 = delete;
    KeepSlotScope& operator=(KeepSlotScope&&)      = delete;
    ~KeepSlotScope();

    [[nodiscard]] static const KeepSlotPlan* active();

private:
    const KeepSlotPlan* previous_;
};

}  // namespace cactus
