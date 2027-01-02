// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#ifndef CACTUS_HEADLESS_GENERATED_CPP
#error "CACTUS_HEADLESS_GENERATED_CPP must name the generated translation unit"
#endif

#define CACTUS_GENERATED_NO_MAIN
#include CACTUS_HEADLESS_GENERATED_CPP

#include "fake_raylib/fake_raylib.hpp"
#include "fake_raylib/headless_frame_driver.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

namespace ui   = cactus_gen::stdlib::ui;
namespace core = cactus_gen::stdlib::core;
namespace rt   = cactus::runtime::entt_backend;

constexpr Vector2 kWindow{640.0F, 360.0F};
constexpr float kTolerance = 0.001F;

// -- The layout as plain recursive functions, without the language or its walks.

Vector2 largest(Vector2 left, Vector2 right) {
    return {std::max(left.x, right.x), std::max(left.y, right.y)};
}
Vector2 positive(Vector2 value) {
    return largest(value, {0.0F, 0.0F});
}

struct Cell {
    int column = 0;
    int row    = 0;
    int wide   = 1;
    int tall   = 1;
};

class Model {
public:
    explicit Model(const entt::registry& registry) : registry_(registry) {
        std::vector<entt::entity> roots;
        for (const auto node : rt::creation_ordered(registry, registry.view<const ui::Node>())) {
            const auto* up = registry.try_get<core::Parent>(node);
            if (up != nullptr && registry.valid(up->parent) && registry.all_of<ui::Node>(up->parent)) {
                children_[up->parent].push_back(node);
            } else {
                roots.push_back(node);
            }
        }
        for (const auto root : roots) {
            measure(root);
        }
        const ui::ComputedLayout window{.position = {0.0F, 0.0F},
                                        .size     = kWindow,
                                        .effective_visible = true,
                                        .effective_enabled = true,
                                        .effective_opacity = 1.0F,
                                        .clip_min = {0.0F, 0.0F},
                                        .clip_max = kWindow};
        for (const auto root : roots) {
            arrange(root, window, {0.0F, 0.0F}, kWindow);
        }
        int order = 0;
        paint(roots, order);
    }

    std::map<entt::entity, Vector2> sizes;
    std::map<entt::entity, ui::ComputedLayout> layouts;

private:
    [[nodiscard]] const std::vector<entt::entity>& children_of(entt::entity node) {
        return children_[node];
    }

    [[nodiscard]] std::vector<Cell> cells(const ui::Container::Grid& grid, entt::entity node) {
        const int columns = std::max(grid.columns, 1);
        std::vector<Cell> result;
        for (const auto child : children_of(node)) {
            const int index = static_cast<int>(result.size());
            Cell cell{.column = index % columns, .row = index / columns};
            if (const auto* item = registry_.try_get<ui::GridItem>(child)) {
                cell = {.column = item->column >= 0 ? item->column : cell.column,
                        .row    = item->row >= 0 ? item->row : cell.row,
                        .wide   = std::max(item->column_span, 1),
                        .tall   = std::max(item->row_span, 1)};
            }
            result.push_back(cell);
        }
        return result;
    }

    [[nodiscard]] Vector2 cell_size(const ui::Container::Grid& grid, entt::entity node) {
        const auto gap   = positive(grid.gap);
        auto size        = positive(grid.cell_size);
        std::size_t item = 0;
        for (const auto& cell : cells(grid, node)) {
            const auto need = sizes.at(children_of(node)[item++]);
            size            = largest(size,
                           {(need.x - gap.x * static_cast<float>(cell.wide - 1)) / static_cast<float>(cell.wide),
                                       (need.y - gap.y * static_cast<float>(cell.tall - 1)) / static_cast<float>(cell.tall)});
        }
        return size;
    }

    static Vector2 spanned(Vector2 cell, Vector2 gap, int wide, int tall) {
        return {cell.x * static_cast<float>(wide) + gap.x * static_cast<float>(std::max(wide - 1, 0)),
                cell.y * static_cast<float>(tall) + gap.y * static_cast<float>(std::max(tall - 1, 0))};
    }

    [[nodiscard]] Vector2 content_of(entt::entity node) const {
        Vector2 size{0.0F, 0.0F};
        if (const auto* text = registry_.try_get<ui::Text>(node)) {
            size = positive(rt::ui_text_size(text->value, std::max(text->font_size, 1)));
        }
        if (const auto* button = registry_.try_get<ui::Button>(node)) {
            size = largest(size, rt::ui_text_size(button->label, 16) + positive(button->padding) * 2.0F);
        }
        return size;
    }

