#pragma once

#include "common/color_channels.hpp"
#include "common/duration.hpp"
#include "common/numeric.hpp"

#include <raylib.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <numbers>
#include <optional>
#include <ranges>
#include <raymath.h>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

// vec2/vec3 constructors and the scalar*vector operator overloads below live
// in the global namespace, not cactus::runtime: Vector2/Vector3 are plain C
// structs from raylib with no associated namespace, so ADL only finds
// operators/constructors for them here - matching the convention raymath.h's
// own C++ operator overloads (+, -, vec*float, vec*vec, vec/float, vec/vec,
// and their compound forms), included above, already use. Reaching this
// header therefore also makes those raymath operators reachable from
// generated handler code, which they are not otherwise.

// vec2/vec3 component constructors: the callee generated code invokes for
// every `vec2(x, y)`/`vec3(x, y, z)` call site. Previously emitted as
// per-program codegen text (cpp_entt_codegen.cpp); identical for every
// generated program, so it belongs here instead. Same signatures, same
// behavior as the codegen text they replace.
[[nodiscard]] constexpr Vector2 vec2(float x, float y) noexcept {
    return Vector2{.x = x, .y = y};
}
[[nodiscard]] constexpr Vector3 vec3(float x, float y, float z) noexcept {
    return Vector3{.x = x, .y = y, .z = z};
}
// Scalar splat constructors (dsl-vector-expressions): vec2(s) == vec2(s, s),
// vec3(s) == vec3(s, s, s).
[[nodiscard]] constexpr Vector2 vec2(float s) noexcept {
    return vec2(s, s);
}
[[nodiscard]] constexpr Vector3 vec3(float s) noexcept {
    return vec3(s, s, s);
}

// raymath.h defines `operator*(Vector2, float)`/`operator*(Vector3, float)`
// but not the commutative scalar-first form; the dsl-vector-expressions
// operator matrix accepts both orders, so add the one row raymath doesn't.
// Not constexpr: delegates to raymath.h's own (non-constexpr) operator*.
[[nodiscard]] inline Vector2 operator*(float scalar, const Vector2& v) {
    return v * scalar;
}
[[nodiscard]] inline Vector3 operator*(float scalar, const Vector3& v) {
    return v * scalar;
}

// The language `color`: four unbounded float channels. Not raylib's Vector4, whose Quaternion alias
// would make `quat * quat` and the component-wise `color * color` collide. Global for the same
// lookup reason as vec2/vec3 above.
struct CactusColor {
    float r = 0.0F;
    float g = 0.0F;
    float b = 0.0F;
    float a = 0.0F;
};

[[nodiscard]] constexpr CactusColor color_from_components(float r, float g, float b, float a) noexcept {
    return CactusColor{.r = r, .g = g, .b = b, .a = a};
}

// A hex literal's channels: each byte over 255.
[[nodiscard]] constexpr CactusColor color_from_bytes(int r, int g, int b, int a) noexcept {
    using cactus::color_channel_from_byte;
    return CactusColor{.r = color_channel_from_byte(r),
                       .g = color_channel_from_byte(g),
                       .b = color_channel_from_byte(b),
                       .a = color_channel_from_byte(a)};
}

[[nodiscard]] constexpr CactusColor color_from_raylib(Color color) noexcept {
    return color_from_bytes(color.r, color.g, color.b, color.a);
}

// The one place a color becomes 8 bits: clamp to 0..1 (NaN to 0), scale, round half away from zero.
[[nodiscard]] constexpr Color to_raylib_color(CactusColor color) noexcept {
    auto channel = [](const float v) {
        // `!(v > 0)` is also true for NaN; std::lround is not constexpr here, and scaled - whole is exact.
        const float scaled = !(v > 0.0F) ? 0.0F : std::min(v, 1.0F) * 255.0F;
        const auto whole   = static_cast<int>(scaled);
        return static_cast<unsigned char>(scaled - static_cast<float>(whole) >= 0.5F ? whole + 1 : whole);
    };
    return Color{.r = channel(color.r), .g = channel(color.g), .b = channel(color.b), .a = channel(color.a)};
}

// Generated code wraps a conditional nested in another conditional in this call: the inner one
// stays lazy, and generated code passes the nested-conditional lint.
template <typename T>
[[nodiscard]] constexpr T cactus_chosen(T value) {
    return value;
}

[[nodiscard]] constexpr CactusColor operator+(const CactusColor a, const CactusColor b) noexcept {
    return CactusColor{.r = a.r + b.r, .g = a.g + b.g, .b = a.b + b.b, .a = a.a + b.a};
}
[[nodiscard]] constexpr CactusColor operator-(const CactusColor a, const CactusColor b) noexcept {
    return CactusColor{.r = a.r - b.r, .g = a.g - b.g, .b = a.b - b.b, .a = a.a - b.a};
}
[[nodiscard]] constexpr CactusColor operator*(const CactusColor a, const float scalar) noexcept {
    return CactusColor{.r = a.r * scalar, .g = a.g * scalar, .b = a.b * scalar, .a = a.a * scalar};
}
[[nodiscard]] constexpr CactusColor operator*(const float scalar, const CactusColor a) noexcept {
    return a * scalar;
}
[[nodiscard]] constexpr CactusColor operator/(const CactusColor a, const float scalar) noexcept {
    return CactusColor{.r = a.r / scalar, .g = a.g / scalar, .b = a.b / scalar, .a = a.a / scalar};
}
[[nodiscard]] constexpr CactusColor operator*(const CactusColor a, const CactusColor b) noexcept {
    return CactusColor{.r = a.r * b.r, .g = a.g * b.g, .b = a.b * b.b, .a = a.a * b.a};
}

// A renderer's own color as drawn this frame; `drawn` is the entity's DrawnColor, if any.
template <typename DrawnColor>
[[nodiscard]] constexpr CactusColor drawn_color(const CactusColor own, const DrawnColor* drawn) noexcept {
    return drawn == nullptr ? own : (own * drawn->tint) + drawn->glow;
}


