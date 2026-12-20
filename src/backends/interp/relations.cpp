#include "backends/interp/evaluator.hpp"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <limits>
#include <map>
#include <ranges>
#include <set>
#include <tuple>

namespace cactus::interp {

namespace {

constexpr std::int64_t kRouteCap = std::numeric_limits<std::int32_t>::max();

using Links = std::map<std::uint64_t, std::vector<std::pair<std::uint64_t, std::int64_t>>>;

// The source rows as links from each `from`, in row position order, with their costs.
Links links_of(const std::vector<RelationRow>& rows, std::optional<std::size_t> cost_field) {
    Links links;
    for (const auto& row : rows) {
        const std::int64_t cost = cost_field.has_value() ? std::max(row.values.at(*cost_field).as<int>(), 0) : 0;
        links[row.from].emplace_back(row.to, cost);
    }
    return links;
}

void sort_by_rank(std::vector<std::uint64_t>& ids, const World& world) {
    std::ranges::sort(ids, {}, [&](std::uint64_t id) { return world.rank(id); });
}

std::vector<RelationRow> closure_rows(const std::vector<std::uint64_t>& nodes, const Links& links, const World& world) {
    std::vector<RelationRow> rows;
    for (const auto source : nodes) {
        std::set<std::uint64_t> reached{source};
        std::deque<std::uint64_t> frontier{source};
        while (!frontier.empty()) {
            const auto at = frontier.front();
            frontier.pop_front();
            const auto out = links.find(at);
            if (out == links.end()) {
                continue;
            }
            for (const auto next : out->second | std::views::keys) {
                if (reached.insert(next).second) {
                    frontier.push_back(next);
                }
            }
        }
        auto targets = reached | std::ranges::to<std::vector>();
        sort_by_rank(targets, world);
        for (const auto target : targets) {
            rows.push_back(RelationRow{.from = source, .to = target, .values = {}});
        }
    }
    return rows;
}

// Least-cost labels `(distance, creation rank of the first step)`, compared lexicographically.
// Fields in declaration order: `next`, then `distance`.
std::vector<RelationRow> shortest_rows(const std::vector<std::uint64_t>& nodes, const Links& links, const World& world) {
    using Label = std::tuple<std::int64_t, std::uint64_t, std::uint64_t>;  // distance, rank of next, next
    std::vector<RelationRow> rows;
    for (const auto source : nodes) {
        std::map<std::uint64_t, Label> best;
        std::set<std::pair<Label, std::uint64_t>> open;
        const auto relax = [&](std::uint64_t node, const Label& label) {
            const auto found = best.find(node);
            if (found != best.end() && found->second <= label) {
                return;
            }
            if (found != best.end()) {
                open.erase({found->second, node});
            }
            best.insert_or_assign(node, label);
            open.emplace(label, node);
        };
        if (const auto out = links.find(source); out != links.end()) {
            for (const auto& [next, cost] : out->second) {
                relax(next, Label{cost, world.rank(next), next});
            }
        }
        std::set<std::uint64_t> done;
        while (!open.empty()) {
            const auto [label, node] = *open.begin();
            open.erase(open.begin());
            done.insert(node);
            const auto out = links.find(node);
            if (out == links.end()) {
                continue;
            }
            for (const auto& [next, cost] : out->second) {
                if (!done.contains(next)) {
                    relax(next, Label{std::get<0>(label) + cost, std::get<1>(label), std::get<2>(label)});
                }
            }
        }
        auto targets = best | std::views::keys | std::ranges::to<std::vector>();
        sort_by_rank(targets, world);
        for (const auto target : targets) {
            const auto& [distance, rank, next] = best.at(target);
            if (target == source || distance > kRouteCap) {
                continue;
            }
            rows.push_back(RelationRow{.from   = source,
                                       .to     = target,
                                       .values = {Value{EntityValue{.issue = next}}, Value{static_cast<int>(distance)}}});
        }
    }
    return rows;
}

std::vector<RelationRow> component_rows(const std::vector<std::uint64_t>& nodes, const Links& links, const World& world) {
    std::map<std::uint64_t, std::uint64_t> parent;
    for (const auto node : nodes) {
        parent.emplace(node, node);
    }
    const auto find = [&](std::uint64_t node) {
        while (parent.at(node) != node) {
            node = parent.at(node);
        }
        return node;
    };
    for (const auto& [from, out] : links) {
        for (const auto to : out | std::views::keys) {
            const auto a = find(from);
            const auto b = find(to);
            const auto [older, younger] = world.rank(a) < world.rank(b) ? std::pair{a, b} : std::pair{b, a};
            parent.at(younger) = older;
        }
    }
    std::vector<RelationRow> rows;
    for (const auto node : nodes) {
        rows.push_back(RelationRow{.from = node, .to = find(node), .values = {}});
    }
    return rows;
}

}  // namespace

const std::vector<RelationRow>& Machine::rows_of(const RelationEntry& relation) {
    if (relation.index.has_value()) {
        return world_.rows(*relation.index);
    }
    if (const auto found = derived_.find(&relation); found != derived_.end()) {
        return found->second;
    }
    auto rows = derive(relation);
    return derived_.insert_or_assign(&relation, std::move(rows)).first->second;
}

std::vector<RelationRow> Machine::derive(const RelationEntry& relation) {
    const auto& derivation = *relation.resolved->derivation;
    const auto& source     = *index_.relation(derivation.source);
    const auto end_trait   = index_.trait(relation.resolved->from.trait)->index;
    const auto nodes       = world_.live_entities() |
                       std::views::filter([&](std::uint64_t id) { return world_.has(id, end_trait); }) |
                       std::ranges::to<std::vector>();
    std::optional<std::size_t> cost_field;
    if (derivation.cost_field.has_value()) {
        const auto* field = source.resolved->find_field(*derivation.cost_field);
        cost_field        = static_cast<std::size_t>(field - source.resolved->fields.data());
    }
    const auto links = links_of(rows_of(source), cost_field);
    switch (derivation.kind) {
        case DerivationKind::Closure:
            return closure_rows(nodes, links, world_);
        case DerivationKind::Shortest:
            return shortest_rows(nodes, links, world_);
        case DerivationKind::Components:
            return component_rows(nodes, links, world_);
    }
    std::unreachable();
}

Value Machine::row_value(const RelationEntry& relation, const RelationRow& row) const {
    std::vector<std::pair<std::string, Value>> fields{{"from", Value{EntityValue{.issue = row.from}}},
                                                      {"to", Value{EntityValue{.issue = row.to}}}};
    for (std::size_t field = 0; field < relation.resolved->fields.size(); ++field) {
        fields.emplace_back(relation.resolved->fields[field].name, row.values.at(field));
    }
    return make_struct(relation.resolved->canonical_id, std::move(fields));
}

bool Machine::related(const RelationEntry& relation, std::optional<std::uint64_t> from, std::optional<std::uint64_t> to) {
    return std::ranges::any_of(rows_of(relation), [&](const RelationRow& row) {
        return (!from.has_value() || row.from == *from) && (!to.has_value() || row.to == *to);
    });
}

}  // namespace cactus::interp
