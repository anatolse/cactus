#include "backends/interp/reference_externs.hpp"

#include "backends/interp/evaluator.hpp"

#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace cactus::interp {

namespace {

constexpr std::array<std::string_view, 3> kPose{"position", "rotation", "scale"};

template <typename Op>
Value per_axis(const Value& parent, const Value& local, Op op) {
    if (parent.is<Vector2>()) {
        const auto a = parent.as<Vector2>();
        const auto b = local.as<Vector2>();
        return Value{Vector2{.x = op(a.x, b.x), .y = op(a.y, b.y)}};
    }
    const auto a = parent.as<Vector3>();
    const auto b = local.as<Vector3>();
    return Value{Vector3{.x = op(a.x, b.x), .y = op(a.y, b.y), .z = op(a.z, b.z)}};
}

using Pose = std::array<Value, kPose.size()>;  // in the order of kPose

// The pose of a child: its local pose composed onto the parent's.
Pose composed(const Pose& parent, const Pose& local) {
    const auto& [position, rotation, scale] = parent;
    const auto& [offset, turn, stretch]     = local;
    auto turned = rotation.is<float>()
                      ? Value{rotation.as<float>() + turn.as<float>()}
                      : Value{runtime::stdlib::math::quat::compose(rotation.as<runtime::Quat>(), turn.as<runtime::Quat>())};
    return {per_axis(position, offset, std::plus<float>{}),
            std::move(turned),
            per_axis(scale, stretch, std::multiplies<float>{})};
}

}  // namespace

bool is_world_neutral(const HandlerNode& handler) {
    const auto& contract = handler.contract;
    return handler.implementation == HandlerImplementationKind::External && contract.writes.empty() &&
           contract.projects.empty() && contract.emits.empty() && contract.commands.empty();
}

std::optional<ReferenceStep> reference_step(const SymbolId& rule) {
    static const std::map<std::string, ReferenceStep, std::less<>> steps{
        {"std.transform.flat.TransformPropagation", ReferenceStep::PropagateFlat},
        {"std.transform.volume.TransformPropagation", ReferenceStep::PropagateVolume},
        {"std.camera.viewport.MeasureScreen", ReferenceStep::MeasureScreen}};
    const auto found = steps.find(make_canonical_id(rule));
    return found == steps.end() ? std::nullopt : std::optional(found->second);
}

void Machine::run_step(ReferenceStep step) {
    switch (step) {
        case ReferenceStep::PropagateFlat:
            propagate_transforms("std.transform.flat");
            return;
        case ReferenceStep::PropagateVolume:
            propagate_transforms("std.transform.volume");
            return;
        case ReferenceStep::MeasureScreen:
            measure_screen();
            return;
    }
    std::unreachable();
}

void Machine::propagate_transforms(const std::string& module) {
    const auto local = index_.find_trait(module + ".LocalTransform")->index;
    const auto world = index_.find_trait(module + ".WorldTransform")->index;
    const auto place = [&](std::uint64_t entity, TraitIndex trait, std::size_t part) {
        return FieldPlace{.entity = entity, .trait = trait, .field = field_index(trait, std::string(kPose.at(part)))};
    };
    const auto pose = [&](std::uint64_t entity, TraitIndex trait) {
        return Pose{read_place(place(entity, trait, 0)),
                    read_place(place(entity, trait, 1)),
                    read_place(place(entity, trait, 2))};
    };
    const auto derived = [&](std::uint64_t entity) { return world_.has(entity, local) && world_.has(entity, world); };

    std::map<std::uint64_t, Pose> poses;
    const auto world_pose = [&](this const auto& self, std::uint64_t entity) -> Pose {
        if (!derived(entity)) {
            return pose(entity, world);
        }
        if (const auto done = poses.find(entity); done != poses.end()) {
            return done->second;
        }
        const auto parent = parent_of(entity);
        const bool root   = !parent.has_value() || !world_.has(*parent, world);
        auto result       = root ? pose(entity, local) : composed(self(*parent), pose(entity, local));
        return poses.emplace(entity, std::move(result)).first->second;
    };
    for (const auto entity : world_.live_entities()) {
        if (derived(entity)) {
            (void)world_pose(entity);
        }
    }
    for (const auto& [entity, result] : poses) {
        for (std::size_t part = 0; part < result.size(); ++part) {
            write_place(place(entity, world, part), {}, result.at(part));
        }
    }
}

void Machine::measure_screen() {
    const auto trait = index_.find_trait("std.camera.viewport.ScreenSize")->index;
    const auto size  = native_context().screen;
    for (const auto entity : world_.live_entities()) {
        if (world_.has(entity, trait)) {
            write_place(
                FieldPlace{.entity = entity, .trait = trait, .field = field_index(trait, "size")}, {}, Value{size});
        }
    }
}

}  // namespace cactus::interp
