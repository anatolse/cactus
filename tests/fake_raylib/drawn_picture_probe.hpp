#pragma once

// Reads the DrawnPose and DrawnColor the last frame drew for an entity. Both are projected
// in render and last until the next render, so they hold the last frame's picture.
// Include after the generated translation unit.

#include <entt/entt.hpp>

#include <optional>

namespace cactus_headless_test {

template <typename Pose, typename Paint>
class DrawnPictureProbe {
public:
    explicit DrawnPictureProbe(const entt::registry& registry) : registry_(registry) {}

    [[nodiscard]] std::optional<Pose> pose(entt::entity entity) const {
        return read<Pose>(entity);
    }

    [[nodiscard]] std::optional<Paint> paint(entt::entity entity) const {
        return read<Paint>(entity);
    }

private:
    template <typename T>
    [[nodiscard]] std::optional<T> read(entt::entity entity) const {
        if (!registry_.valid(entity)) {
            return std::nullopt;
        }
        const auto* value = registry_.try_get<T>(entity);
        return value == nullptr ? std::nullopt : std::optional<T>{*value};
    }

    const entt::registry& registry_;
};

}  // namespace cactus_headless_test
