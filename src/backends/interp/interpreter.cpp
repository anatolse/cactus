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
    std::map<const EntityNode*, std::uint64_t> handles;
    for (const auto& entity : index_.entities()) {
        const auto issued = world_.issue();
        named_.emplace(make_canonical_id(entity.symbol), issued);
        nodes.push_back(entity.node);
        handles.emplace(entity.node, issued);
    }
    for (const auto* node : parent_first_order(nodes).order) {
        const auto issued = handles.at(node);
        auto building     = template_frame(nullptr, node->initializers);
        world_.make_live(issued);
        for (auto& [trait, record] : node_traits(building, node->traits, building, {})) {
            world_.put(issued, trait, std::move(record));
        }
        make_children(issued, spawn_nodes(building, node->children, building, {}), nullptr, 0, nullptr);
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
    post(event, {}, 0);
    auto requests = std::exchange(host_requests_, {});
    run_activation(kHostClock, {}, nullptr, {requests.back()});
    requests.pop_back();
    host_requests_ = std::move(requests);
}

void Machine::activate(const SymbolId& phase, const std::vector<std::pair<std::string, Value>>& fields) {
    const auto* plan = index_.phase(phase);
    if (plan == nullptr) {
        throw std::runtime_error("no phase " + make_canonical_id(phase));
    }
    const auto canonical = make_canonical_id(phase);
    const Occurrence occurrence{.kind    = OccurrenceKind::Phase,
                                .symbol  = phase,
                                .payload = payload_of(plan->fields, canonical, fields, nullptr)};
    phase_payloads_.insert_or_assign(canonical, occurrence.payload);
    const auto first = index_.handlers_for(ResolvedHandlerTrigger{.kind = HandlerTriggerKind::Phase, .symbol = phase});
    run_activation(canonical, first, &occurrence, {}, &phase);
}

void Machine::post(const SymbolId& event,
                   const std::vector<std::pair<std::string, Value>>& fields,
                   std::uint64_t recipient) {
    const auto* resolved = index_.event(event);
    if (resolved == nullptr) {
        throw std::runtime_error("no event " + make_canonical_id(event));
    }
    const auto* node = index_.event_node(event);
    host_requests_.push_back(QueueEntry{
        .occurrence = Occurrence{.kind      = OccurrenceKind::Event,
                                 .symbol    = event,
                                 .payload   = payload_of(resolved->fields,
                                                       resolved->canonical_id,
                                                       fields,
                                                       node == nullptr ? nullptr : &node->fields),
                                 .recipient = recipient},
        .consumers  = index_.handlers_for(ResolvedHandlerTrigger{.kind = HandlerTriggerKind::Event, .symbol = event})});
}

void Machine::drain_host() {
    auto pending  = std::exchange(delayed_[kHostClock], {});
    auto requests = std::exchange(host_requests_, {});
    for (auto& request : requests) {
        run_activation(kHostClock, {}, nullptr, {std::move(request)});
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
    for (const auto* handler : handlers) {
        run_pass(*handler, occurrence);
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
    const auto watched = [&](TraitIndex trait) { return index_.watched(trait); };
    switch (command.kind) {
        case CommandKind::Spawn:
            for (const auto& [trait, record] : command.traits) {
                if (watched(trait)) {
                    touches.at(world_, command.target, trait, index).adders.push_back(command.producer);
                }
            }
            world_.make_live(command.target);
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
            if (touches != nullptr && index_.watched(trait)) {
                touches->at(world_, issued, trait, index).adders.push_back(producer);
            }
        }
        world_.make_live(issued);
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

void Machine::add(const Command& command, std::size_t index, Touches& touches) {
    const auto* hierarchy = index_.find_trait("std.core.Parent");
    if (hierarchy != nullptr && command.trait == hierarchy->index) {
        const auto parent = command.traits.front().second.at(field_index(command.trait, "parent")).as<EntityValue>().issue;
        if (std::ranges::contains(subtree(command.target), parent)) {
            return;
        }
    }
    if (world_.is_live(command.target) && index_.watched(command.trait)) {
        touches.at(world_, command.target, command.trait, index).adders.push_back(command.producer);
    }
    world_.put(command.target, command.trait, command.traits.front().second);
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
    auto* touch   = index_.watched(command.trait) ? &touches.at(world_, command.target, command.trait, index) : nullptr;
    auto snapshot = world_.take(command.target, command.trait);
    if (touch != nullptr) {
        touch->removers.push_back(command.producer);
        touch->snapshot = std::move(snapshot);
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
        machine_->activate(plan->phase, bound_fields(*plan, root));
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

std::string Interpreter::dump(Consumers consumers) const {
    return machine_->world().dump() + machine_->delayed_text(consumers);
}

}  // namespace cactus::interp
