#pragma once

#include "frontend/symbol_identity.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace cactus {

enum class TypeKind {
    Int,
    Float,
    Bool,
    String,
    Vec2,
    Vec3,
    Quat,
    Color,
    EntityId,
    // Asset opaque ID types (§5.1)
    MeshId,
    ModelId,
    TextureId,
    SoundId,
    MusicId,
    FontId,
    MaterialId,
    // Input handle types (§5.1)
    InputButton,
    InputAxis,
    Struct,
    Enum,
    List,
    Func,
    Void,
    Unknown,
    // A `filter: S as m` binding; only a `match` subject.
    StateSlot,
    // A func parameter naming a trait or event: a read-only reference, never a value.
    TraitRef,
    EventRef,
    // A whole number of fixed time units.
    Duration
};

struct TypeInfo {
    TypeKind kind = TypeKind::Unknown;
    // Human-readable/debug spelling retained for diagnostics and legacy consumers.
    // For user-defined Struct/Enum/Trait-like values, symbol_id is the semantic identity.
    std::string name;
    std::optional<SymbolId> symbol_id;
    std::shared_ptr<TypeInfo> element;  // for List: the element type
    std::vector<TypeInfo> params;       // for Func: parameter types
    std::shared_ptr<TypeInfo> ret;      // for Func: return type
    bool is_let     = false;
    bool is_persist = false;
    bool is_pub     = false;
    [[nodiscard]] bool is_primitive() const {
        return kind == TypeKind::Int || kind == TypeKind::Float || kind == TypeKind::Bool || kind == TypeKind::String ||
               kind == TypeKind::Vec2 || kind == TypeKind::Vec3 || kind == TypeKind::Quat || kind == TypeKind::Color ||
               kind == TypeKind::EntityId || kind == TypeKind::Duration;
    }
    [[nodiscard]] bool is_asset_handle() const {
        return kind == TypeKind::MeshId || kind == TypeKind::ModelId || kind == TypeKind::TextureId ||
               kind == TypeKind::SoundId || kind == TypeKind::MusicId || kind == TypeKind::FontId ||
               kind == TypeKind::MaterialId;
    }
};

inline TypeInfo make_type_info(TypeKind kind, std::string name) {
    return {.kind = kind, .name = std::move(name)};
}

// Built-in type factory functions
inline TypeInfo make_int_type() {
    return make_type_info(TypeKind::Int, "int");
}
inline TypeInfo make_float_type() {
    return make_type_info(TypeKind::Float, "float");
}
inline TypeInfo make_duration_type() {
    return make_type_info(TypeKind::Duration, "duration");
}
inline TypeInfo make_bool_type() {
    return make_type_info(TypeKind::Bool, "bool");
}
inline TypeInfo make_string_type() {
    return make_type_info(TypeKind::String, "string");
}
inline TypeInfo make_vec2_type() {
    return make_type_info(TypeKind::Vec2, "vec2");
}
inline TypeInfo make_vec3_type() {
    return make_type_info(TypeKind::Vec3, "vec3");
}
inline TypeInfo make_quat_type() {
    return make_type_info(TypeKind::Quat, "quat");
}
inline TypeInfo make_color_type() {
    return make_type_info(TypeKind::Color, "color");
}
inline TypeInfo make_entity_id_type() {
    return make_type_info(TypeKind::EntityId, "entity_id");
}
inline TypeInfo make_mesh_id_type() {
    return make_type_info(TypeKind::MeshId, "mesh_id");
}
inline TypeInfo make_model_id_type() {
    return make_type_info(TypeKind::ModelId, "model_id");
}
inline TypeInfo make_texture_id_type() {
    return make_type_info(TypeKind::TextureId, "texture_id");
}
inline TypeInfo make_sound_id_type() {
    return make_type_info(TypeKind::SoundId, "sound_id");
}
inline TypeInfo make_music_id_type() {
    return make_type_info(TypeKind::MusicId, "music_id");
}
inline TypeInfo make_font_id_type() {
    return make_type_info(TypeKind::FontId, "font_id");
}
inline TypeInfo make_material_id_type() {
    return make_type_info(TypeKind::MaterialId, "material_id");
}
inline TypeInfo make_input_button_type() {
    return make_type_info(TypeKind::InputButton, "InputButton");
}
inline TypeInfo make_input_axis_type() {
    return make_type_info(TypeKind::InputAxis, "InputAxis");
}
inline TypeInfo make_void_type() {
    return make_type_info(TypeKind::Void, "void");
}
inline TypeInfo make_unknown_type() {
    return make_type_info(TypeKind::Unknown, "unknown");
}

inline TypeInfo make_state_slot_type(const SymbolId& state) {
    return {.kind = TypeKind::StateSlot, .name = state.local_name, .symbol_id = state};
}

inline TypeInfo make_trait_ref_type(const SymbolId& trait) {
    return {.kind = TypeKind::TraitRef, .name = trait.local_name, .symbol_id = trait};
}

inline TypeInfo make_event_ref_type(const SymbolId& event) {
    return {.kind = TypeKind::EventRef, .name = event.local_name, .symbol_id = event};
}

inline bool is_reference_type(const TypeInfo& type) {
    return type.kind == TypeKind::TraitRef || type.kind == TypeKind::EventRef;
}

inline std::string reference_kind_name(const TypeInfo& type) {
    return type.kind == TypeKind::EventRef ? "event" : "trait";
}

// A required link: an entity handle that names a live entity carrying `trait` whenever a rule can read it.
inline TypeInfo make_link_type(const SymbolId& trait) {
    return {.kind = TypeKind::EntityId, .name = "entity_id", .symbol_id = trait};
}

inline bool is_link_type(const TypeInfo& type) {
    return type.kind == TypeKind::EntityId && type.symbol_id.has_value();
}

inline TypeInfo make_list_type(TypeInfo element_type) {
    TypeInfo t;
    t.kind    = TypeKind::List;
    t.name    = "list";
    t.element = std::make_shared<TypeInfo>(std::move(element_type));
    return t;
}

}  // namespace cactus