namespace cactus::runtime {

inline constexpr std::uint64_t kFnv1aBasis = 14695981039346656037ULL;

// FNV-1a over `size` bytes at `data`, continuing from `hash`.
[[nodiscard]] inline std::uint64_t fnv1a_bytes(std::uint64_t hash, const void* data, std::size_t size) noexcept {
    const auto* first = static_cast<const unsigned char*>(data);
    for (std::size_t i = 0; i < size; ++i) {
        hash = (hash ^ first[i]) * 1099511628211ULL;
    }
    return hash;
}

// The root frame's step: a negative, infinite or NaN `dt` is no time at all.
[[nodiscard]] inline float clean_frame_dt(float dt) noexcept {
    return std::isfinite(dt) && dt > 0.0F ? dt : 0.0F;
}

[[nodiscard]] inline Duration clean_frame_delta(Duration delta) noexcept {
    return delta.units > 0 ? delta : Duration{};
}

inline constexpr float kMaxPhaseRate = 1024.0F;

// A periodic phase's rate: NaN or below 0 is no time at all, and it never passes kMaxPhaseRate.
[[nodiscard]] inline double clean_phase_rate(float rate) noexcept {
    return rate > 0.0F ? static_cast<double>(std::min(rate, kMaxPhaseRate)) : 0.0;
}

// One root frame of a periodic phase: `due` intervals have passed, `repetitions` of them run now.
struct CadenceStep {
    std::uint64_t due         = 0;
    std::uint64_t repetitions = 0;
};

[[nodiscard]] inline CadenceStep begin_cadence(double& accumulator,
                                               float dt,
                                               double rate,
                                               double interval,
                                               std::uint64_t max_repetitions) noexcept {
    accumulator += static_cast<double>(dt) * rate;
    const auto due = static_cast<std::uint64_t>(std::floor(accumulator / interval));
    return CadenceStep{.due = due, .repetitions = std::min(due, max_repetitions)};
}

// Drops the time of the due intervals, and any backlog `max_repetitions` left beyond one interval.
inline void end_cadence(double& accumulator, double& alpha, std::uint64_t due, double interval) noexcept {
    accumulator -= static_cast<double>(due) * interval;
    accumulator = std::max(accumulator, 0.0);
    if (accumulator >= interval) {
        accumulator = std::fmod(accumulator, interval);
    }
    alpha = accumulator / interval;
}

template <typename Entry, typename Function>
[[nodiscard]] auto memoize_relation_value(Function function) {
    using Value = std::remove_cvref_t<std::invoke_result_t<Function&, const Entry&>>;
    return [function = std::move(function),
            cache    = std::unordered_map<const Entry*, Value>{}](const Entry& entry) mutable {
        if (const auto found = cache.find(&entry); found != cache.end()) {
            return found->second;
        }
        return cache.emplace(&entry, function(entry)).first->second;
    };
}

template <bool HasFrom, bool HasTo, bool FromKey = false, typename Rows, typename From, typename To, typename Visit>
void for_each_relation_match(Rows& rows, [[maybe_unused]] From from, [[maybe_unused]] To to, const Visit& visit) {
    if constexpr (HasFrom && HasTo) {
        const auto find = [&] {
            if constexpr (requires { rows.find_entry(from, to, FromKey); }) {
                return rows.find_entry(from, to, FromKey);
            } else {
                return rows.find_entry(from, to);
            }
        };
        if (const auto* entry = find()) {
            visit(*entry);
        }
    } else if constexpr (HasFrom) {
        rows.for_each_from(from, visit);
    } else if constexpr (HasTo) {
        rows.for_each_to(to, visit);
    } else {
        for (const auto& entry : rows.rows()) {
            visit(entry);
        }
    }
}

template <bool RestoreOrder, bool FilterAtCollection = true, typename Left, typename Right, typename Enumerate, typename Predicate>
[[nodiscard]] auto collect_relation_join([[maybe_unused]] const Left& left,
                                         [[maybe_unused]] const Right& right,
                                         const Enumerate& enumerate,
                                         [[maybe_unused]] const Predicate& predicate) {
    using LeftEntry  = Left::Entry;
    using RightEntry = Right::Entry;
    using Tuple      = std::pair<const LeftEntry*, const RightEntry*>;
    std::vector<Tuple> tuples;
    enumerate([&](const LeftEntry& a, const RightEntry& b) {
        if constexpr (FilterAtCollection) {
            if (!predicate(a, b)) {
                return;
            }
        }
        tuples.emplace_back(&a, &b);
    });
    if constexpr (RestoreOrder) {
        std::ranges::sort(tuples, {}, [&](const Tuple& tuple) {
            return std::pair{left.order_of(*tuple.first), right.order_of(*tuple.second)};
        });
    }
    return tuples;
}

using Quat        = Quaternion;
using AssetHandle = std::uint32_t;

enum class AssetKind : std::uint8_t {
    Texture,
    Mesh,
    Material,
    Model,
};

enum class AssetStatus : std::uint8_t {
    Missing,
    Registered,
    Materialized,
};

struct AssetRecord {
    AssetHandle handle{};
    AssetKind kind{AssetKind::Texture};
    std::string asset_id;
    int runtime_id{-1};
    bool materialized{false};
};

struct AssetResolution {
    AssetHandle handle{};
    AssetKind kind{AssetKind::Texture};
    AssetStatus status{AssetStatus::Missing};
    int runtime_id{-1};
    std::string_view asset_id;

    [[nodiscard]] constexpr bool valid() const noexcept {
        return status != AssetStatus::Missing;
    }

    [[nodiscard]] constexpr bool ready() const noexcept {
        return status == AssetStatus::Materialized;
    }
};

class AssetRegistry {
public:
    using LazyResolver = std::function<std::optional<AssetRecord>(AssetHandle)>;

    void clear();
    void clear_diagnostics();

