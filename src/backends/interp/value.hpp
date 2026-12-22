#pragma once

#include "common/cactus_runtime.hpp"
#include "common/duration.hpp"
#include "frontend/symbol_identity.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace cactus::interp {

// Whether a dumped delayed entry names the handlers it waits for.
enum class Consumers : std::uint8_t { Shown, Hidden };

// An identity by issue number: the n-th identity the world issued is n. 0 is the null handle.
struct EntityValue {
    std::uint64_t issue = 0;

    friend bool operator==(const EntityValue&, const EntityValue&) = default;
};

struct EnumValue {
    SymbolId enum_id;
    std::int32_t index = 0;
    std::string member;

    friend bool operator==(const EnumValue& a, const EnumValue& b) {
        return a.enum_id == b.enum_id && a.index == b.index;
    }
};

// A declared `input` button or axis.
struct InputValue {
    SymbolId input;

    friend bool operator==(const InputValue&, const InputValue&) = default;
};

// A reference to an `asset` declaration; none is the empty handle.
struct AssetValue {
    std::optional<SymbolId> asset;

    friend bool operator==(const AssetValue&, const AssetValue&) = default;
};

struct Value;

struct StructValue {
    std::string type_name;  // canonical id, for the dump
    std::vector<std::pair<std::string, Value>> fields;
};

using ListValue = std::vector<Value>;

struct Value {
    using Variant = std::variant<std::monostate,
                                 bool,
                                 int,
                                 float,
                                 Vector2,
                                 Vector3,
                                 runtime::Quat,
                                 CactusColor,
                                 Duration,
                                 std::string,
                                 EntityValue,
                                 EnumValue,
                                 InputValue,
                                 AssetValue,
                                 std::shared_ptr<const StructValue>,
                                 std::shared_ptr<const ListValue>>;
    Variant data;

    template <typename T>
    [[nodiscard]] const T& as() const {
        return std::get<T>(data);
    }
    template <typename T>
    [[nodiscard]] bool is() const {
        return std::holds_alternative<T>(data);
    }
};

[[nodiscard]] bool values_equal(const Value& a, const Value& b);

[[nodiscard]] Value make_struct(std::string type_name, std::vector<std::pair<std::string, Value>> fields);
[[nodiscard]] Value make_list(ListValue elements);
// A field of a struct value, or null.
[[nodiscard]] const Value* struct_field(const StructValue& value, const std::string& field);
// A struct value with one field replaced.
[[nodiscard]] Value with_struct_field(const StructValue& value, const std::string& field, Value replacement);


// The dump form of a value; `identity` writes an entity handle.
[[nodiscard]] std::string value_text(const Value& value, const std::function<std::string(std::uint64_t)>& identity);

}  // namespace cactus::interp