    void measure(entt::entity node) {
        Vector2 widest{0.0F, 0.0F};
        Vector2 total{0.0F, 0.0F};
        for (const auto child : children_of(node)) {
            measure(child);
            widest = largest(widest, sizes.at(child));
            total  = total + sizes.at(child);
        }
        Vector2 size{};
        if (const auto* stack = registry_.try_get<ui::Container::Stack>(node)) {
            const auto count = static_cast<float>(children_of(node).size());
            const float gaps = std::max(stack->gap, 0.0F) * std::max(count - 1.0F, 0.0F);
            size = (stack->axis == ui::Axis::Horizontal ? Vector2{total.x + gaps, widest.y}
                                                        : Vector2{widest.x, total.y + gaps}) +
                   positive(stack->padding) * 2.0F;
        } else if (const auto* grid = registry_.try_get<ui::Container::Grid>(node)) {
            int columns = std::max(grid->columns, 1);
            int rows    = 0;
            for (const auto& cell : cells(*grid, node)) {
                columns = std::max(columns, cell.column + cell.wide);
                rows    = std::max(rows, cell.row + cell.tall);
            }
            size = spanned(cell_size(*grid, node), positive(grid->gap), columns, rows) + positive(grid->padding) * 2.0F;
        } else {
            const auto* overlay = registry_.try_get<ui::Container::Overlay>(node);
            size = largest(content_of(node),
                           widest + positive(overlay != nullptr ? overlay->padding : Vector2{0.0F, 0.0F}) * 2.0F);
        }
        const auto* preferred = registry_.try_get<ui::PreferredSize>(node);
        sizes[node] = largest(positive(size), preferred != nullptr ? preferred->min_size : Vector2{0.0F, 0.0F});
    }

    static std::pair<float, float> anchored(float start, float room, float desired, std::pair<float, float> anchor,
                                            float pivot, float offset, std::pair<float, float> margin) {
        const float low  = std::max(margin.first, 0.0F);
        const float high = std::max(margin.second, 0.0F);
        const auto unit  = [](float value) { return std::clamp(value, 0.0F, 1.0F); };
        const float from = start + room * unit(anchor.first) + offset + low;
        if (anchor.first == anchor.second) {
            return {from - desired * unit(pivot) - high, desired};
        }
        return {from, std::max(room * (unit(anchor.second) - unit(anchor.first)) - low - high, 0.0F)};
    }

    void arrange(entt::entity node, const ui::ComputedLayout& outer, Vector2 position, Vector2 size) {
        const auto& own = registry_.get<ui::Node>(node);
        size            = positive(size);
        if (const auto* anchors = registry_.try_get<ui::Anchors>(node)) {
            const auto desired = sizes.at(node);
            const auto [x, width] =
                anchored(position.x, size.x, desired.x, {anchors->min.x, anchors->max.x}, anchors->pivot.x,
                         anchors->offset.x, {anchors->margin_min.x, anchors->margin_max.x});
            const auto [y, height] =
                anchored(position.y, size.y, desired.y, {anchors->min.y, anchors->max.y}, anchors->pivot.y,
                         anchors->offset.y, {anchors->margin_min.y, anchors->margin_max.y});
            position = {x, y};
            size     = {width, height};
        }
        const auto* visual = registry_.try_get<ui::Visual>(node);
        ui::ComputedLayout layout{.position          = position,
                                  .size              = size,
                                  .effective_visible = outer.effective_visible && own.visible,
                                  .effective_enabled = outer.effective_enabled && own.enabled,
                                  .effective_opacity =
                                      outer.effective_opacity * (visual != nullptr ? visual->opacity : 1.0F),
                                  .clip_min = outer.clip_min,
                                  .clip_max = outer.clip_max};
        if (own.clip_children) {
            const auto end  = position + size;
            layout.clip_min = largest(outer.clip_min, position);
            layout.clip_max = largest(layout.clip_min,
                                      {std::min(outer.clip_max.x, end.x), std::min(outer.clip_max.y, end.y)});
        }
        layouts[node] = layout;
        arrange_children(node, layout);
    }