    void register_asset(AssetKind kind,
                        AssetHandle handle,
                        std::string asset_id,
                        int runtime_id,
                        bool materialized = true);
    void register_texture(AssetHandle handle, std::string asset_id, int runtime_id, bool materialized = true);
    void register_mesh(AssetHandle handle, std::string asset_id, int runtime_id, bool materialized = true);
    void register_material(AssetHandle handle, std::string asset_id, int runtime_id, bool materialized = true);
    void register_model(AssetHandle handle, std::string asset_id, int runtime_id, bool materialized = true);

    void set_lazy_resolver(AssetKind kind, LazyResolver resolver);
    // The declared id (a path for file assets) registered for `runtime_id`, or empty.
    [[nodiscard]] std::string asset_id_for_runtime(AssetKind kind, int runtime_id) const;
    [[nodiscard]] AssetResolution resolve(AssetKind kind, AssetHandle handle);

    [[nodiscard]] std::size_t missing_count() const noexcept {
        return missing_count_;
    }
    [[nodiscard]] const std::vector<std::string>& diagnostics() const noexcept {
        return diagnostics_;
    }

private:
    using AssetMap = std::unordered_map<AssetHandle, AssetRecord>;

    [[nodiscard]] AssetMap& map_for(AssetKind kind) noexcept;
    [[nodiscard]] const AssetMap& map_for(AssetKind kind) const noexcept;
    [[nodiscard]] LazyResolver& resolver_for(AssetKind kind) noexcept;

    AssetMap textures_;
    AssetMap meshes_;
    AssetMap materials_;
    AssetMap models_;
    LazyResolver texture_resolver_;
    LazyResolver mesh_resolver_;
    LazyResolver material_resolver_;
    LazyResolver model_resolver_;
    std::vector<std::string> diagnostics_;
    std::size_t missing_count_{0};
};

[[nodiscard]] AssetRegistry& shared_asset_registry() noexcept;

struct GeneratedProjectInfo {
    std::string_view backend;
    std::string_view project_name;
};

[[nodiscard]] constexpr std::string_view common_runtime_name() noexcept {
    return "cactus-runtime-common";
}

[[nodiscard]] constexpr GeneratedProjectInfo make_project_info(std::string_view backend,
                                                               std::string_view project_name) noexcept {
    return GeneratedProjectInfo{.backend = backend, .project_name = project_name};
}

// `reduce:` fold steps. Sums don't depend on row order: `int` wraps and `float` is exact. Float
// min/max return NaN once any input is NaN.
namespace reduce {

template <typename T>
class Sum;

template <>
class Sum<int> {
public:
    constexpr void add(int input) noexcept {
        total_ = num::add(total_, input);
    }
    constexpr void merge(const Sum& other) noexcept {
        add(other.total_);
    }
    [[nodiscard]] constexpr int value() const noexcept {
        return total_;
    }

private:
    int total_ = 0;
};

template <>
class Sum<Duration> {
public:
    constexpr void add(Duration input) noexcept {
        total_ += input;
    }
    constexpr void merge(const Sum& other) noexcept {
        add(other.total_);
    }
    [[nodiscard]] constexpr Duration value() const noexcept {
        return total_;
    }

private:
    Duration total_{};
};

// Every finite float is a multiple of 2^-149 below 2^128, so a 320-bit two's-complement fixed-point
// integer holds the exact sum of up to 2^42 inputs. value() rounds it once, to nearest even.
template <>
class Sum<float> {
public:
    constexpr void add(float input) noexcept {
        const auto bits          = std::bit_cast<std::uint32_t>(input);
        const bool negative      = (bits >> 31U) != 0U;
        const std::uint32_t exp  = (bits >> 23U) & 0xFFU;
        const std::uint32_t frac = bits & 0x7FFFFFU;
        seen_                    = true;
        only_negative_zero_      = only_negative_zero_ && bits == 0x80000000U;
        if (exp == 0xFFU) {
            nan_               = nan_ || frac != 0U;
            positive_infinity_ = positive_infinity_ || (frac == 0U && !negative);
            negative_infinity_ = negative_infinity_ || (frac == 0U && negative);
            return;
        }
        const std::uint64_t significand = exp == 0U ? frac : (frac | 0x800000U);
        const std::uint32_t shift       = exp == 0U ? 0U : exp - 1U;
        const std::size_t limb          = shift / 64U;
        const std::uint32_t offset      = shift % 64U;
        const std::uint64_t low         = significand << offset;
        const std::uint64_t high        = offset == 0U ? 0U : significand >> (64U - offset);
        if (negative) {
            subtract_at(limb, low);
            subtract_at(limb + 1U, high);
        } else {
            add_at(limb, low);
            add_at(limb + 1U, high);
        }
    }

    constexpr void merge(const Sum& other) noexcept {
        for (std::size_t i = 0; i < kLimbs; ++i) {
            add_at(i, other.limbs_[i]);
        }
        seen_               = seen_ || other.seen_;
        only_negative_zero_ = only_negative_zero_ && other.only_negative_zero_;
        nan_                = nan_ || other.nan_;
        positive_infinity_  = positive_infinity_ || other.positive_infinity_;
        negative_infinity_  = negative_infinity_ || other.negative_infinity_;
    }

    [[nodiscard]] constexpr float value() const noexcept {
        if (nan_ || (positive_infinity_ && negative_infinity_)) {
            return std::numeric_limits<float>::quiet_NaN();
        }
        if (positive_infinity_ || negative_infinity_) {
            return positive_infinity_ ? std::numeric_limits<float>::infinity()
                                      : -std::numeric_limits<float>::infinity();
        }
        const bool negative      = (limbs_[kLimbs - 1U] >> 63U) != 0U;
        const auto magnitude     = negative ? negated(limbs_) : limbs_;
        const std::uint32_t top  = top_bit(magnitude);
        const std::uint32_t sign = negative ? 0x80000000U : 0U;
        if (top == kNoBit) {
            return seen_ && only_negative_zero_ ? -0.0F : 0.0F;
        }
        if (top <= 23U) {
            return std::bit_cast<float>(sign | static_cast<std::uint32_t>(magnitude[0]));
        }
        std::uint32_t low_bit = top - 23U;
        std::uint64_t kept    = bits_at(magnitude, low_bit);
        const bool guard      = bit_set(magnitude, low_bit - 1U);
        if (guard && (any_below(magnitude, low_bit - 1U) || (kept & 1U) != 0U)) {
            ++kept;
        }
        if (kept == (1U << 24U)) {
            kept >>= 1U;
            ++low_bit;
        }
        const std::uint32_t biased = low_bit + 1U;
        if (biased >= 0xFFU) {
            return std::bit_cast<float>(sign | 0x7F800000U);
        }
        return std::bit_cast<float>(sign | (biased << 23U) | (static_cast<std::uint32_t>(kept) & 0x7FFFFFU));
    }

private:
    static constexpr std::size_t kLimbs   = 5;
    static constexpr std::uint32_t kNoBit = 0xFFFFFFFFU;
    using Limbs                           = std::array<std::uint64_t, kLimbs>;

