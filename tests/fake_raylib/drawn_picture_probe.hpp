#pragma once

// Keeps the last frame's DrawnPose and DrawnColor of each entity. Both are projected,
// so the frame removes them when it ends; the probe copies each one as it goes.
// Include after the generated translation unit.

#include <entt/entt.hpp>

#include <optional>
#include <unordered_map>

namespace cactus_headless_test {

template <typename Pose, typename Paint>
class DrawnPictureProbe {
public:
    explicit DrawnPictureProbe(entt::registry& registry) : registry_(registry) {
        registry_.on_destroy<Pose>().template connect<&DrawnPictureProbe::keep_pose>(*this);
        registry_.on_destroy<Paint>().template connect<&DrawnPictureProbe::keep_paint>(*this);
    }

    DrawnPictureProbe(const DrawnPictureProbe&)            = delete;
    DrawnPictureProbe& operator=(const DrawnPictureProbe&) = delete;
    DrawnPictureProbe(DrawnPictureProbe&&)                 = delete;
    DrawnPictureProbe& operator=(DrawnPictureProbe&&)      = delete;

    ~DrawnPictureProbe() {
        registry_.on_destroy<Pose>().template disconnect<&DrawnPictureProbe::keep_pose>(*this);
        registry_.on_destroy<Paint>().template disconnect<&DrawnPictureProbe::keep_paint>(*this);
    }

    [[nodiscard]] std::optional<Pose> pose(entt::entity entity) const {
        const auto found = poses_.find(entity);
        return found == poses_.end() ? std::nullopt : std::optional<Pose>{found->second};
    }

    [[nodiscard]] std::optional<Paint> paint(entt::entity entity) const {
        const auto found = paints_.find(entity);
        return found == paints_.end() ? std::nullopt : std::optional<Paint>{found->second};
    }

private:
    void keep_pose(entt::registry& registry, entt::entity entity) {
        poses_[entity] = registry.get<Pose>(entity);
    }

    void keep_paint(entt::registry& registry, entt::entity entity) {
        paints_[entity] = registry.get<Paint>(entity);
    }

    entt::registry& registry_;
    std::unordered_map<entt::entity, Pose> poses_;
    std::unordered_map<entt::entity, Paint> paints_;
};

}  // namespace cactus_headless_test
