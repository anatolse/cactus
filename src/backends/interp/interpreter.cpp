#include "backends/interp/interpreter.hpp"

#include "backends/interp/evaluator.hpp"
#include "backends/interp/fragment_check.hpp"
#include "common/cactus_runtime.hpp"
#include "frontend/execution_graph_scheduler.hpp"
#include "frontend/hierarchy_forest.hpp"

#include <algorithm>
#include <limits>
#include <map>
#include <stdexcept>
#include <ranges>
#include <set>
#include <tuple>

namespace cactus::interp {

namespace {

constexpr const char* kHostClock = "host";

// A net lifecycle change of a round, with its delivery order key.
struct Change {
    std::tuple<std::size_t, std::size_t, int, TraitIndex> order;  // command, first touch of the entity in it, kind, trait
    Occurrence occurrence;
    std::vector<const HandlerEntry*> causes;
};

}  // namespace

bool lifecycle_holds(const World& world, const ProgramIndex& index, const Occurrence& occurrence) {
    const bool carried = world.has(occurrence.recipient, index.trait(occurrence.symbol)->index);
    return occurrence.kind == OccurrenceKind::Added ? carried : !carried;
}

Machine::Machine(const DecoratedProgram& program)
    : index_(program)
    , world_(index_.schemas(), index_.relation_schemas()) {}

std::size_t Machine::delayed_count(const std::string& clock) const {
    const auto found = delayed_.find(clock);
    return found == delayed_.end() ? 0 : found->second.size();
}

namespace {

std::string consumer_suffix(const QueueEntry& entry) {
    std::string text;
    for (const auto* consumer : entry.consumers) {
        text += (consumer == entry.consumers.front() ? " for " : ", ") + consumer->graph->identity.canonical_id();
    }
    return text;
}

}  // namespace

std::string Machine::delayed_text(Consumers consumers) const {
    const auto identity = [this](std::uint64_t id) { return world_.identity_text(id); };
    std::string text;
    for (const auto& [clock, entries] : delayed_) {
        for (const auto& entry : entries) {
            const auto& occurrence = entry.occurrence;
            text += "delayed " + clock + ": ";
            if (occurrence.is_lifecycle()) {
                text += (occurrence.kind == OccurrenceKind::Added ? "added " : "removed ") +
                        make_canonical_id(occurrence.symbol);
            } else {
                text += value_text(occurrence.payload, identity);
            }
            if (occurrence.recipient != 0) {
                text += " -> " + world_.identity_text(occurrence.recipient);
            }
            if (consumers == Consumers::Shown) {
                text += consumer_suffix(entry);
            }
            text += "\n";
        }
    }
    return text;
}

std::uint64_t Machine::named_entity(const SymbolId& entity) const {
    const auto found = named_.find(make_canonical_id(entity));
    if (found == named_.end()) {
        throw std::runtime_error("no entity " + make_canonical_id(entity));
    }
    return found->second;
}

void Machine::set_button(const SymbolId& input, ButtonState state) {
    buttons_.insert_or_assign(make_canonical_id(input), state);
}

Value Machine::phase_field(const SymbolId& phase, const std::string& field) const {
    const auto found = phase_payloads_.find(make_canonical_id(phase));
    if (found == phase_payloads_.end()) {
        return Value{};
    }
    const auto* value = struct_field(*found->second.as<std::shared_ptr<const StructValue>>(), field);
    return value == nullptr ? Value{} : *value;
}

// ── Requests (§5) ───────────────────────────────────────────────────────────

void Machine::arrive() {
    std::vector<const EntityNode*> nodes;
    std::map<const EntityNode*, std::pair<std::uint64_t, std::string>> handles;
    for (const auto& entity : index_.entities()) {
        const auto issued = world_.issue();
        named_.emplace(make_canonical_id(entity.symbol), issued);
        nodes.push_back(entity.node);
        handles.emplace(entity.node, std::pair{issued, make_canonical_id(entity.symbol)});
    }
    for (const auto* node : parent_first_order(nodes).order) {
        const auto& [issued, origin] = handles.at(node);
        auto building                = template_frame(nullptr, node->initializers);
        auto traits                  = node_traits(building, node->traits, building, {});
        const auto children          = spawn_nodes(building, origin, node->children, building, {});
        if (!in_range(traits, children)) {
            continue;
        }
        world_.make_live(issued, origin);
        for (auto& [trait, record] : traits) {
            world_.put(issued, trait, std::move(record));
        }
        make_children(issued, children, nullptr, 0, nullptr);
    }
    std::deque<QueueEntry> queue;
    for (const auto issued : world_.live_entities()) {
        for (const auto trait : world_.traits_of(issued)) {
            const auto& symbol = index_.trait_at(trait).symbol;
            auto consumers =
                index_.handlers_for(ResolvedHandlerTrigger{.kind = HandlerTriggerKind::TraitAdded, .symbol = symbol});
            if (consumers.empty()) {
                continue;
            }
            queue.push_back(QueueEntry{
                .occurrence = Occurrence{.kind = OccurrenceKind::Added, .symbol = symbol, .recipient = issued},
                .consumers  = std::move(consumers)});
        }
    }
    run_activation(kHostClock, {}, nullptr, std::move(queue));
}

void Machine::boundary(const SymbolId& event) {
    run_activation(kHostClock, {}, nullptr, {host_event(event, {}, 0)});
}

Occurrence Machine::bind_phase(const SymbolId& phase, const std::vector<std::pair<std::string, Value>>& fields) {
    const auto* plan = index_.phase(phase);
    if (plan == nullptr) {
        throw std::runtime_error("no phase " + make_canonical_id(phase));
    }
    const auto canonical = make_canonical_id(phase);
    Occurrence occurrence{.kind    = OccurrenceKind::Phase,
                          .symbol  = phase,
                          .payload = payload_of(plan->fields, canonical, fields, nullptr)};
    phase_payloads_.insert_or_assign(canonical, occurrence.payload);
    return occurrence;
}

void Machine::activate(const SymbolId& phase, const std::vector<std::pair<std::string, Value>>& fields) {
    const auto occurrence = bind_phase(phase, fields);
    for (const auto trait : index_.projected_in(phase)) {
        world_.clear_projected(trait);
    }
    const auto first = index_.handlers_for(ResolvedHandlerTrigger{.kind = HandlerTriggerKind::Phase, .symbol = phase});
    run_activation(make_canonical_id(phase), first, &occurrence, {}, &phase);
}

void Machine::post(const SymbolId& event,
                   const std::vector<std::pair<std::string, Value>>& fields,
                   std::uint64_t recipient) {
    host_requests_.push_back(HostRequest{.event = host_event(event, fields, recipient), .edit = {}});
}

QueueEntry Machine::host_event(const SymbolId& event,
                               const std::vector<std::pair<std::string, Value>>& fields,
                               std::uint64_t recipient) {
    const auto* resolved = index_.event(event);
    if (resolved == nullptr) {
        throw std::runtime_error("no event " + make_canonical_id(event));
    }
    const auto* node = index_.event_node(event);
    return QueueEntry{
        .occurrence = Occurrence{.kind      = OccurrenceKind::Event,
                                 .symbol    = event,
                                 .payload   = payload_of(resolved->fields,
                                                       resolved->canonical_id,
                                                       fields,
                                                       node == nullptr ? nullptr : &node->fields),
                                 .recipient = recipient},
        .consumers  = index_.handlers_for(ResolvedHandlerTrigger{.kind = HandlerTriggerKind::Event, .symbol = event})};
}

void Machine::submit(const HostEdit& edit) {
    std::vector<Command> commands;
    commands.reserve(edit.size());
    EditedStates states;
    for (const auto& command : edit) {
        commands.push_back(host_command(command));
        follow_transition(commands.back(), states);
    }
    host_requests_.push_back(HostRequest{.event = std::nullopt, .edit = std::move(commands)});
}

void Machine::follow_transition(const Command& command, EditedStates& states) const {
    if (command.kind != CommandKind::Add && command.kind != CommandKind::Remove) {
        return;
    }
    const auto& trait = index_.trait_at(command.trait);
    if (trait.state == nullptr) {
        return;
    }
    const auto& variants  = trait.state->variants;
    const auto slot       = trait.slot.value_or(trait.index);
    const auto [found, _] = states.try_emplace({command.target, slot}, world_.variant(command.target, slot));
    auto& current         = found->second;
    if (current.has_value() && variants[*current].is_final) {
        return;
    }
    if (command.kind == CommandKind::Remove) {
        current.reset();
        return;
    }
    const auto entered = *trait.state->variant_index(variant_name_of_trait(trait.symbol));
    if (current.has_value() && *current != entered && trait.state->has_arrows() &&
        !std::ranges::contains(variants[*current].exits, variants[entered].name, &StateExit::variant)) {
        throw std::invalid_argument("state `" + trait.state->name + "` declares no arrow from `" + variants[*current].name +
                                    "` to `" + variants[entered].name + "`");
    }
    current = entered;
}

std::uint64_t Machine::ranked(std::uint64_t rank) const {
    const auto identity = world_.identity_of_rank(rank);
    if (identity == 0) {
        throw std::invalid_argument("no entity of creation rank " + std::to_string(rank));
    }
    return identity;
}

const TraitEntry& Machine::editable_trait(const std::string& name) const {
    const auto* trait = index_.find_trait(name);
    if (trait == nullptr) {
        throw std::invalid_argument("no single trait named `" + name + "`");
    }
    if (trait->resolved->kept_by.has_value() || index_.program().projection_phase.contains(trait->symbol)) {
        throw std::invalid_argument("trait `" + name + "` is kept or projected; only its rule changes it");
    }
    return *trait;
}

std::pair<std::size_t, Value> Machine::host_field(TraitIndex trait, const std::pair<std::string, Value>& given) const {
    const auto& fields = index_.trait_at(trait).resolved->fields;
    const auto found   = std::ranges::find(fields, given.first, &ResolvedField::name);
    if (found == fields.end()) {
        throw std::invalid_argument("trait " + index_.trait_at(trait).resolved->canonical_id + " has no field `" +
                                    given.first + "`");
    }
    return {static_cast<std::size_t>(found - fields.begin()), coerce(given.second, found->type)};
}

Command Machine::host_command(const HostCommand& command) {
    switch (command.kind) {
        case HostCommandKind::Set: {
            const auto& trait = editable_trait(command.trait);
            Command set{.kind = CommandKind::Set, .target = ranked(command.rank), .trait = trait.index};
            for (const auto& given : command.fields) {
                auto field = host_field(trait.index, given);
                if (field_decl(trait.index, field.first).is_let) {
                    throw std::invalid_argument("`" + given.first + "` is a `let` field: it changes only by `add " +
                                                command.trait + ":`");
                }
                set.fields.push_back(std::move(field));
            }
            return set;
        }
        case HostCommandKind::Add: {
            const auto& trait = editable_trait(command.trait);
            if (trait.resolved->is_state_slot()) {
                throw std::invalid_argument("`add " + command.trait + "` names a state; add one of its variants");
            }
            if (index_.is_container(trait.symbol)) {
                throw std::invalid_argument("`" + command.trait +
                                            "` is a container trait: it is given only when its entity is made");
            }
            auto record = default_record(trait.index);
            for (const auto& value : command.fields) {
                auto [field, coerced] = host_field(trait.index, value);
                record[field]         = std::move(coerced);
            }
            project_clamped(trait.index, record);
            return Command{.kind   = CommandKind::Add,
                           .target = ranked(command.rank),
                           .traits = {{trait.index, std::move(record)}},
                           .trait  = trait.index};
        }
        case HostCommandKind::Remove: {
            const auto& trait = editable_trait(command.trait);
            if (trait.slot.has_value()) {
                throw std::invalid_argument("`" + command.trait + "` is a state's variant; remove the state");
            }
            return Command{.kind = CommandKind::Remove, .target = ranked(command.rank), .trait = trait.index};
        }
        case HostCommandKind::AddRow:
        case HostCommandKind::RemoveRow:
            break;
    }
    const auto* relation = index_.find_relation(command.relation);
    if (relation == nullptr) {
        throw std::invalid_argument("no single relation named `" + command.relation + "`");
    }
    if (!relation->index.has_value() || relation->resolved->kept_by.has_value()) {
        throw std::invalid_argument("relation `" + command.relation + "` is kept or derived; only its rule changes it");
    }
    Command row{.kind     = command.kind == HostCommandKind::AddRow ? CommandKind::AddRow : CommandKind::RemoveRow,
                .target   = ranked(command.rank),
                .relation = *relation->index,
                .to       = ranked(command.to_rank)};
    const auto& fields = relation->resolved->fields;
    for (const auto& field : fields) {
        row.row.push_back(field_default(relation->node == nullptr ? nullptr : &relation->node->fields, field));
    }
    for (const auto& [name, value] : command.fields) {
        const auto found = std::ranges::find(fields, name, &ResolvedField::name);
        if (found == fields.end()) {
            throw std::invalid_argument("relation `" + command.relation + "` has no field `" + name + "`");
        }
        row.row.at(static_cast<std::size_t>(found - fields.begin())) = coerce(value, found->type);
    }
    return row;
}

void Machine::drain_host() {
    auto pending  = std::exchange(delayed_[kHostClock], {});
    auto requests = std::exchange(host_requests_, {});
    for (auto& request : requests) {
        if (request.event.has_value()) {
            run_activation(kHostClock, {}, nullptr, {std::move(*request.event)});
            continue;
        }
        commands_ = std::move(request.edit);
        run_activation(kHostClock, {}, nullptr, {});
    }
    for (auto& entry : pending) {
        run_activation(kHostClock, {}, nullptr, {std::move(entry)});
    }
}

void Machine::discard_delayed() {
    delayed_.clear();
}

// ── Activations (§6) ────────────────────────────────────────────────────────

void Machine::run_activation(const std::string& clock,
                             const std::vector<const HandlerEntry*>& first,
                             const Occurrence* first_occurrence,
                             std::deque<QueueEntry> queue,
                             const SymbolId* phase) {
    active_ = true;
    clock_  = clock;
    queue_  = std::move(queue);
    run_set(first, first_occurrence);
    if (first_occurrence != nullptr) {
        auto waiting = std::exchange(delayed_[clock], {});
        queue_.insert(queue_.begin(), std::make_move_iterator(waiting.begin()), std::make_move_iterator(waiting.end()));
    }
    const auto deepest = phase == nullptr ? 0 : index_.deepest_keep(*phase);
    for (std::uint32_t round = 0;; ++round) {
        while (!queue_.empty()) {
            auto entry = std::move(queue_.front());
            queue_.pop_front();
            if (deliverable(entry)) {
                run_set(entry.consumers, &entry.occurrence);
            }
        }
        flush_all();
        if (commands_.empty() && round >= deepest) {
            break;
        }
        commit_round(phase, round, first_occurrence);
    }
    active_ = false;
}

bool Machine::deliverable(const QueueEntry& entry) const {
    const auto& occurrence = entry.occurrence;
    if (occurrence.recipient != 0 && !world_.is_live(occurrence.recipient)) {
        return false;
    }
    if (!entry.delayed || !occurrence.is_lifecycle()) {
        return true;
    }
    return lifecycle_holds(world_, index_, occurrence);
}

void Machine::run_set(const std::vector<const HandlerEntry*>& handlers, const Occurrence* occurrence) {
    std::set<const TreeWalk*> walked;
    for (const auto* handler : handlers) {
        if (handler->walk == nullptr) {
            run_pass(*handler, occurrence);
        } else if (walked.insert(handler->walk).second) {
            run_walk(handlers | std::views::filter([&](const auto* other) { return other->walk == handler->walk; }) |
                         std::ranges::to<std::vector>(),
                     occurrence);
        }
    }
}

bool Machine::matches(const RuleNode& rule, std::uint64_t entity) const {
    const auto carries = [&](const SymbolId& trait) { return world_.has(entity, index_.trait(trait)->index); };
    return std::ranges::all_of(rule.filter.resolved_trait_ids, carries) &&
           std::ranges::none_of(rule.exclude.resolved_trait_ids, carries);
}

bool Machine::immediate(const Occurrence& occurrence,
                        const HandlerEntry& consumer,
                        const std::vector<const HandlerEntry*>& causes) const {
    return std::ranges::any_of(causes, [&](const HandlerEntry* cause) {
        if (cause == nullptr) {
            return true;
        }
        if (!occurrence.is_lifecycle()) {
            return !index_.delayed_event(*cause, occurrence.symbol, consumer);
        }
        const auto delayed = index_.delayed_lifecycle(
            *cause, occurrence.symbol, occurrence.kind == OccurrenceKind::Added, consumer);
        return delayed != true;
    });
}

void Machine::split(Occurrence occurrence,
                    const std::vector<const HandlerEntry*>& consumers,
                    const std::vector<const HandlerEntry*>& causes) {
    std::vector<const HandlerEntry*> now;
    std::vector<const HandlerEntry*> later;
    for (const auto* consumer : consumers) {
        (immediate(occurrence, *consumer, causes) ? now : later).push_back(consumer);
    }
    if (!later.empty()) {
        delayed_[clock_].push_back(
            QueueEntry{.occurrence = occurrence, .consumers = std::move(later), .delayed = true});
    }
    if (!now.empty()) {
        queue_.push_back(QueueEntry{.occurrence = std::move(occurrence), .consumers = std::move(now)});
    }
}

void Machine::apply(const Command& command, std::size_t index, Touches& touches) {
    switch (command.kind) {
        case CommandKind::Spawn:
            if (!in_range(command.traits, command.children) || !admits_singles(command)) {
                return;
            }
            for (const auto trait : command.traits | std::views::keys) {
                touch_added(command.target, trait, command.producer, index, touches);
            }
            world_.make_live(command.target, command.origin);
            for (const auto& [trait, record] : command.traits) {
                world_.put(command.target, trait, record);
            }
            make_children(command.target, command.children, command.producer, index, &touches);
            return;
        case CommandKind::Destroy:
            destroy(command, index, touches);
            return;
        case CommandKind::Add:
            add(command, index, touches);
            return;
        case CommandKind::Remove:
            remove(command, index, touches);
            return;
        case CommandKind::Set:
            set(command);
            return;
        case CommandKind::AddRow:
            add_row(command);
            return;
        case CommandKind::RemoveRow:
            world_.erase_rows(command.relation,
                              command.any_from ? std::nullopt : std::optional{command.target},
                              command.any_to ? std::nullopt : std::optional{command.to});
            return;
    }
}

void Machine::add_row(const Command& command) {
    const auto& schema = world_.relations().at(command.relation);
    if (world_.has(command.target, schema.from_trait) && world_.has(command.to, schema.to_trait)) {
        world_.put_row(command.relation, command.target, command.to, command.row);
    }
}

void Machine::make_children(std::uint64_t parent,
                            const std::vector<SpawnNode>& children,
                            const HandlerEntry* producer,
                            std::size_t index,
                            Touches* touches) {
    for (const auto& child : children) {
        const auto issued = world_.issue();
        auto traits       = child.traits;
        traits.push_back(parent_record(parent));
        std::ranges::sort(traits, {}, &std::pair<TraitIndex, Record>::first);
        for (const auto trait : traits | std::views::keys) {
            if (touches != nullptr) {
                touch_added(issued, trait, producer, index, *touches);
            }
        }
        world_.make_live(issued, child.origin);
        for (auto& [trait, record] : traits) {
            world_.put(issued, trait, std::move(record));
        }
        make_children(issued, child.children, producer, index, touches);
    }
}

void Machine::destroy(const Command& command, std::size_t index, Touches& touches) {
    for (const auto doomed : subtree(command.target)) {
        for (const auto trait : world_.traits_of(doomed)) {
            if (index_.watched(trait)) {
                (void)touches.at(world_, doomed, trait, index);
            }
        }
        world_.destroy(doomed);
    }
}

void Machine::touch_added(
    std::uint64_t entity, TraitIndex trait, const HandlerEntry* producer, std::size_t index, Touches& touches) {
    if (index_.watched(trait)) {
        touches.at(world_, entity, trait, index).adders.push_back(producer);
    }
    const auto slot = index_.trait_at(trait).slot;
    if (slot.has_value() && index_.watched(*slot) && !world_.has(entity, *slot)) {
        touches.at(world_, entity, *slot, index).adders.push_back(producer);
    }
}

void Machine::take(std::uint64_t entity,
                   TraitIndex trait,
                   bool keeps_state,
                   const HandlerEntry* producer,
                   std::size_t index,
                   Touches& touches) {
    const auto slot = index_.trait_at(trait).slot;
    if (!keeps_state && slot.has_value() && index_.watched(*slot)) {
        touches.at(world_, entity, *slot, index).removers.push_back(producer);
    }
    auto* touch   = index_.watched(trait) ? &touches.at(world_, entity, trait, index) : nullptr;
    auto snapshot = world_.take(entity, trait);
    if (touch != nullptr) {
        touch->removers.push_back(producer);
        touch->snapshot = std::move(snapshot);
    }
}

std::optional<TraitIndex> Machine::variant_trait(std::uint64_t entity, TraitIndex slot) const {
    return world_.variant(entity, slot).transform([&](std::size_t at) { return world_.schemas().at(slot).variants.at(at); });
}

bool Machine::is_final(std::uint64_t entity, TraitIndex slot) const {
    const auto variant = world_.variant(entity, slot);
    return variant.has_value() && index_.trait_at(slot).state->variants.at(*variant).is_final;
}

void Machine::add(const Command& command, std::size_t index, Touches& touches) {
    const auto* hierarchy = index_.find_trait("std.core.Parent");
    if (hierarchy != nullptr && command.trait == hierarchy->index) {
        const auto parent = command.traits.front().second.at(field_index(command.trait, "parent")).as<EntityValue>().issue;
        if (std::ranges::contains(subtree(command.target), parent)) {
            return;
        }
    }
    const auto slot = index_.trait_at(command.trait).slot;
    if (!world_.is_live(command.target) || (slot.has_value() && is_final(command.target, *slot)) ||
        !in_range(command.trait, command.traits.front().second) || !admits_singles(command)) {
        return;
    }
    const auto left = slot.and_then([&](TraitIndex state) { return variant_trait(command.target, state); });
    touch_added(command.target, command.trait, command.producer, index, touches);
    world_.put(command.target, command.trait, command.traits.front().second);
    if (left.has_value() && *left != command.trait) {
        take(command.target, *left, true, command.producer, index, touches);
    }
}

namespace {

// Where a spawned tree carries the trait: at its root, at a child, or nowhere.
enum class Place : std::uint8_t { None, Root, Child };

bool carries(const TraitRecords& traits, TraitIndex trait) {
    return std::ranges::contains(traits, trait, &TraitRecords::value_type::first);
}

bool carries(const std::vector<SpawnNode>& nodes, TraitIndex trait) {
    return std::ranges::any_of(
        nodes, [&](const SpawnNode& node) { return carries(node.traits, trait) || carries(node.children, trait); });
}

Place place_of(const Command& command, TraitIndex trait) {
    if (carries(command.traits, trait)) {
        return Place::Root;
    }
    return carries(command.children, trait) ? Place::Child : Place::None;
}

}  // namespace

std::vector<SingleRound> Machine::single_rounds(const std::vector<Command>& commands) const {
    std::vector<SingleRound> rounds;
    const auto live = world_.live_entities();
    for (TraitIndex trait = 0; trait < world_.schemas().size(); ++trait) {
        if (!index_.trait_at(trait).resolved->is_single) {
            continue;
        }
        const auto carrier =
            std::ranges::find_if(live, [&](std::uint64_t entity) { return world_.has(entity, trait); });
        SingleRound round{.trait = trait};
        if (carrier != live.end()) {
            round.carrier = *carrier;
            round.stays   = carrier_stays(commands, *carrier, trait);
        }
        rounds.push_back(round);
    }
    return rounds;
}

// Follows the commands in order on a copy of the hierarchy, where 0 is the parent of a root.
bool Machine::carrier_stays(const std::vector<Command>& commands, std::uint64_t carrier, TraitIndex trait) const {
    const auto* hierarchy = index_.find_trait("std.core.Parent");
    std::map<std::uint64_t, std::uint64_t> parents;
    for (const auto entity : world_.live_entities()) {
        parents[entity] = parent_of(entity).value_or(0);
    }
    const auto owns = [&](std::uint64_t ancestor, std::uint64_t entity) {
        while (entity != 0 && entity != ancestor) {
            entity = parents.at(entity);
        }
        return entity == ancestor;
    };
    const auto attach = [&](std::uint64_t entity, const Record& record) {
        const auto parent = record.at(field_index(hierarchy->index, "parent")).as<EntityValue>().issue;
        const auto known  = parents.contains(parent) ? parent : 0;
        if (known == 0 || !owns(entity, known)) {
            parents[entity] = known;
        }
    };
    const auto may_be_refused = [&](const Command& spawn) {
        for (TraitIndex made = 0; made < world_.schemas().size(); ++made) {
            const auto& entry = index_.trait_at(made);
            if ((entry.ranged || entry.resolved->is_single) && place_of(spawn, made) != Place::None) {
                return true;
            }
        }
        return false;
    };
    for (const auto& command : commands) {
        const bool known = parents.contains(command.target);
        if (command.kind == CommandKind::Spawn && !may_be_refused(command)) {
            parents[command.target] = 0;
            for (const auto& [made, record] : command.traits) {
                if (hierarchy != nullptr && made == hierarchy->index) {
                    attach(command.target, record);
                }
            }
        } else if (command.kind == CommandKind::Destroy && known) {
            if (owns(command.target, carrier)) {
                return false;
            }
            std::vector<std::uint64_t> doomed;
            for (const auto entity : parents | std::views::keys) {
                if (owns(command.target, entity)) {
                    doomed.push_back(entity);
                }
            }
            for (const auto entity : doomed) {
                parents.erase(entity);
            }
        } else if (command.kind == CommandKind::Remove && command.target == carrier && command.trait == trait) {
            return false;
        } else if (known && hierarchy != nullptr && command.trait == hierarchy->index) {
            if (command.kind == CommandKind::Add) {
                attach(command.target, command.traits.front().second);
            } else if (command.kind == CommandKind::Remove) {
                parents[command.target] = 0;
            }
        }
    }
    return true;
}

bool Machine::admits_singles(const Command& command) {
    std::vector<std::pair<SingleRound*, std::uint64_t>> gifts;
    for (auto& round : singles_) {
        const auto place = place_of(command, round.trait);
        if (place == Place::None || (round.stays && round.carrier == command.target)) {
            continue;
        }
        const auto receiver = place == Place::Root ? command.target : kSpawnedChild;
        const bool given    = round.given != 0 && (receiver == kSpawnedChild || round.given != receiver);
        if (round.stays || given) {
            return false;
        }
        gifts.emplace_back(&round, receiver);
    }
    for (const auto& [round, receiver] : gifts) {
        round->given = receiver;
    }
    return true;
}

std::optional<std::uint64_t> Machine::parent_of(std::uint64_t entity) const {
    const auto* hierarchy = index_.find_trait("std.core.Parent");
    const auto* record    = hierarchy == nullptr ? nullptr : world_.record(entity, hierarchy->index);
    if (record == nullptr) {
        return std::nullopt;
    }
    const auto parent = record->at(field_index(hierarchy->index, "parent")).as<EntityValue>().issue;
    return world_.is_live(parent) ? std::optional{parent} : std::nullopt;
}

std::vector<std::uint64_t> Machine::subtree(std::uint64_t root) const {
    if (!world_.is_live(root)) {
        return {};
    }
    std::vector<std::uint64_t> members{root};
    for (bool grew = true; grew;) {
        grew = false;
        for (const auto entity : world_.live_entities()) {
            const auto parent = parent_of(entity);
            if (!std::ranges::contains(members, entity) && parent.has_value() && std::ranges::contains(members, *parent)) {
                members.push_back(entity);
                grew = true;
            }
        }
    }
    return members;
}

void Machine::remove(const Command& command, std::size_t index, Touches& touches) {
    if (!world_.has(command.target, command.trait)) {
        return;
    }
    if (index_.trait_at(command.trait).state == nullptr) {
        take(command.target, command.trait, false, command.producer, index, touches);
    } else if (!is_final(command.target, command.trait)) {
        take(command.target, *variant_trait(command.target, command.trait), false, command.producer, index, touches);
    }
}

void Machine::set(const Command& command) {
    auto* record = world_.record(command.target, command.trait);
    if (record == nullptr) {
        return;
    }
    for (const auto& [field, value] : command.fields) {
        (*record)[field] = clamp_value(command.trait, field, *record, value);
    }
}

void Machine::commit_round(const SymbolId* phase, std::uint32_t round, const Occurrence* occurrence) {
    const auto commands = std::exchange(commands_, {});
    singles_            = commands.empty() ? std::vector<SingleRound>{} : single_rounds(commands);
    Touches touches;
    for (std::size_t index = 0; index < commands.size(); ++index) {
        apply(commands[index], index, touches);
    }
    if (phase != nullptr) {
        run_set(index_.keep_round(*phase, round + 1), occurrence);
    }
    std::vector<Change> changes;
    std::map<std::pair<std::size_t, std::uint64_t>, std::size_t> first_touch;
    for (const auto& touch : touches.all()) {
        const auto entity_rank = first_touch.try_emplace({touch.command, touch.entity}, first_touch.size()).first->second;
        const bool live    = world_.is_live(touch.entity);
        const bool carried = live && world_.has(touch.entity, touch.trait);
        const bool before  = touch.live_before && touch.carried_before;
        const auto& symbol = index_.trait_at(touch.trait).symbol;
        if (carried && !before) {
            changes.push_back(Change{
                .order      = {touch.command, entity_rank, 1, touch.trait},
                .occurrence = {.kind = OccurrenceKind::Added, .symbol = symbol, .recipient = touch.entity},
                .causes     = touch.adders});
        } else if (live && !carried && before) {
            changes.push_back(Change{.order      = {touch.command, entity_rank, 0, touch.trait},
                                     .occurrence = {.kind      = OccurrenceKind::Removed,
                                                    .symbol    = symbol,
                                                    .recipient = touch.entity,
                                                    .snapshot  = touch.snapshot},
                                     .causes     = touch.removers});
        }
    }
    std::ranges::stable_sort(changes, {}, &Change::order);
    for (auto& change : changes) {
        const auto kind = change.occurrence.kind == OccurrenceKind::Added ? HandlerTriggerKind::TraitAdded
                                                                          : HandlerTriggerKind::TraitRemoved;
        const auto consumers =
            index_.handlers_for(ResolvedHandlerTrigger{.kind = kind, .symbol = change.occurrence.symbol});
        if (!consumers.empty()) {
            split(std::move(change.occurrence), consumers, change.causes);
        }
    }
}

// ── Host API ────────────────────────────────────────────────────────────────

namespace {

constexpr std::string_view kFrameEvent = "std.core.frame";

std::optional<Value> given(const Fields& fields, std::string_view name) {
    const auto found = std::ranges::find(fields, name, &Fields::value_type::first);
    return found == fields.end() ? std::nullopt : std::optional(found->second);
}

SymbolId named(const ProgramIndex& index, SymbolKind kind, std::string_view name) {
    const auto symbol = index.find_named(kind, std::string(name));
    if (!symbol.has_value()) {
        throw std::invalid_argument("no single declaration named `" + std::string(name) + "`");
    }
    return *symbol;
}

TraitIndex trait_named(const ProgramIndex& index, std::string_view name) {
    const auto* trait = index.find_trait(std::string(name));
    if (trait == nullptr) {
        throw std::invalid_argument("no single trait named `" + std::string(name) + "`");
    }
    return trait->index;
}

}  // namespace

std::unique_ptr<Interpreter> Interpreter::load(const DecoratedProgram& program, ErrorReporter& errors) {
    auto interpreter = std::make_unique<Interpreter>(program);
    if (!check_fragment(interpreter->machine_->index(), errors)) {
        return nullptr;
    }
    return interpreter;
}

Interpreter::Interpreter(const DecoratedProgram& program)
    : machine_(std::make_unique<Machine>(program)) {}

Interpreter::~Interpreter() = default;

void Interpreter::start() {
    machine_->arrive();
    machine_->boundary(named(machine_->index(), SymbolKind::Event, "std.core.load"));
}

void Interpreter::stop() {
    machine_->boundary(named(machine_->index(), SymbolKind::Event, "std.core.unload"));
    machine_->discard_delayed();
}

void Interpreter::activate(std::string_view phase, const Fields& fields) {
    machine_->activate(named(machine_->index(), SymbolKind::Phase, phase), fields);
}

void Interpreter::frame(const Fields& root) {
    const auto dt = given(root, "dt").value_or(Value{0.0F}).as<float>();
    for (const auto* plan : phase_activation_order(machine_->index().program().execution_graph)) {
        if (!plan->runtime_root.has_value() || make_canonical_id(*plan->runtime_root) != kFrameEvent) {
            continue;
        }
        if (plan->every_seconds.has_value()) {
            run_periodic(*plan, dt);
            continue;
        }
        if (phase_activates(machine_->index().program().execution_graph, *plan)) {
            machine_->activate(plan->phase, bound_fields(*plan, root));
        } else {
            machine_->bind_phase(plan->phase, bound_fields(*plan, root));
        }
    }
    machine_->drain_host();
}

Fields Interpreter::bound_fields(const PhasePlan& plan, const Fields& root) const {
    Fields fields;
    for (const auto& field : plan.fields) {
        if (!field.source_binding.has_value()) {
            continue;
        }
        const auto& source = *field.source_binding;
        if (source.kind == PhaseFieldSource::Kind::RootEvent) {
            if (auto value = given(root, source.member)) {
                fields.emplace_back(field.name, std::move(*value));
            }
            continue;
        }
        const auto cadence = cadences_.find(make_canonical_id(source.source));
        if (source.member == "alpha" && cadence != cadences_.end()) {
            fields.emplace_back(field.name, Value{static_cast<float>(cadence->second.alpha)});
            continue;
        }
        fields.emplace_back(field.name, machine_->phase_field(source.source, source.member));
    }
    return fields;
}

void Interpreter::run_periodic(const PhasePlan& plan, float dt) {
    auto& cadence             = cadences_[make_canonical_id(plan.phase)];
    const auto interval       = *plan.every_seconds;
    const auto max_repetitions = plan.max_repetitions.has_value() ? static_cast<std::uint64_t>(*plan.max_repetitions)
                                                                  : std::numeric_limits<std::uint64_t>::max();
    const auto step = runtime::begin_cadence(cadence.accumulator, dt, rate_of(plan), interval, max_repetitions);
    Fields fields;
    for (const auto& field : plan.fields) {
        if (field.name == "dt") {
            fields.emplace_back("dt", Value{static_cast<float>(interval)});
        } else if (field.name == "delta") {
            fields.emplace_back("delta", Value{Duration{plan.every_units.value_or(0)}});
        }
    }
    for (std::uint64_t repetition = 0; repetition < step.repetitions; ++repetition) {
        machine_->activate(plan.phase, fields);
    }
    runtime::end_cadence(cadence.accumulator, cadence.alpha, step.due, interval);
}

double Interpreter::rate_of(const PhasePlan& plan) const {
    if (!plan.rate.has_value()) {
        return 1.0;
    }
    const auto owner = machine_->named_entity(plan.rate->entity);
    const auto trait = make_canonical_id(plan.rate->trait);
    if (!machine_->world().is_live(owner) || !has(owner, trait)) {
        return 0.0;
    }
    return runtime::clean_phase_rate(field(owner, trait, plan.rate->field).as<float>());
}

void Interpreter::post(std::string_view event, const Fields& fields, std::uint64_t recipient) {
    machine_->post(named(machine_->index(), SymbolKind::Event, event), fields, recipient);
}

void Interpreter::submit(const HostEdit& edit) {
    machine_->submit(edit);
}

void Interpreter::drain_host() {
    machine_->drain_host();
}

void Interpreter::set_button(std::string_view input, bool pressed, bool down, bool released) {
    const auto symbol = machine_->index().input(std::string(input));
    if (!symbol.has_value()) {
        throw std::invalid_argument("no single input named `" + std::string(input) + "`");
    }
    machine_->set_button(*symbol, ButtonState{.pressed = pressed, .down = down, .released = released});
}

void Interpreter::set_screen_size(Vector2 size) {
    machine_->set_screen_size(size);
}

void Interpreter::set_mouse_position(Vector2 position) {
    machine_->set_mouse_position(position);
}

std::uint64_t Interpreter::entity(std::string_view name) const {
    return machine_->named_entity(named(machine_->index(), SymbolKind::Entity, name));
}

std::vector<std::uint64_t> Interpreter::carriers(std::string_view trait) const {
    const auto index = trait_named(machine_->index(), trait);
    return machine_->world().live_entities() |
           std::views::filter([&](std::uint64_t entity) { return machine_->world().has(entity, index); }) |
           std::ranges::to<std::vector>();
}

bool Interpreter::has(std::uint64_t entity, std::string_view trait) const {
    return machine_->world().has(entity, trait_named(machine_->index(), trait));
}

Value Interpreter::field(std::uint64_t entity, std::string_view trait, std::string_view field) const {
    const auto index    = trait_named(machine_->index(), trait);
    const auto* record  = machine_->world().record(entity, index);
    const auto& names   = machine_->world().schemas().at(index).fields;
    const auto position = std::ranges::find(names, field);
    if (record == nullptr || position == names.end()) {
        throw std::invalid_argument("entity #" + std::to_string(entity) + " has no field " + std::string(trait) + "." +
                                    std::string(field));
    }
    return record->at(static_cast<std::size_t>(position - names.begin()));
}

Value Interpreter::field(std::string_view entity, std::string_view trait, std::string_view field) const {
    return this->field(this->entity(entity), trait, field);
}

std::size_t Interpreter::delayed(std::string_view clock) const {
    if (clock == kHostClock) {
        return machine_->delayed_count(kHostClock);
    }
    return machine_->delayed_count(make_canonical_id(named(machine_->index(), SymbolKind::Phase, clock)));
}

std::vector<EntityView> Interpreter::entities() const {
    const auto& world = machine_->world();
    std::vector<EntityView> views;
    for (const auto entity : world.live_entities()) {
        EntityView view{.rank = world.rank(entity), .identity = entity, .origin = world.origin(entity), .traits = {}};
        for (const auto trait : world.traits_of(entity)) {
            view.traits.push_back(world.schemas().at(trait).canonical);
        }
        views.push_back(std::move(view));
    }
    return views;
}

std::vector<RowView> Interpreter::rows(std::string_view relation) const {
    const auto* entry = machine_->index().find_relation(std::string(relation));
    if (entry == nullptr || !entry->index.has_value()) {
        throw std::invalid_argument("no stored or kept relation named `" + std::string(relation) + "`");
    }
    const auto& names = machine_->world().relations().at(*entry->index).fields;
    std::vector<RowView> views;
    for (const auto& row : machine_->world().rows(*entry->index)) {
        RowView view{.from = row.from, .to = row.to, .values = {}};
        for (std::size_t field = 0; field < names.size(); ++field) {
            view.values.emplace_back(names[field], row.values.at(field));
        }
        views.push_back(std::move(view));
    }
    return views;
}

std::uint64_t Interpreter::identity(std::uint64_t rank) const {
    return machine_->world().identity_of_rank(rank);
}

std::uint64_t Interpreter::rank(std::uint64_t identity) const {
    return machine_->world().rank(identity);
}

std::string Interpreter::dump(Consumers consumers) const {
    return machine_->world().dump() + machine_->delayed_text(consumers);
}

}  // namespace cactus::interp