    constexpr void add_at(std::size_t index, std::uint64_t carry) noexcept {
        for (; index < kLimbs && carry != 0U; ++index) {
            limbs_[index] += carry;
            carry = limbs_[index] < carry ? 1U : 0U;
        }
    }
    constexpr void subtract_at(std::size_t index, std::uint64_t borrow) noexcept {
        for (; index < kLimbs && borrow != 0U; ++index) {
            const std::uint64_t before = limbs_[index];
            limbs_[index] -= borrow;
            borrow = before < borrow ? 1U : 0U;
        }
    }
    [[nodiscard]] static constexpr Limbs negated(Limbs limbs) noexcept {
        std::uint64_t carry = 1U;
        for (auto& limb : limbs) {
            limb  = ~limb + carry;
            carry = (carry != 0U && limb == 0U) ? 1U : 0U;
        }
        return limbs;
    }
    [[nodiscard]] static constexpr std::uint32_t top_bit(const Limbs& limbs) noexcept {
        for (std::size_t i = kLimbs; i-- > 0U;) {
            if (limbs[i] != 0U) {
                return static_cast<std::uint32_t>((i * 64U) + 63U -
                                                  static_cast<std::size_t>(std::countl_zero(limbs[i])));
            }
        }
        return kNoBit;
    }
    [[nodiscard]] static constexpr bool bit_set(const Limbs& limbs, std::uint32_t position) noexcept {
        return ((limbs[position / 64U] >> (position % 64U)) & 1U) != 0U;
    }
    // The 24 bits starting at `position`.
    [[nodiscard]] static constexpr std::uint64_t bits_at(const Limbs& limbs, std::uint32_t position) noexcept {
        const std::size_t limb     = position / 64U;
        const std::uint32_t offset = position % 64U;
        std::uint64_t bits         = limbs[limb] >> offset;
        if (offset > 40U && limb + 1U < kLimbs) {
            bits |= limbs[limb + 1U] << (64U - offset);
        }
        return bits & 0xFFFFFFU;
    }
    // Whether any bit below `position` is set.
    [[nodiscard]] static constexpr bool any_below(const Limbs& limbs, std::uint32_t position) noexcept {
        const std::size_t limb = position / 64U;
        for (std::size_t i = 0; i < limb; ++i) {
            if (limbs[i] != 0U) {
                return true;
            }
        }
        const std::uint32_t offset = position % 64U;
        return offset != 0U && (limbs[limb] & ((std::uint64_t{1} << offset) - 1U)) != 0U;
    }

    Limbs limbs_{};
    bool seen_               = false;
    bool only_negative_zero_ = true;
    bool nan_                = false;
    bool positive_infinity_  = false;
    bool negative_infinity_  = false;
};

template <>
class Sum<Vector2> {
public:
    constexpr void add(Vector2 input) noexcept {
        x_.add(input.x);
        y_.add(input.y);
    }
    constexpr void merge(const Sum& other) noexcept {
        x_.merge(other.x_);
        y_.merge(other.y_);
    }
    [[nodiscard]] constexpr Vector2 value() const noexcept {
        return Vector2{.x = x_.value(), .y = y_.value()};
    }

private:
    Sum<float> x_;
    Sum<float> y_;
};

template <>
class Sum<Vector3> {
public:
    constexpr void add(Vector3 input) noexcept {
        x_.add(input.x);
        y_.add(input.y);
        z_.add(input.z);
    }
    constexpr void merge(const Sum& other) noexcept {
        x_.merge(other.x_);
        y_.merge(other.y_);
        z_.merge(other.z_);
    }
    [[nodiscard]] constexpr Vector3 value() const noexcept {
        return Vector3{.x = x_.value(), .y = y_.value(), .z = z_.value()};
    }

private:
    Sum<float> x_;
    Sum<float> y_;
    Sum<float> z_;
};

template <>
class Sum<CactusColor> {
public:
    constexpr void add(CactusColor input) noexcept {
        r_.add(input.r);
        g_.add(input.g);
        b_.add(input.b);
        a_.add(input.a);
    }
    constexpr void merge(const Sum& other) noexcept {
        r_.merge(other.r_);
        g_.merge(other.g_);
        b_.merge(other.b_);
        a_.merge(other.a_);
    }
    [[nodiscard]] constexpr CactusColor value() const noexcept {
        return CactusColor{.r = r_.value(), .g = g_.value(), .b = b_.value(), .a = a_.value()};
    }

private:
    Sum<float> r_;
    Sum<float> g_;
    Sum<float> b_;
    Sum<float> a_;
};

// Starts at the neutral value, so an empty group folds to 1 or white. Float and color products
// round after each step, so they have no merge: rows fold in stable order only.
template <typename T>
class Product {
public:
    constexpr void add(T input) noexcept {
        if constexpr (std::is_same_v<T, int>) {
            total_ = num::mul(total_, input);
        } else {
            total_ = total_ * input;
        }
    }
    [[nodiscard]] constexpr T value() const noexcept {
        return total_;
    }

private:
    static constexpr T one() noexcept {
        if constexpr (std::is_same_v<T, CactusColor>) {
            return CactusColor{.r = 1.0F, .g = 1.0F, .b = 1.0F, .a = 1.0F};
        } else {
            return T{1};
        }
    }