    void arrange_children(entt::entity node, const ui::ComputedLayout& layout) {
        const auto inside = [&](Vector2 padding) {
            return std::pair{layout.position + positive(padding), positive(layout.size - positive(padding) * 2.0F)};
        };
        const auto& children = children_of(node);
        if (const auto* stack = registry_.try_get<ui::Container::Stack>(node)) {
            const auto [origin, room] = inside(stack->padding);
            const bool across         = stack->axis == ui::Axis::Horizontal;
            float cursor              = 0.0F;
            for (const auto child : children) {
                auto slot           = sizes.at(child);
                float& cross        = across ? slot.y : slot.x;
                const float free    = across ? room.y : room.x;
                cross               = stack->align == ui::Align::Stretch ? free : cross;
                const float aligned = stack->align == ui::Align::Center ? (free - cross) / 2.0F
                                      : stack->align == ui::Align::End  ? free - cross
                                                                        : 0.0F;
                arrange(child, layout, origin + (across ? Vector2{cursor, aligned} : Vector2{aligned, cursor}), slot);
                cursor += (across ? slot.x : slot.y) + std::max(stack->gap, 0.0F);
            }
            return;
        }
        if (const auto* grid = registry_.try_get<ui::Container::Grid>(node)) {
            const auto gap    = positive(grid->gap);
            const auto size   = cell_size(*grid, node);
            const auto origin = inside(grid->padding).first;
            const auto placed = cells(*grid, node);
            for (std::size_t item = 0; item < children.size(); ++item) {
                const auto& cell = placed[item];
                arrange(children[item], layout,
                        origin + Vector2{static_cast<float>(cell.column) * (size.x + gap.x),
                                         static_cast<float>(cell.row) * (size.y + gap.y)},
                        spanned(size, gap, cell.wide, cell.tall));
            }
            return;
        }
        const auto* overlay       = registry_.try_get<ui::Container::Overlay>(node);
        const auto [origin, room] = inside(overlay != nullptr ? overlay->padding : Vector2{0.0F, 0.0F});
        for (const auto child : children) {
            arrange(child, layout, origin, room);
        }
    }

    // Roots paint by age; `z_index` sorts only the children of one parent.
    void paint(const std::vector<entt::entity>& nodes, int& order) {
        for (const auto node : nodes) {
            layouts.at(node).draw_order = order++;
            auto children               = children_of(node);
            std::ranges::stable_sort(children, {}, [&](entt::entity child) { return registry_.get<ui::Node>(child).z_index; });
            paint(children, order);
        }
    }

    const entt::registry& registry_;
    std::map<entt::entity, std::vector<entt::entity>> children_;
};

// -- Random worlds.

enum class Parents { Older, Any };

class RandomWorld {
public:
    RandomWorld(unsigned seed, Parents parents) : random_(seed), parents_(parents) {
        cactus_raylib_fake::reset();
        cactus_raylib_fake::set_window_ready(true);
        cactus_raylib_fake::set_screen_size(static_cast<int>(kWindow.x), static_cast<int>(kWindow.y));
        cactus_headless_test::init_and_load(registry);
        const int count = 2 + below(40);
        for (int made = 0; made < count; ++made) {
            make();
        }
    }

    entt::registry registry;

    void edit() {
        for (int edits = 0; edits < 4; ++edits) {
            const auto index = static_cast<std::size_t>(below(static_cast<int>(made_.size())));
            const auto node  = made_[index];
            if (!registry.valid(node)) {
                continue;
            }
            switch (below(5)) {
                case 0:
                    hang(index);
                    break;
                case 1:
                    registry.remove<core::Parent>(node);
                    break;
                case 2:
                    dress(node);
                    break;
                case 3:
                    registry.destroy(node);  // its children keep a destroyed parent
                    break;
                default:
                    make();
                    break;
            }
        }
    }

private:
    int below(int limit) {
        return static_cast<int>(random_() % static_cast<unsigned>(limit));
    }
    bool one_in(int count) {
        return below(count) == 0;
    }
    float between(int low, int high) {
        return static_cast<float>(low + below(high - low)) + 0.1F * static_cast<float>(below(10));
    }
    Vector2 vector(int low, int high) {
        const float x = between(low, high);
        return {x, between(low, high)};
    }

    void make() {
        const auto entity = registry.create();
        registry.emplace<rt::CreationOrdinal>(entity, rt::CreationOrdinal{.value = rt::generated_next_creation_ordinal()});
        if (!one_in(9)) {
            registry.emplace<ui::Node>(entity);
            dress(entity);
        }
        made_.push_back(entity);
        if (!one_in(8)) {
            hang(made_.size() - 1);
        }
    }

    [[nodiscard]] bool under(entt::entity node, entt::entity top) const {
        while (registry.valid(node)) {
            if (node == top) {
                return true;
            }
            const auto* up = registry.try_get<core::Parent>(node);
            node           = up != nullptr ? up->parent : entt::null;
        }
        return false;
    }

    void hang(std::size_t index) {
        const auto choices = parents_ == Parents::Older ? index : made_.size();
        if (choices == 0) {
            return;
        }
        const auto parent = made_[static_cast<std::size_t>(below(static_cast<int>(choices)))];
        if (registry.valid(parent) && !under(parent, made_[index])) {
            registry.emplace_or_replace<core::Parent>(made_[index], core::Parent{.parent = parent});
        }
    }

    template <typename Trait, typename Make>
    void sometimes(entt::entity node, int rarity, const Make& make) {
        registry.remove<Trait>(node);
        if (one_in(rarity)) {
            registry.emplace<Trait>(node, make());
        }
    }

