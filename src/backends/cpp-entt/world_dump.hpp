#pragma once

// Test only: the world as the canonical text dump of the reference interpreter.

#include "backends/cpp-entt/creation_order.hpp"
#include "common/cactus_runtime.hpp"
#include "common/value_text.hpp"

#include <entt/entt.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

namespace cactus::runtime::entt_backend {

// The creation rank of every entity a registry made, from 1, kept after the entity is destroyed.
class EntityRanks {
public:
    explicit EntityRanks(entt::registry& registry) : registry_(&registry) {
        registry.on_construct<CreationOrdinal>().connect<&EntityRanks::record>(*this);
    }
    ~EntityRanks() {
        registry_->on_construct<CreationOrdinal>().disconnect<&EntityRanks::record>(*this);
    }
    EntityRanks(const EntityRanks&)            = delete;
    EntityRanks& operator=(const EntityRanks&) = delete;
    EntityRanks(EntityRanks&&)                 = delete;
    EntityRanks& operator=(EntityRanks&&)      = delete;

    // 0 for the null handle and for a handle this registry never made.
    [[nodiscard]] std::uint64_t rank(entt::entity entity) const {
        const auto found = ordinals_.find(entity);
        if (found == ordinals_.end()) {
            return 0;
        }
        return static_cast<std::uint64_t>(std::distance(issued_.begin(), issued_.find(found->second))) + 1;
    }

    // The handle made with this rank, kept once destroyed so that it stays stale; null for a rank never given.
    [[nodiscard]] entt::entity entity(std::uint64_t rank) const {
        if (rank == 0 || rank > issued_.size()) {
            return entt::null;
        }
        return entities_.at(*std::next(issued_.begin(), static_cast<std::ptrdiff_t>(rank - 1)));
    }

private:
    void record(entt::registry& registry, entt::entity entity) {
        const auto ordinal = registry.get<CreationOrdinal>(entity).value;
        ordinals_.insert_or_assign(entity, ordinal);
        issued_.insert(ordinal);
        entities_.insert_or_assign(ordinal, entity);
    }

    entt::registry* registry_;
    std::map<entt::entity, std::uint64_t> ordinals_;
    std::set<std::uint64_t> issued_;
    std::map<std::uint64_t, entt::entity> entities_;  // by ordinal
};

struct DumpContext {
    const entt::registry* registry;
    const EntityRanks* ranks;
    std::span<const std::string_view> asset_names{};  // by handle number; the empty handle 0 is ""
};

inline std::string dump_text(const DumpContext& /*context*/, std::monostate /*value*/) {
    return "void";
}
inline std::string dump_text(const DumpContext& /*context*/, bool value) {
    return value ? "true" : "false";
}
inline std::string dump_text(const DumpContext& /*context*/, float value) {
    return value_text::exact_float(value);
}
inline std::string dump_text(const DumpContext& /*context*/, const Vector2& value) {
    return value_text::floats("vec2", {value.x, value.y});
}
inline std::string dump_text(const DumpContext& /*context*/, const Vector3& value) {
    return value_text::floats("vec3", {value.x, value.y, value.z});
}
inline std::string dump_text(const DumpContext& /*context*/, const Vector4& value) {
    return value_text::floats("quat", {value.x, value.y, value.z, value.w});
}
inline std::string dump_text(const DumpContext& /*context*/, const CactusColor& value) {
    return value_text::floats("color", {value.r, value.g, value.b, value.a});
}
inline std::string dump_text(const DumpContext& /*context*/, Duration value) {
    return value_text::duration(value);
}
inline std::string dump_text(const DumpContext& /*context*/, const std::string& value) {
    return value_text::quoted(value);
}
inline std::string dump_text(const DumpContext& context, entt::entity value) {
    return value_text::identity(context.ranks->rank(value), context.registry->valid(value));
}

template <typename T>
    requires(std::is_integral_v<T> && !std::is_same_v<T, bool>)
std::string dump_text(const DumpContext& /*context*/, T value) {
    return std::to_string(value);
}

// An enum the program did not declare, such as an input id: its number.
template <typename T>
    requires std::is_enum_v<T>
std::string dump_text(const DumpContext& /*context*/, T value) {
    return std::to_string(static_cast<std::underlying_type_t<T>>(value));
}

template <typename T, typename Text>
std::string dump_list(const std::vector<T>& values, const Text& text_of) {
    std::string text = "[";
    for (const auto& value : values) {
        text += (text.size() == 1 ? "" : ", ") + text_of(value);
    }
    return text + "]";
}

template <typename T>
std::string dump_text(const DumpContext& context, const std::vector<T>& values) {
    return dump_list(values, [&](const auto& value) { return dump_text(context, value); });
}

// A value with no dump form, such as a cell column, shows as such instead of failing the build.
template <typename T>
    requires(std::is_class_v<T>)
std::string dump_text(const DumpContext& /*context*/, const T& /*value*/) {
    return "?";
}

// An asset handle, or a list of them: the declarations' names, as numbers depend on declaration order.
inline std::string dump_assets(const DumpContext& context, AssetHandle handle) {
    return handle < context.asset_names.size() ? value_text::asset(context.asset_names[handle]) : "?";
}
inline std::string dump_assets(const DumpContext& context, const std::vector<AssetHandle>& handles) {
    return dump_list(handles, [&](AssetHandle handle) { return dump_assets(context, handle); });
}

// The world walk's text sink: one line per entity, per fieldless trait, per relation row
// and per field.
class WorldDumpText {
public:
    explicit WorldDumpText(DumpContext context) : context_(context) {}

    void entity(entt::entity entity) {
        rank_ = value_text::identity(context_.ranks->rank(entity), true);
        text_ += rank_ + "\n";
    }
    void trait(std::size_t /*index*/, std::string_view canonical, std::size_t field_count) {
        owner_ = rank_ + " " + std::string(canonical);
        if (field_count == 0) {
            text_ += owner_ + "\n";
        }
    }
    void state(std::size_t variant) {
        text_ += owner_ + " state " + std::to_string(variant) + "\n";
    }
    template <typename T>
    void field(std::string_view name, const T& value) {
        text_ += owner_ + "." + std::string(name) + " = " + dump_text(context_, value) + "\n";
    }
    template <typename T>
    void assets(std::string_view name, const T& value) {
        text_ += owner_ + "." + std::string(name) + " = " + dump_assets(context_, value) + "\n";
    }
    void relation(std::size_t /*index*/, std::string_view canonical, std::size_t /*field_count*/) {
        relation_ = canonical;
    }
    void row(entt::entity from, entt::entity to) {
        owner_ = relation_ + "(" + dump_text(context_, from) + ", " + dump_text(context_, to) + ")";
        text_ += owner_ + "\n";
    }
    template <typename Occurrence>
    void delayed(std::string_view clock, const Occurrence& occurrence, std::optional<entt::entity> target) {
        text_ += "delayed " + std::string(clock) + ": " +
                 std::visit([this](const auto& alternative) { return dump_text(context_, alternative); }, occurrence);
        if (target.has_value()) {
            text_ += " -> " + dump_text(context_, *target);
        }
        text_ += "\n";
    }

    [[nodiscard]] const DumpContext& context() const {
        return context_;
    }
    [[nodiscard]] std::string text() && {
        return std::move(text_);
    }

private:
    DumpContext context_;
    std::string rank_;
    std::string relation_;
    std::string owner_;  // what a field line belongs to: `#rank trait` or `relation(#from, #to)`
    std::string text_;
};

}  // namespace cactus::runtime::entt_backend