    T total_ = one();
};

[[nodiscard]] constexpr int min(int acc, int value) noexcept {
    return std::min(acc, value);
}
[[nodiscard]] constexpr int max(int acc, int value) noexcept {
    return std::max(acc, value);
}
[[nodiscard]] constexpr Duration min(Duration acc, Duration value) noexcept {
    return std::min(acc, value);
}
[[nodiscard]] constexpr Duration max(Duration acc, Duration value) noexcept {
    return std::max(acc, value);
}
// -0 orders below +0, so both are commutative.
[[nodiscard]] constexpr float min(float acc, float value) noexcept {
    if (acc != acc || value != value) {
        return std::numeric_limits<float>::quiet_NaN();
    }
    if (acc == value) {
        return (std::bit_cast<std::uint32_t>(acc) >> 31U) != 0U ? acc : value;
    }
    return std::min(acc, value);
}
[[nodiscard]] constexpr float max(float acc, float value) noexcept {
    if (acc != acc || value != value) {
        return std::numeric_limits<float>::quiet_NaN();
    }
    if (acc == value) {
        return (std::bit_cast<std::uint32_t>(acc) >> 31U) != 0U ? value : acc;
    }
    return std::max(acc, value);
}
// `best`: a strictly higher key wins, so ties keep the earlier row; a NaN key never wins.
[[nodiscard]] constexpr bool improves(int key, int best, bool seen) noexcept {
    return !seen || key > best;
}
[[nodiscard]] constexpr bool improves(Duration key, Duration best, bool seen) noexcept {
    return !seen || key > best;
}
[[nodiscard]] inline bool improves(float key, float best, bool seen) noexcept {
    return !std::isnan(key) && (!seen || key > best);
}

}  // namespace reduce

// Holds the pending float deltas of one trait field, one cell per entity and component.
// settle() and flush() set a cell to round(old + exact sum of its deltas), independent of write order.
template <typename Entity>
class AccumulatedDeltas {
public:
    void add(Entity entity, float& target, float delta, std::uint8_t component = 0) {
        deltas_.push_back(Delta{.target = &target, .value = delta, .entity = entity, .component = component});
    }
    void subtract(Entity entity, float& target, float delta, std::uint8_t component = 0) {
        add(entity, target, -delta, component);
    }
    void add(Entity entity, Vector2& target, Vector2 delta) {
        add(entity, target.x, delta.x, 0);
        add(entity, target.y, delta.y, 1);
    }
    void subtract(Entity entity, Vector2& target, Vector2 delta) {
        subtract(entity, target.x, delta.x, 0);
        subtract(entity, target.y, delta.y, 1);
    }
    void add(Entity entity, Vector3& target, Vector3 delta) {
        add(entity, target.x, delta.x, 0);
        add(entity, target.y, delta.y, 1);
        add(entity, target.z, delta.z, 2);
    }
    void subtract(Entity entity, Vector3& target, Vector3 delta) {
        subtract(entity, target.x, delta.x, 0);
        subtract(entity, target.y, delta.y, 1);
        subtract(entity, target.z, delta.z, 2);
    }

    // Applies the pending deltas of `target` only, before a non-accumulating access of it.
    float& settle(float& target) {
        if (!deltas_.empty()) {
            settle_cell(target);
        }
        return target;
    }
    Vector2& settle(Vector2& target) {
        if (!deltas_.empty()) {
            settle_cell(target.x);
            settle_cell(target.y);
        }
        return target;
    }
    Vector3& settle(Vector3& target) {
        if (!deltas_.empty()) {
            settle_cell(target.x);
            settle_cell(target.y);
            settle_cell(target.z);
        }
        return target;
    }

    void flush() {
        if (deltas_.empty()) {
            return;
        }
        sort_pending();
        for (auto delta = deltas_.begin(); delta != deltas_.end();) {
            const auto end = std::ranges::find_if_not(
                delta, deltas_.end(), [target = delta->target](const Delta& next) { return next.target == target; });
            apply({delta, end});
            delta = end;
        }
        deltas_.clear();
        sorted_ = 0;
    }

    // After component storage may have moved: `resolve(entity, component)` gives the cell's
    // new address, or null when the entity no longer has the trait, which drops its deltas.
    template <typename Resolve>
    void rebase(const Resolve& resolve) {
        std::erase_if(deltas_, [&](Delta& delta) {
            delta.target = delta.applied ? nullptr : resolve(delta.entity, delta.component);
            return delta.target == nullptr;
        });
        sorted_ = 0;
    }

private:
    struct Delta {
        float* target = nullptr;
        float value   = 0.0F;
        Entity entity{};
        std::uint8_t component = 0;
        bool applied           = false;
    };

    void sort_pending() {
        if (sorted_ == deltas_.size()) {
            return;
        }
        const auto middle = deltas_.begin() + static_cast<std::ptrdiff_t>(sorted_);
        std::ranges::sort(middle, deltas_.end(), std::ranges::less{}, &Delta::target);
        std::ranges::inplace_merge(deltas_, middle, std::ranges::less{}, &Delta::target);
        sorted_ = deltas_.size();
    }

    void settle_cell(float& target) {
        sort_pending();
        const auto cell = find_cell(&target);
        cell_begin_     = static_cast<std::size_t>(cell.begin() - deltas_.begin());
        cell_end_       = static_cast<std::size_t>(cell.end() - deltas_.begin());
        apply(cell);
    }

    // Readers walk rows in storage order, so the next cell is usually beside the last one.
    std::ranges::subrange<typename std::vector<Delta>::iterator> find_cell(const float* target) {
        const auto holds = [&](std::size_t index) { return index < deltas_.size() && deltas_[index].target == target; };
        std::size_t first = cell_end_;
        if (!holds(first)) {
            first = cell_begin_ - 1;
            if (cell_begin_ == 0 || !holds(first)) {
                return std::ranges::equal_range(deltas_, target, {}, &Delta::target);
            }
        }
        while (first > 0 && holds(first - 1)) {
            --first;
        }
        auto last = first + 1;
        while (holds(last)) {
            ++last;
        }
        return {deltas_.begin() + static_cast<std::ptrdiff_t>(first),
                deltas_.begin() + static_cast<std::ptrdiff_t>(last)};
    }