    void dress(entt::entity entity) {
        if (!registry.all_of<ui::Node>(entity)) {
            return;
        }
        registry.patch<ui::Node>(entity, [&](auto& node) {
            node.visible       = !one_in(6);
            node.enabled       = !one_in(6);
            node.clip_children = one_in(4);
            node.z_index       = below(3) - 1;
        });
        switch (below(5)) {
            case 0:
                rt::enter_state<ui::Container, 0, ui::Container::Stack>(
                    registry, entity,
                    {.axis    = static_cast<ui::Axis>(below(2)),
                     .gap     = between(-3, 6),
                     .align   = static_cast<ui::Align>(below(4)),
                     .padding = vector(-2, 6)});
                break;
            case 1:
                rt::enter_state<ui::Container, 1, ui::Container::Grid>(
                    registry, entity,
                    {.columns = below(5) - 1, .cell_size = vector(-5, 9), .gap = vector(-3, 6), .padding = vector(-2, 6)});
                break;
            case 2:
                rt::enter_state<ui::Container, 2, ui::Container::Overlay>(registry, entity, {.padding = vector(-2, 6)});
                break;
            default:
                break;
        }
        sometimes<ui::PreferredSize>(entity, 2, [&] { return ui::PreferredSize{.min_size = vector(-5, 40)}; });
        sometimes<ui::GridItem>(entity, 4, [&] {
            return ui::GridItem{
                .column = below(5) - 1, .row = below(5) - 1, .column_span = below(4), .row_span = below(4)};
        });
        sometimes<ui::Anchors>(entity, 4, [&] {
            return ui::Anchors{.min        = {0.25F * static_cast<float>(below(5)), 0.25F * static_cast<float>(below(5))},
                               .max        = {one_in(2) ? 1.0F : 0.5F, one_in(2) ? 1.0F : 0.5F},
                               .pivot      = {0.5F * static_cast<float>(below(3)), 0.5F * static_cast<float>(below(3))},
                               .offset     = vector(-9, 9),
                               .margin_min = vector(-2, 9),
                               .margin_max = vector(-2, 9)};
        });
        sometimes<ui::Visual>(entity, 3, [&] {
            return ui::Visual{.scale = {1.0F, 1.0F}, .opacity = 0.1F * static_cast<float>(below(11))};
        });
        sometimes<ui::Text>(entity, 5, [&] {
            return ui::Text{.value = std::string(static_cast<std::size_t>(below(9)), 'x'), .font_size = below(30) - 2};
        });
        sometimes<ui::Button>(entity, 6, [&] {
            return ui::Button{.label = std::string(static_cast<std::size_t>(below(9)), 'y')};
        });
    }

    std::mt19937 random_;
    Parents parents_;
    std::vector<entt::entity> made_;
};

bool near(Vector2 left, Vector2 right) {
    return std::abs(left.x - right.x) <= kTolerance && std::abs(left.y - right.y) <= kTolerance;
}

bool same(const ui::ComputedLayout& left, const ui::ComputedLayout& right) {
    return near(left.position, right.position) && near(left.size, right.size) &&
           near(left.clip_min, right.clip_min) && near(left.clip_max, right.clip_max) &&
           std::abs(left.effective_opacity - right.effective_opacity) <= kTolerance &&
           std::tuple{left.effective_visible, left.effective_enabled, left.draw_order} ==
               std::tuple{right.effective_visible, right.effective_enabled, right.draw_order};
}

// The nodes whose layout differs from the model's.
std::size_t differences(entt::registry& registry) {
    const Model model(registry);
    std::size_t different = registry.view<ui::Node>().size() == model.layouts.size() ? 0 : 1;
    for (const auto& [node, layout] : model.layouts) {
        const auto* desired = registry.try_get<ui::DesiredSize>(node);
        const auto* found   = registry.try_get<ui::ComputedLayout>(node);
        const bool equal    = desired != nullptr && found != nullptr && near(desired->size, model.sizes.at(node)) &&
                           same(*found, layout);
        different += equal ? 0 : 1;
    }
    return different;
}

}  // namespace

TEST_CASE("Standard UI lays out random trees like the plain model", "[runtime][stdlib][ui][layout]") {
    for (const auto parents : {Parents::Older, Parents::Any}) {
        rt::set_hierarchy_strategy_override(parents == Parents::Any ? std::optional{rt::HierarchyStrategy::DepthOrder}
                                                                    : std::nullopt);
        for (unsigned seed = 0; seed < 150; ++seed) {
            RandomWorld world(seed, parents);
            for (int frame = 0; frame < 5; ++frame) {
                cactus_headless_test::drive_frame(world.registry);
                INFO("seed " << seed << ", frame " << frame << ", any parent " << (parents == Parents::Any));
                REQUIRE(differences(world.registry) == 0);
                world.edit();
            }
        }
    }
    rt::set_hierarchy_strategy_override(std::nullopt);
}
// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison)