    // Settled entries stay in place until the next flush or rebase, so the sorted prefix holds.
    static void apply(std::ranges::subrange<typename std::vector<Delta>::iterator> cell) {
        if (std::ranges::all_of(cell, &Delta::applied)) {
            return;
        }
        float* const target = cell.begin()->target;
        reduce::Sum<float> sum;
        sum.add(*target);
        for (auto& delta : cell) {
            if (!delta.applied) {
                sum.add(delta.value);
                delta.applied = true;
            }
        }
        *target = sum.value();
    }

    // A flat list reused across activations: no hashing or allocation per write.
    std::vector<Delta> deltas_;
    std::size_t sorted_     = 0;
    std::size_t cell_begin_ = 0;  // the last settled cell, a hint for find_cell
    std::size_t cell_end_   = 0;
};

// ── Clamped fields ───────────────────────────────────────────────────────────

// The type's own limits, used for a side a clamped field does not declare.
template <typename T>
[[nodiscard]] constexpr T clamp_lowest() noexcept {
    if constexpr (std::is_same_v<T, float>) {
        return -std::numeric_limits<float>::infinity();
    } else if constexpr (std::is_same_v<T, Duration>) {
        return Duration{std::numeric_limits<std::int64_t>::min()};
    } else {
        return std::numeric_limits<T>::min();
    }
}
template <typename T>
[[nodiscard]] constexpr T clamp_highest() noexcept {
    if constexpr (std::is_same_v<T, float>) {
        return std::numeric_limits<float>::infinity();
    } else if constexpr (std::is_same_v<T, Duration>) {
        return Duration{std::numeric_limits<std::int64_t>::max()};
    } else {
        return std::numeric_limits<T>::max();
    }
}

// A clamped `int` or `duration`: a whole count of 64-bit units.
template <typename T>
concept ClampedCount = std::is_same_v<T, int> || std::is_same_v<T, Duration>;

template <ClampedCount T>
[[nodiscard]] constexpr std::int64_t clamp_units(T value) noexcept {
    if constexpr (std::is_same_v<T, Duration>) {
        return value.units;
    } else {
        return value;
    }
}
template <ClampedCount T>
[[nodiscard]] constexpr T from_clamp_units(std::int64_t units) noexcept {
    if constexpr (std::is_same_v<T, Duration>) {
        return Duration{units};
    } else {
        return static_cast<int>(units);
    }
}

// The nearest value in [lo, hi]. A NaN goes to lo when the field declares a min, else to hi.
template <ClampedCount T>
[[nodiscard]] constexpr T clamp_field(T value,
                                      std::type_identity_t<T> lo,
                                      std::type_identity_t<T> hi,
                                      bool /*has_min*/) noexcept {
    return std::min(std::max(value, lo), hi);
}
[[nodiscard]] inline float clamp_field(float value, float lo, float hi, bool has_min) noexcept {
    if (std::isnan(value)) {
        return has_min ? lo : hi;
    }
    return std::min(std::max(value, lo), hi);
}

// Whether `let` bounds evaluated at creation leave no value between them.
template <ClampedCount T>
[[nodiscard]] constexpr bool clamp_bounds_cross(T lo, std::type_identity_t<T> hi) noexcept {
    return lo > hi;
}
[[nodiscard]] inline bool clamp_bounds_cross(float lo, float hi) noexcept {
    return std::isnan(lo) || std::isnan(hi) || lo > hi;
}

// Whether a stored value lies outside [lo, hi], as in a restored document.
template <ClampedCount T>
[[nodiscard]] constexpr bool outside_clamp(T value, std::type_identity_t<T> lo, std::type_identity_t<T> hi) noexcept {
    return value < lo || value > hi;
}
[[nodiscard]] inline bool outside_clamp(float value, float lo, float hi) noexcept {
    return std::isnan(value) || value < lo || value > hi;
}

// An exact signed sum of 64-bit terms: the wraps past the 64-bit range are counted, not lost.
class WideSum {
public:
    constexpr WideSum() noexcept = default;
    constexpr explicit WideSum(std::int64_t start) noexcept : low_(start) {}

    constexpr void add(std::int64_t term) noexcept {
        if (__builtin_add_overflow(low_, term, &low_)) {
            wraps_ += term > 0 ? 1 : -1;
        }
    }
    constexpr void subtract(std::int64_t term) noexcept {
        if (__builtin_sub_overflow(low_, term, &low_)) {
            wraps_ += term < 0 ? 1 : -1;
        }
    }
    constexpr void accumulate(std::int64_t term, bool negate) noexcept {
        if (negate) {
            subtract(term);
        } else {
            add(term);
        }
    }
    [[nodiscard]] constexpr std::int64_t clamp(std::int64_t lo, std::int64_t hi) const noexcept {
        if (wraps_ != 0) {
            return wraps_ > 0 ? hi : lo;
        }
        return std::min(std::max(low_, lo), hi);
    }

private:
    std::int64_t low_   = 0;
    std::int64_t wraps_ = 0;
};

// `target + delta` (or `- delta`) with no wrap, then moved into [lo, hi].
template <ClampedCount T>
[[nodiscard]] constexpr T clamped_add(T target,
                                      std::type_identity_t<T> delta,
                                      std::type_identity_t<T> lo,
                                      std::type_identity_t<T> hi,
                                      bool /*has_min*/,
                                      bool negate = false) noexcept {
    WideSum sum(clamp_units(target));
    sum.accumulate(clamp_units(delta), negate);
    return from_clamp_units<T>(sum.clamp(clamp_units(lo), clamp_units(hi)));
}

// The exact pending value of each clamped field cell that received `+=` or `-=` in this
// activation. Each write stores the projection of the exact value, so a read needs no
// settle; settle() ends the activation. Assign-like writes forget() their cell.
template <typename Entity, typename T>
class ClampedSums {
public:
    void add(Entity entity, T& target, T delta, T lo, T hi, bool has_min) {
        merge(entity, target, delta, lo, hi, has_min, false);
    }
    void subtract(Entity entity, T& target, T delta, T lo, T hi, bool has_min) {
        merge(entity, target, delta, lo, hi, has_min, true);
    }

    // The cell's value was replaced: its next delta starts from the stored value.
    void forget(Entity entity) noexcept {
        if (used_.empty()) {
            return;
        }
        if (auto* slot = find(entity); slot != nullptr) {
            slot->fresh = true;
        }
    }

    // Drops every pending value; returns how many there were.
    std::size_t settle() noexcept {
        const auto count = used_.size();
        for (const auto index : used_) {
            slots_[index].used = false;
        }
        used_.clear();
        return count;
    }

    // The deltas merged since the last call.
    std::size_t take_merges() noexcept {
        return std::exchange(merges_, 0);
    }

private:
    using Exact = std::conditional_t<std::is_same_v<T, float>, reduce::Sum<float>, WideSum>;

    struct Slot {
        Entity entity{};
        Exact exact{};
        bool used  = false;
        bool fresh = false;
    };

    static Exact start(T value) {
        if constexpr (std::is_same_v<T, float>) {
            Exact exact;
            exact.add(value);
            return exact;
        } else {
            return Exact(clamp_units(value));
        }
    }

    static T project(const Exact& exact, T lo, T hi, bool has_min) {
        if constexpr (std::is_same_v<T, float>) {
            return clamp_field(exact.value(), lo, hi, has_min);
        } else {
            return from_clamp_units<T>(exact.clamp(clamp_units(lo), clamp_units(hi)));
        }
    }

    void merge(Entity entity, T& target, T delta, T lo, T hi, bool has_min, bool negate) {
        ++merges_;
        auto& slot = claim(entity);
        if (slot.fresh) {
            slot.exact = start(target);
            slot.fresh = false;
        }
        if constexpr (std::is_same_v<T, float>) {
            slot.exact.add(negate ? -delta : delta);
        } else {
            slot.exact.accumulate(clamp_units(delta), negate);
        }
        target = project(slot.exact, lo, hi, has_min);
    }

    [[nodiscard]] std::size_t home(Entity entity) const noexcept {
        const auto hash = static_cast<std::uint64_t>(std::hash<Entity>{}(entity)) * 0x9E3779B97F4A7C15ULL;
        return static_cast<std::size_t>(hash >> 32U) & (slots_.size() - 1U);
    }

    Slot* find(Entity entity) noexcept {
        for (auto index = home(entity);; index = (index + 1U) & (slots_.size() - 1U)) {
            auto& slot = slots_[index];
            if (!slot.used) {
                return nullptr;
            }
            if (slot.entity == entity) {
                return &slot;
            }
        }
    }

    Slot& claim(Entity entity) {
        if ((used_.size() + 1U) * 2U > slots_.size()) {
            grow();
        }
        for (auto index = home(entity);; index = (index + 1U) & (slots_.size() - 1U)) {
            auto& slot = slots_[index];
            if (slot.used && slot.entity == entity) {
                return slot;
            }
            if (!slot.used) {
                slot = Slot{.entity = entity, .exact = {}, .used = true, .fresh = true};
                used_.push_back(index);
                return slot;
            }
        }
    }

    void grow() {
        auto old = std::exchange(slots_, std::vector<Slot>(std::max<std::size_t>(16U, slots_.size() * 2U)));
        used_.clear();
        for (auto& slot : old) {
            if (slot.used) {
                auto& moved = claim(slot.entity);
                moved       = slot;
            }
        }
    }

    std::vector<Slot> slots_;
    std::vector<std::size_t> used_;
    std::size_t merges_ = 0;
};

// The address of one component of an accumulated field, for AccumulatedDeltas::rebase.
[[nodiscard]] inline float* accumulation_cell(float& field, std::uint8_t /*component*/) noexcept {
    return &field;
}
[[nodiscard]] inline float* accumulation_cell(Vector2& field, std::uint8_t component) noexcept {
    return component == 0U ? &field.x : &field.y;
}
[[nodiscard]] inline float* accumulation_cell(Vector3& field, std::uint8_t component) noexcept {
    switch (component) {
        case 0U:
            return &field.x;
        case 1U:
            return &field.y;
        default:
            return &field.z;
    }
}

namespace stdlib::math {

[[nodiscard]] constexpr float lerp(float a, float b, float t) noexcept {
    return a + ((b - a) * t);
}
[[nodiscard]] constexpr float clamp(float x, float lo, float hi) noexcept {
    if (x < lo) {
        return lo;
    }
    if (x > hi) {
        return hi;
    }
    return x;
}
[[nodiscard]] constexpr float abs(float v) noexcept {
    return (v < 0.0F) ? -v : v;
}
[[nodiscard]] constexpr float min(float a, float b) noexcept {
    return reduce::min(a, b);
}
[[nodiscard]] constexpr float max(float a, float b) noexcept {
    return reduce::max(a, b);
}
[[nodiscard]] constexpr Duration min(Duration a, Duration b) noexcept {
    return reduce::min(a, b);
}
[[nodiscard]] constexpr Duration max(Duration a, Duration b) noexcept {
    return reduce::max(a, b);
}
[[nodiscard]] float sqrt(float v) noexcept;
[[nodiscard]] constexpr float radians(float degrees) noexcept {
    return degrees * (std::numbers::pi_v<float> / 180.0F);
}
[[nodiscard]] constexpr float degrees(float radians) noexcept {
    return radians * (180.0F / std::numbers::pi_v<float>);
}
[[nodiscard]] float sin(float a) noexcept;
[[nodiscard]] float cos(float a) noexcept;
[[nodiscard]] float atan2(float y, float x) noexcept;
[[nodiscard]] int floor(float v) noexcept;
[[nodiscard]] int ceil(float v) noexcept;
[[nodiscard]] int round(float v) noexcept;
[[nodiscard]] float pow(float base, float exp) noexcept;

namespace vec2 {
[[nodiscard]] float length(Vector2 v) noexcept;
[[nodiscard]] Vector2 normalize(Vector2 v) noexcept;
[[nodiscard]] constexpr float dot(Vector2 a, Vector2 b) noexcept {
    return (a.x * b.x) + (a.y * b.y);
}
[[nodiscard]] constexpr Vector2 lerp(Vector2 a, Vector2 b, float t) noexcept {
    return Vector2{.x = stdlib::math::lerp(a.x, b.x, t), .y = stdlib::math::lerp(a.y, b.y, t)};
}
[[nodiscard]] float distance(Vector2 a, Vector2 b) noexcept;
[[nodiscard]] float angle(Vector2 v) noexcept;
[[nodiscard]] constexpr Vector2 clamp(Vector2 v, Vector2 lo, Vector2 hi) noexcept {
    return Vector2{.x = stdlib::math::clamp(v.x, lo.x, hi.x), .y = stdlib::math::clamp(v.y, lo.y, hi.y)};
}
[[nodiscard]] Vector2 rotate(Vector2 v, float angle) noexcept;
}  // namespace vec2

namespace vec3 {
[[nodiscard]] float length(Vector3 v) noexcept;
[[nodiscard]] Vector3 normalize(Vector3 v) noexcept;
[[nodiscard]] constexpr float dot(Vector3 a, Vector3 b) noexcept {
    return (a.x * b.x) + (a.y * b.y) + (a.z * b.z);
}
[[nodiscard]] constexpr Vector3 cross(Vector3 a, Vector3 b) noexcept {
    return Vector3{
        .x = (a.y * b.z) - (a.z * b.y),
        .y = (a.z * b.x) - (a.x * b.z),
        .z = (a.x * b.y) - (a.y * b.x),
    };
}
[[nodiscard]] constexpr Vector3 lerp(Vector3 a, Vector3 b, float t) noexcept {
    return Vector3{
        .x = stdlib::math::lerp(a.x, b.x, t),
        .y = stdlib::math::lerp(a.y, b.y, t),
        .z = stdlib::math::lerp(a.z, b.z, t),
    };
}
[[nodiscard]] float distance(Vector3 a, Vector3 b) noexcept;
[[nodiscard]] constexpr Vector3 reflect(Vector3 v, Vector3 normal) noexcept {
    const float scale = 2.0F * dot(v, normal);
    return Vector3{
        .x = v.x - (scale * normal.x),
        .y = v.y - (scale * normal.y),
        .z = v.z - (scale * normal.z),
    };
}
[[nodiscard]] constexpr Vector3 clamp(Vector3 v, Vector3 lo, Vector3 hi) noexcept {
    return Vector3{
        .x = stdlib::math::clamp(v.x, lo.x, hi.x),
        .y = stdlib::math::clamp(v.y, lo.y, hi.y),
        .z = stdlib::math::clamp(v.z, lo.z, hi.z),
    };
}
[[nodiscard]] Vector3 rotate(Vector3 v, Vector3 axis, float angle) noexcept;
}  // namespace vec3

namespace quat {
[[nodiscard]] constexpr Quat identity() noexcept {
    return Quat{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
}
[[nodiscard]] Quat from_euler(float pitch, float yaw, float roll) noexcept;
[[nodiscard]] Quat from_axis_angle(Vector3 axis, float angle) noexcept;
[[nodiscard]] Vector3 forward(Quat q) noexcept;
[[nodiscard]] Vector3 right(Quat q) noexcept;
[[nodiscard]] Vector3 up(Quat q) noexcept;
[[nodiscard]] Vector3 rotate(Quat q, Vector3 v) noexcept;
[[nodiscard]] Quat slerp(Quat a, Quat b, float t) noexcept;
[[nodiscard]] constexpr Quat multiply(Quat a, Quat b) noexcept {
    return Quat{
        .x = (a.w * b.x) + (a.x * b.w) + (a.y * b.z) - (a.z * b.y),
        .y = (a.w * b.y) - (a.x * b.z) + (a.y * b.w) + (a.z * b.x),
        .z = (a.w * b.z) + (a.x * b.y) - (a.y * b.x) + (a.z * b.w),
        .w = (a.w * b.w) - (a.x * b.x) - (a.y * b.y) - (a.z * b.z),
    };
}
[[nodiscard]] Quat inverse(Quat q) noexcept;
[[nodiscard]] Quat normalize(Quat value) noexcept;
[[nodiscard]] constexpr float dot(Quat a, Quat b) noexcept {
    return (a.x * b.x) + (a.y * b.y) + (a.z * b.z) + (a.w * b.w);
}
[[nodiscard]] Quat compose(Quat outer, Quat inner) noexcept;
[[nodiscard]] Quat rotate_local(Quat current, Quat delta) noexcept;
[[nodiscard]] Quat rotate_world(Quat current, Quat delta) noexcept;
[[nodiscard]] bool same_rotation(Quat a, Quat b, float tolerance) noexcept;
}  // namespace quat

}  // namespace stdlib::math

namespace stdlib::random {

struct Rng {
    int state{};
};

struct Uniform {
    float lo{};
    float hi{};
};

struct UniformInt {
    int lo{};
    int hi{};
};

struct Normal {
    float mean{};
    float stddev{};
};

[[nodiscard]] Rng seeded(int s) noexcept;
[[nodiscard]] Uniform uniform(float lo, float hi) noexcept;
[[nodiscard]] UniformInt uniform_int(int lo, int hi) noexcept;
[[nodiscard]] Normal normal(float mean, float stddev) noexcept;
[[nodiscard]] Rng advance(Rng rng) noexcept;
[[nodiscard]] float sample(Rng rng, Uniform dist) noexcept;
[[nodiscard]] int sample_int(Rng rng, UniformInt dist) noexcept;
[[nodiscard]] float sample_normal(Rng rng, Normal dist) noexcept;
[[nodiscard]] bool chance(Rng rng, float p) noexcept;
[[nodiscard]] CactusColor palette_color(int index) noexcept;

}  // namespace stdlib::random

}  // namespace cactus::runtime

#include "common/cell_tables.hpp"
