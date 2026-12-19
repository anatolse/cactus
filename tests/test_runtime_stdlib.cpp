// NOLINTBEGIN(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity,bugprone-unchecked-optional-access)
// -- Catch2 assertion macros intentionally expand through do-while and expression decomposition.
#include "common/cactus_runtime.hpp"

#include "backends/cpp-entt/runtime.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <numbers>
#include <optional>
#include <random>
#include <span>
#include <sstream>
#include <vector>

using namespace cactus::runtime;

namespace fs = std::filesystem;

namespace {

constexpr auto kConstexprScalarLerp = stdlib::math::lerp(0.0F, 10.0F, 0.5F);
constexpr auto kConstexprVec2Lerp =
    stdlib::math::vec2::lerp(Vector2{.x = 0.0F, .y = 0.0F}, Vector2{.x = 10.0F, .y = 20.0F}, 0.25F);
constexpr auto kConstexprVec3Cross =
    stdlib::math::vec3::cross(Vector3{.x = 1.0F, .y = 0.0F, .z = 0.0F}, Vector3{.x = 0.0F, .y = 1.0F, .z = 0.0F});
constexpr auto kConstexprVec2Clamp    = stdlib::math::vec2::clamp(Vector2{.x = 15.0F, .y = -5.0F},
                                                                  Vector2{.x = 0.0F, .y = 0.0F},
                                                                  Vector2{.x = 10.0F, .y = 10.0F});
constexpr auto kConstexprVec3Clamp    = stdlib::math::vec3::clamp(Vector3{.x = 15.0F, .y = -5.0F, .z = 2.0F},
                                                                  Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F},
                                                                  Vector3{.x = 10.0F, .y = 10.0F, .z = 10.0F});
constexpr auto kConstexprQuatIdentity = stdlib::math::quat::identity();
constexpr auto kConstexprQuatMultiply = stdlib::math::quat::multiply(kConstexprQuatIdentity, kConstexprQuatIdentity);

static_assert(kConstexprScalarLerp == 5.0F);
static_assert(kConstexprVec2Lerp.x == 2.5F);
static_assert(kConstexprVec2Lerp.y == 5.0F);
static_assert(kConstexprVec3Cross.z == 1.0F);
static_assert(kConstexprVec2Clamp.x == 10.0F);
static_assert(kConstexprVec2Clamp.y == 0.0F);
static_assert(kConstexprVec3Clamp.z == 2.0F);
static_assert(kConstexprQuatMultiply.w == 1.0F);
static_assert(noexcept(stdlib::math::lerp(0.0F, 1.0F, 0.5F)));
static_assert(noexcept(stdlib::math::clamp(0.0F, 0.0F, 1.0F)));
static_assert(noexcept(stdlib::math::vec2::dot(Vector2{.x = 1.0F, .y = 0.0F}, Vector2{.x = 0.0F, .y = 1.0F})));
static_assert(noexcept(stdlib::math::vec2::clamp(Vector2{.x = 0.0F, .y = 0.0F},
                                                 Vector2{.x = 0.0F, .y = 0.0F},
                                                 Vector2{.x = 1.0F, .y = 1.0F})));
static_assert(noexcept(stdlib::math::vec3::cross(Vector3{.x = 1.0F, .y = 0.0F, .z = 0.0F},
                                                 Vector3{.x = 0.0F, .y = 1.0F, .z = 0.0F})));
static_assert(noexcept(stdlib::math::vec3::reflect(Vector3{.x = 1.0F, .y = -1.0F, .z = 0.0F},
                                                   Vector3{.x = 0.0F, .y = 1.0F, .z = 0.0F})));
static_assert(noexcept(stdlib::math::vec3::clamp(Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F},
                                                 Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F},
                                                 Vector3{.x = 1.0F, .y = 1.0F, .z = 1.0F})));
static_assert(noexcept(stdlib::math::quat::identity()));
static_assert(noexcept(stdlib::math::quat::multiply(kConstexprQuatIdentity, kConstexprQuatIdentity)));

fs::path repo_root() {
    return {CACTUS_TEST_SOURCE_DIR};
}

std::string read_text_file(const fs::path& path) {
    std::ifstream ifs(path);
    std::ostringstream buffer;
    buffer << ifs.rdbuf();
    return buffer.str();
}

}  // namespace

TEST_CASE("Runtime stdlib: scalar and vector math helpers behave correctly", "[runtime][stdlib][math]") {
    CHECK(stdlib::math::lerp(0.0F, 10.0F, 0.5F) == Catch::Approx(5.0F));
    CHECK(stdlib::math::clamp(15.0F, 0.0F, 10.0F) == Catch::Approx(10.0F));
    CHECK(stdlib::math::abs(-3.5F) == Catch::Approx(3.5F));
    CHECK(stdlib::math::min(2.0F, 5.0F) == Catch::Approx(2.0F));
    CHECK(stdlib::math::max(2.0F, 5.0F) == Catch::Approx(5.0F));
    CHECK(stdlib::math::sqrt(25.0F) == Catch::Approx(5.0F));
    CHECK(stdlib::math::sin(0.0F) == Catch::Approx(0.0F));
    CHECK(stdlib::math::cos(0.0F) == Catch::Approx(1.0F));
    CHECK(stdlib::math::atan2(1.0F, 0.0F) == Catch::Approx(1.5707963F));
    CHECK(stdlib::math::floor(3.7F) == 3);
    CHECK(stdlib::math::ceil(3.2F) == 4);
    CHECK(stdlib::math::round(3.6F) == 4);
    CHECK(stdlib::math::pow(2.0F, 3.0F) == Catch::Approx(8.0F));
    CHECK(stdlib::math::radians(180.0F) == Catch::Approx(3.14159265F));
    CHECK(stdlib::math::degrees(std::numbers::pi_v<float> * 0.5F) == Catch::Approx(90.0F));

    CHECK(stdlib::math::vec2::length(Vector2{3.0F, 4.0F}) == Catch::Approx(5.0F));
    const auto norm2 = stdlib::math::vec2::normalize(Vector2{.x = 3.0F, .y = 4.0F});
    CHECK(norm2.x == Catch::Approx(0.6F));
    CHECK(norm2.y == Catch::Approx(0.8F));
    CHECK(stdlib::math::vec2::normalize(Vector2{0.0F, 0.0F}).x == Catch::Approx(0.0F));
    CHECK(stdlib::math::vec2::dot(Vector2{1.0F, 0.0F}, Vector2{0.0F, 1.0F}) == Catch::Approx(0.0F));
    const auto lerp2 = stdlib::math::vec2::lerp(Vector2{.x = 0.0F, .y = 0.0F}, Vector2{.x = 10.0F, .y = 10.0F}, 0.5F);
    CHECK(lerp2.x == Catch::Approx(5.0F));
    CHECK(lerp2.y == Catch::Approx(5.0F));
    CHECK(stdlib::math::vec2::distance(Vector2{1.0F, 2.0F}, Vector2{4.0F, 6.0F}) == Catch::Approx(5.0F));
    CHECK(stdlib::math::vec2::angle(Vector2{0.0F, 1.0F}) == Catch::Approx(1.5707963F));
    const auto clamped2 = stdlib::math::vec2::clamp(
        Vector2{.x = 15.0F, .y = -5.0F}, Vector2{.x = 0.0F, .y = 0.0F}, Vector2{.x = 10.0F, .y = 10.0F});
    CHECK(clamped2.x == Catch::Approx(10.0F));
    CHECK(clamped2.y == Catch::Approx(0.0F));
    const auto rotated2 = stdlib::math::vec2::rotate(Vector2{.x = 1.0F, .y = 0.0F}, std::numbers::pi_v<float> / 2.0F);
    CHECK(rotated2.x == Catch::Approx(0.0F).margin(1e-5));
    CHECK(rotated2.y == Catch::Approx(1.0F));

    CHECK(stdlib::math::vec3::length(Vector3{1.0F, 2.0F, 2.0F}) == Catch::Approx(3.0F));
    const auto norm3 = stdlib::math::vec3::normalize(Vector3{.x = 0.0F, .y = 3.0F, .z = 4.0F});
    CHECK(norm3.y == Catch::Approx(0.6F));
    CHECK(norm3.z == Catch::Approx(0.8F));
    CHECK(stdlib::math::vec3::dot(Vector3{1.0F, 2.0F, 3.0F}, Vector3{4.0F, -5.0F, 6.0F}) == Catch::Approx(12.0F));
    CHECK(stdlib::math::vec3::cross(Vector3{1.0F, 0.0F, 0.0F}, Vector3{0.0F, 1.0F, 0.0F}).z == Catch::Approx(1.0F));
    const auto lerp3 = stdlib::math::vec3::lerp(
        Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F}, Vector3{.x = 2.0F, .y = 4.0F, .z = 6.0F}, 0.5F);
    CHECK(lerp3.x == Catch::Approx(1.0F));
    CHECK(lerp3.y == Catch::Approx(2.0F));
    CHECK(lerp3.z == Catch::Approx(3.0F));
    CHECK(stdlib::math::vec3::distance(Vector3{1.0F, 2.0F, 3.0F}, Vector3{4.0F, 6.0F, 3.0F}) == Catch::Approx(5.0F));
    const auto reflected = stdlib::math::vec3::reflect(Vector3{.x = 1.0F, .y = -1.0F, .z = 0.0F},
                                                       Vector3{.x = 0.0F, .y = 1.0F, .z = 0.0F});
    CHECK(reflected.x == Catch::Approx(1.0F));
    CHECK(reflected.y == Catch::Approx(1.0F));
    const auto clamped3 = stdlib::math::vec3::clamp(Vector3{.x = 15.0F, .y = -5.0F, .z = 2.0F},
                                                    Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F},
                                                    Vector3{.x = 10.0F, .y = 10.0F, .z = 10.0F});
    CHECK(clamped3.x == Catch::Approx(10.0F));
    CHECK(clamped3.y == Catch::Approx(0.0F));
    CHECK(clamped3.z == Catch::Approx(2.0F));
    const auto rotated3 = stdlib::math::vec3::rotate(Vector3{.x = 1.0F, .y = 0.0F, .z = 0.0F},
                                                     Vector3{.x = 0.0F, .y = 0.0F, .z = 1.0F},
                                                     std::numbers::pi_v<float> / 2.0F);
    CHECK(rotated3.x == Catch::Approx(0.0F).margin(1e-5));
    CHECK(rotated3.y == Catch::Approx(1.0F));
    CHECK(rotated3.z == Catch::Approx(0.0F).margin(1e-5));
    const auto rotated3_nonunit_axis = stdlib::math::vec3::rotate(Vector3{.x = 1.0F, .y = 0.0F, .z = 0.0F},
                                                                  Vector3{.x = 0.0F, .y = 0.0F, .z = 5.0F},
                                                                  std::numbers::pi_v<float> / 2.0F);
    CHECK(rotated3_nonunit_axis.x == Catch::Approx(rotated3.x).margin(1e-5));
    CHECK(rotated3_nonunit_axis.y == Catch::Approx(rotated3.y));
    CHECK(rotated3_nonunit_axis.z == Catch::Approx(rotated3.z).margin(1e-5));
}

TEST_CASE("Runtime stdlib: global-namespace vec2/vec3 splat constructors match component form",
          "[runtime][stdlib][vector-expressions]") {
    const auto splat2 = vec2(2.5F);
    CHECK(splat2.x == Catch::Approx(2.5F));
    CHECK(splat2.y == Catch::Approx(2.5F));
    CHECK((splat2.x == vec2(2.5F, 2.5F).x && splat2.y == vec2(2.5F, 2.5F).y));

    const auto splat3 = vec3(4.0F);
    CHECK(splat3.x == Catch::Approx(4.0F));
    CHECK(splat3.y == Catch::Approx(4.0F));
    CHECK(splat3.z == Catch::Approx(4.0F));
    CHECK((splat3.x == vec3(4.0F, 4.0F, 4.0F).x && splat3.z == vec3(4.0F, 4.0F, 4.0F).z));
}

TEST_CASE("Runtime stdlib: global-namespace vec2/vec3 component constructors",
          "[runtime][stdlib][vector-expressions]") {
    const auto v2 = vec2(3.0F, 4.0F);
    CHECK(v2.x == Catch::Approx(3.0F));
    CHECK(v2.y == Catch::Approx(4.0F));

    const auto v3 = vec3(1.0F, 2.0F, 3.0F);
    CHECK(v3.x == Catch::Approx(1.0F));
    CHECK(v3.y == Catch::Approx(2.0F));
    CHECK(v3.z == Catch::Approx(3.0F));
}

TEST_CASE("Runtime stdlib: angle conversion matches the stdlib declarations", "[runtime][stdlib][math]") {
    static_assert(stdlib::math::radians(0.0F) == 0.0F);
    CHECK(stdlib::math::radians(40.0F) == Catch::Approx(0.6981317F));
    CHECK(stdlib::math::degrees(stdlib::math::radians(123.0F)) == Catch::Approx(123.0F));
    const auto math_source = read_text_file(repo_root() / "stdlib" / "std" / "math.cactus");
    CHECK(math_source.contains("pub extern func radians(degrees: float) float"));
    CHECK(math_source.contains("pub extern func degrees(radians: float) float"));
}

TEST_CASE("Runtime stdlib: vec2/vec3 scalar multiply is commutative via reachable raymath + global operators",
          "[runtime][stdlib][vector-expressions]") {
    const auto a2 = vec2(2.0F, 3.0F) * 2.0F;  // raymath.h's vector-first operator*
    const auto b2 = 2.0F * vec2(2.0F, 3.0F);  // this header's scalar-first operator*
    CHECK(a2.x == Catch::Approx(b2.x));
    CHECK(a2.y == Catch::Approx(b2.y));
    CHECK(a2.x == Catch::Approx(4.0F));
    CHECK(a2.y == Catch::Approx(6.0F));

    const auto a3 = vec3(1.0F, 2.0F, 3.0F) * 3.0F;
    const auto b3 = 3.0F * vec3(1.0F, 2.0F, 3.0F);
    CHECK(a3.x == Catch::Approx(b3.x));
    CHECK(a3.y == Catch::Approx(b3.y));
    CHECK(a3.z == Catch::Approx(b3.z));
}

TEST_CASE("Runtime stdlib: vec2/vec3 component-wise multiply via raymath is not a dot product",
          "[runtime][stdlib][vector-expressions]") {
    const auto product2 = vec2(2.0F, 3.0F) * vec2(4.0F, 5.0F);  // raymath.h's component-wise operator*
    CHECK(product2.x == Catch::Approx(8.0F));
    CHECK(product2.y == Catch::Approx(15.0F));

    const auto product3 = vec3(1.0F, 2.0F, 3.0F) * vec3(4.0F, 5.0F, 6.0F);
    CHECK(product3.x == Catch::Approx(4.0F));
    CHECK(product3.y == Catch::Approx(10.0F));
    CHECK(product3.z == Catch::Approx(18.0F));
}

TEST_CASE("Runtime stdlib: vec2/vec3 add/subtract/divide and compound-assignment forms are reachable",
          "[runtime][stdlib][vector-expressions]") {
    auto sum2 = vec2(1.0F, 2.0F) + vec2(3.0F, 4.0F);
    CHECK(sum2.x == Catch::Approx(4.0F));
    CHECK(sum2.y == Catch::Approx(6.0F));
    sum2 -= vec2(1.0F, 1.0F);
    CHECK(sum2.x == Catch::Approx(3.0F));
    CHECK(sum2.y == Catch::Approx(5.0F));
    sum2 *= 2.0F;
    CHECK(sum2.x == Catch::Approx(6.0F));
    CHECK(sum2.y == Catch::Approx(10.0F));
    sum2 /= 2.0F;
    CHECK(sum2.x == Catch::Approx(3.0F));
    CHECK(sum2.y == Catch::Approx(5.0F));

    auto sum3 = vec3(1.0F, 2.0F, 3.0F) + vec3(1.0F, 1.0F, 1.0F);
    sum3 -= vec3(0.0F, 1.0F, 2.0F);
    sum3 *= 2.0F;
    sum3 /= 2.0F;
    CHECK(sum3.x == Catch::Approx(2.0F));
    CHECK(sum3.y == Catch::Approx(2.0F));
    CHECK(sum3.z == Catch::Approx(2.0F));
}

TEST_CASE("Runtime stdlib: color_from_components keeps every channel as given",
          "[runtime][stdlib][vector-expressions]") {
    const CactusColor red = color_from_components(1.0F, 0.0F, 0.0F, 1.0F);
    CHECK(red.r == 1.0F);
    CHECK(red.g == 0.0F);
    CHECK(red.b == 0.0F);
    CHECK(red.a == 1.0F);

    const CactusColor wide = color_from_components(1.5F, -0.2F, 0.0F, 1.0F);
    CHECK(wide.r == 1.5F);
    CHECK(wide.g == -0.2F);
}

TEST_CASE("Runtime stdlib: color_from_bytes gives each channel its byte over 255",
          "[runtime][stdlib][vector-expressions]") {
    constexpr CactusColor gray = color_from_bytes(128, 0, 255, 64);
    STATIC_CHECK(gray.r == 128.0F / 255.0F);
    STATIC_CHECK(gray.g == 0.0F);
    STATIC_CHECK(gray.b == 1.0F);
    STATIC_CHECK(gray.a == 64.0F / 255.0F);
}

TEST_CASE("Runtime stdlib: vector and color constructors are usable in constant expressions",
          "[runtime][stdlib][vector-expressions]") {
    static_assert(vec2(1.0F, 2.0F).y == 2.0F);
    static_assert(vec2(3.0F).x == 3.0F);
    static_assert(vec3(1.0F, 2.0F, 3.0F).z == 3.0F);
    static_assert(vec3(4.0F).y == 4.0F);
    static_assert(cactus::runtime::stdlib::math::quat::identity().w == 1.0F);
    static_assert(color_from_components(1.5F, 0.5F, -0.2F, 1.0F).r == 1.5F);
    static_assert(color_from_components(1.5F, 0.5F, -0.2F, 1.0F).b == -0.2F);
    static_assert(color_from_bytes(255, 0, 0, 255).r == 1.0F);
    static_assert(noexcept(vec2(0.0F, 0.0F)) && noexcept(vec3(0.0F)));
}

TEST_CASE("Runtime stdlib: color operators compute each channel as one float operation with no clamp",
          "[runtime][stdlib][vector-expressions]") {
    const CactusColor a = color_from_components(0.2F, 0.4F, 0.6F, 1.0F);
    const CactusColor b = color_from_components(0.1F, 0.9F, 0.1F, 0.5F);

    const CactusColor sum = a + b;
    CHECK(sum.r == 0.2F + 0.1F);
    CHECK(sum.g == 0.4F + 0.9F);
    CHECK(sum.a == 1.5F);

    const CactusColor diff = a - b;
    CHECK(diff.g == 0.4F - 0.9F);
    CHECK(diff.g < 0.0F);

    const CactusColor scaled_right = a * 3.0F;
    const CactusColor scaled_left  = 3.0F * a;
    CHECK(scaled_right.b == 0.6F * 3.0F);
    CHECK(scaled_left.b == scaled_right.b);
    CHECK(scaled_right.a == 3.0F);

    const CactusColor divided = a / 0.5F;
    CHECK(divided.r == 0.2F / 0.5F);

    // Component-wise, not a dot product: each channel multiplies independently.
    const CactusColor product = a * b;
    CHECK(product.g == 0.4F * 0.9F);
    CHECK(product.a == 0.5F);
}

TEST_CASE("Runtime stdlib: color arithmetic keeps intermediate values above one",
          "[runtime][stdlib][vector-expressions]") {
    constexpr CactusColor kWhite = color_from_bytes(255, 255, 255, 255);
    const CactusColor doubled    = kWhite * 2.0F;
    CHECK(doubled.r == 2.0F);
    CHECK(doubled.a == 2.0F);
    const CactusColor back = doubled * 0.5F;
    CHECK(back.r == 1.0F);
    CHECK(back.g == 1.0F);

    const CactusColor black = color_from_bytes(0, 0, 0, 255);
    const CactusColor blend = kWhite + (black - kWhite) * 0.5F;
    CHECK(blend.r == 0.5F);
    CHECK(blend.a == 1.0F);
}

TEST_CASE("Runtime stdlib: to_raylib_color clamps, scales and rounds each channel once, NaN to zero",
          "[runtime][stdlib][vector-expressions]") {
    constexpr Color bytes = to_raylib_color(
        CactusColor{.r = 1.5F, .g = -0.2F, .b = 0.5F, .a = std::numeric_limits<float>::quiet_NaN()});
    STATIC_CHECK(bytes.r == 255);
    STATIC_CHECK(bytes.g == 0);
    STATIC_CHECK(bytes.b == 128);
    STATIC_CHECK(bytes.a == 0);
    CHECK(to_raylib_color(color_from_components(0.3F, 0.25F, 0.75F, 0.1F)).r == 77);
    CHECK(to_raylib_color(color_from_components(0.3F, 0.25F, 0.75F, 0.1F)).g == std::lround(0.25F * 255.0F));
    CHECK(to_raylib_color(color_from_components(0.3F, 0.25F, 0.75F, 0.1F)).b == std::lround(0.75F * 255.0F));
    CHECK(to_raylib_color(color_from_bytes(12, 34, 56, 78)).b == 56);
}

TEST_CASE("Runtime stdlib: a 0.99 alpha fade per frame reaches below 0.0001",
          "[runtime][stdlib][vector-expressions]") {
    CactusColor faded = color_from_bytes(255, 255, 255, 255);
    for (int frame = 0; frame < 1000; ++frame) {
        faded = color_from_components(faded.r, faded.g, faded.b, faded.a * 0.99F);
    }
    CHECK(faded.a < 0.0001F);
    CHECK(faded.a > 0.0F);
}

TEST_CASE("Runtime stdlib: quaternion helpers behave correctly", "[runtime][stdlib][quat]") {
    const auto identity = stdlib::math::quat::identity();
    CHECK(identity.x == Catch::Approx(0.0F));
    CHECK(identity.y == Catch::Approx(0.0F));
    CHECK(identity.z == Catch::Approx(0.0F));
    CHECK(identity.w == Catch::Approx(1.0F));

    const auto forward = stdlib::math::quat::forward(identity);
    CHECK(forward.x == Catch::Approx(0.0F));
    CHECK(forward.y == Catch::Approx(0.0F));
    CHECK(forward.z == Catch::Approx(-1.0F));

    const auto right = stdlib::math::quat::right(identity);
    CHECK(right.x == Catch::Approx(1.0F));
    CHECK(right.y == Catch::Approx(0.0F));
    CHECK(right.z == Catch::Approx(0.0F));

    const auto up = stdlib::math::quat::up(identity);
    CHECK(up.x == Catch::Approx(0.0F));
    CHECK(up.y == Catch::Approx(1.0F));
    CHECK(up.z == Catch::Approx(0.0F));

    const auto axis_angle =
        stdlib::math::quat::from_axis_angle(Vector3{.x = 0.0F, .y = 1.0F, .z = 0.0F}, std::numbers::pi_v<float>);
    const auto rotated = stdlib::math::quat::rotate(identity, Vector3{.x = 1.0F, .y = 0.0F, .z = 0.0F});
    CHECK(rotated.x == Catch::Approx(1.0F));
    CHECK(rotated.y == Catch::Approx(0.0F));
    CHECK(rotated.z == Catch::Approx(0.0F));

    const auto halfway = stdlib::math::quat::slerp(identity, axis_angle, 0.5F);
    CHECK(halfway.w != Catch::Approx(identity.w));

    const auto combined = stdlib::math::quat::multiply(identity, axis_angle);
    CHECK(combined.w == Catch::Approx(axis_angle.w));

    const auto inv = stdlib::math::quat::inverse(identity);
    CHECK(inv.x == Catch::Approx(0.0F));
    CHECK(inv.y == Catch::Approx(0.0F));
    CHECK(inv.z == Catch::Approx(0.0F));
    CHECK(inv.w == Catch::Approx(1.0F));
}

TEST_CASE("Runtime stdlib: quaternion total-behavior wrappers normalize and handle degenerate inputs",
          "[runtime][stdlib][quat]") {
    constexpr Quat kZeroQuat{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 0.0F};
    const auto identity = stdlib::math::quat::identity();

    SECTION("inverse of the zero quaternion returns identity") {
        const auto inv = stdlib::math::quat::inverse(kZeroQuat);
        CHECK(inv.x == Catch::Approx(identity.x));
        CHECK(inv.y == Catch::Approx(identity.y));
        CHECK(inv.z == Catch::Approx(identity.z));
        CHECK(inv.w == Catch::Approx(identity.w));
    }

    SECTION("slerp normalizes non-unit inputs and takes the shortest path") {
        const Quat non_unit{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 2.0F};
        const auto result = stdlib::math::quat::slerp(non_unit, non_unit, 0.5F);
        const float len_sq =
            (result.x * result.x) + (result.y * result.y) + (result.z * result.z) + (result.w * result.w);
        CHECK(len_sq == Catch::Approx(1.0F));

        const Quat q{.x = 0.0F, .y = 0.0F, .z = 0.7071068F, .w = 0.7071068F};
        const Quat negated_q{.x = -q.x, .y = -q.y, .z = -q.z, .w = -q.w};
        const auto shortest = stdlib::math::quat::slerp(identity, negated_q, 0.5F);
        const auto direct   = stdlib::math::quat::slerp(identity, q, 0.5F);
        CHECK(shortest.x == Catch::Approx(direct.x));
        CHECK(shortest.y == Catch::Approx(direct.y));
        CHECK(shortest.z == Catch::Approx(direct.z));
        CHECK(shortest.w == Catch::Approx(direct.w));
    }

    SECTION("slerp of two zero quaternions returns identity") {
        const auto result = stdlib::math::quat::slerp(kZeroQuat, kZeroQuat, 0.5F);
        CHECK(result.x == Catch::Approx(identity.x));
        CHECK(result.y == Catch::Approx(identity.y));
        CHECK(result.z == Catch::Approx(identity.z));
        CHECK(result.w == Catch::Approx(identity.w));
    }

    SECTION("rotate/forward/right/up normalize a non-unit quaternion input") {
        const Quat non_unit{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 2.0F};

        const auto rotated = stdlib::math::quat::rotate(non_unit, Vector3{.x = 1.0F, .y = 0.0F, .z = 0.0F});
        CHECK(rotated.x == Catch::Approx(1.0F));
        CHECK(rotated.y == Catch::Approx(0.0F));
        CHECK(rotated.z == Catch::Approx(0.0F));

        const auto fwd = stdlib::math::quat::forward(non_unit);
        CHECK(fwd.x == Catch::Approx(0.0F));
        CHECK(fwd.y == Catch::Approx(0.0F));
        CHECK(fwd.z == Catch::Approx(-1.0F));

        const auto rt = stdlib::math::quat::right(non_unit);
        CHECK(rt.x == Catch::Approx(1.0F));
        CHECK(rt.y == Catch::Approx(0.0F));
        CHECK(rt.z == Catch::Approx(0.0F));

        const auto up = stdlib::math::quat::up(non_unit);
        CHECK(up.x == Catch::Approx(0.0F));
        CHECK(up.y == Catch::Approx(1.0F));
        CHECK(up.z == Catch::Approx(0.0F));
    }

    SECTION("from_axis_angle with a zero-length axis returns identity") {
        const auto result = stdlib::math::quat::from_axis_angle(Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F}, 1.5F);
        CHECK(result.x == Catch::Approx(identity.x));
        CHECK(result.y == Catch::Approx(identity.y));
        CHECK(result.z == Catch::Approx(identity.z));
        CHECK(result.w == Catch::Approx(identity.w));
    }
}

TEST_CASE("Runtime stdlib: quaternion new composition/comparison functions", "[runtime][stdlib][quat]") {
    constexpr Quat kZeroQuat{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 0.0F};
    const auto identity = stdlib::math::quat::identity();

    SECTION("normalize scales a non-unit input to unit length and maps zero to identity") {
        const Quat non_unit{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 2.0F};
        const auto normalized = stdlib::math::quat::normalize(non_unit);
        CHECK(normalized.x == Catch::Approx(0.0F));
        CHECK(normalized.y == Catch::Approx(0.0F));
        CHECK(normalized.z == Catch::Approx(0.0F));
        CHECK(normalized.w == Catch::Approx(1.0F));

        const auto zero_normalized = stdlib::math::quat::normalize(kZeroQuat);
        CHECK(zero_normalized.x == Catch::Approx(identity.x));
        CHECK(zero_normalized.y == Catch::Approx(identity.y));
        CHECK(zero_normalized.z == Catch::Approx(identity.z));
        CHECK(zero_normalized.w == Catch::Approx(identity.w));
    }

    SECTION("dot returns the raw unnormalized component dot product") {
        const Quat a{.x = 1.0F, .y = 2.0F, .z = 3.0F, .w = 4.0F};
        const Quat b{.x = 5.0F, .y = 6.0F, .z = 7.0F, .w = 8.0F};
        CHECK(stdlib::math::quat::dot(a, b) == Catch::Approx(70.0F));
    }

    SECTION("compose applies inner first, outer second, and normalizes the result") {
        const auto outer    = stdlib::math::quat::from_axis_angle(Vector3{.x = 0.0F, .y = 1.0F, .z = 0.0F},
                                                                  std::numbers::pi_v<float> / 2.0F);
        const auto inner    = stdlib::math::quat::from_axis_angle(Vector3{.x = 1.0F, .y = 0.0F, .z = 0.0F},
                                                                  std::numbers::pi_v<float> / 4.0F);
        const auto composed = stdlib::math::quat::compose(outer, inner);

        const float len_sq = (composed.x * composed.x) + (composed.y * composed.y) + (composed.z * composed.z) +
                             (composed.w * composed.w);
        CHECK(len_sq == Catch::Approx(1.0F));

        const Vector3 v{.x = 1.0F, .y = 0.5F, .z = -0.25F};
        const auto via_compose = stdlib::math::quat::rotate(composed, v);
        const auto via_nested  = stdlib::math::quat::rotate(outer, stdlib::math::quat::rotate(inner, v));
        CHECK(via_compose.x == Catch::Approx(via_nested.x));
        CHECK(via_compose.y == Catch::Approx(via_nested.y));
        CHECK(via_compose.z == Catch::Approx(via_nested.z));
    }

    SECTION("rotate_local and rotate_world delegate to compose with swapped argument order") {
        const auto current = stdlib::math::quat::from_axis_angle(Vector3{.x = 0.0F, .y = 1.0F, .z = 0.0F},
                                                                 std::numbers::pi_v<float> / 3.0F);
        const auto delta   = stdlib::math::quat::from_axis_angle(Vector3{.x = 1.0F, .y = 0.0F, .z = 0.0F},
                                                                 std::numbers::pi_v<float> / 6.0F);

        const auto local          = stdlib::math::quat::rotate_local(current, delta);
        const auto expected_local = stdlib::math::quat::compose(current, delta);
        CHECK(local.x == Catch::Approx(expected_local.x));
        CHECK(local.y == Catch::Approx(expected_local.y));
        CHECK(local.z == Catch::Approx(expected_local.z));
        CHECK(local.w == Catch::Approx(expected_local.w));

        const auto world          = stdlib::math::quat::rotate_world(current, delta);
        const auto expected_world = stdlib::math::quat::compose(delta, current);
        CHECK(world.x == Catch::Approx(expected_world.x));
        CHECK(world.y == Catch::Approx(expected_world.y));
        CHECK(world.z == Catch::Approx(expected_world.z));
        CHECK(world.w == Catch::Approx(expected_world.w));

        const bool observably_different = (local.x != Catch::Approx(world.x)) || (local.y != Catch::Approx(world.y)) ||
                                          (local.z != Catch::Approx(world.z)) || (local.w != Catch::Approx(world.w));
        CHECK(observably_different);
    }

    SECTION("same_rotation treats q and -q as equal, and rejects a negative tolerance") {
        const auto q = stdlib::math::quat::from_axis_angle(Vector3{.x = 0.0F, .y = 1.0F, .z = 0.0F}, 1.2F);
        const Quat negated_q{.x = -q.x, .y = -q.y, .z = -q.z, .w = -q.w};
        CHECK(stdlib::math::quat::same_rotation(q, negated_q, 0.0001F));
        CHECK_FALSE(stdlib::math::quat::same_rotation(q, negated_q, -0.0001F));

        const auto other = stdlib::math::quat::from_axis_angle(Vector3{.x = 0.0F, .y = 1.0F, .z = 0.0F}, 0.5F);
        CHECK_FALSE(stdlib::math::quat::same_rotation(q, other, 0.0001F));
    }
}

TEST_CASE("Runtime stdlib: Standard UI image fit geometry computes Stretch/Contain/Cover source/dest rects",
          "[runtime][stdlib][ui][render]") {
    constexpr int kStretch = 0;
    constexpr int kContain = 1;
    constexpr int kCover   = 2;

    // Stretch: whole frame maps onto the whole destination, no cropping.
    const auto stretched = entt_backend::compute_image_draw_rects(kStretch,
                                                                  Vector2{.x = 10.0F, .y = 20.0F},
                                                                  Vector2{.x = 50.0F, .y = 25.0F},
                                                                  Vector2{.x = 100.0F, .y = 50.0F},
                                                                  /*frame_index=*/0,
                                                                  /*frame_count=*/1);
    CHECK(stretched.source.x == Catch::Approx(0.0F));
    CHECK(stretched.source.width == Catch::Approx(100.0F));
    CHECK(stretched.dest.x == Catch::Approx(10.0F));
    CHECK(stretched.dest.width == Catch::Approx(50.0F));
    CHECK(stretched.dest.height == Catch::Approx(25.0F));

    // Contain: a 100x50 (2:1) image inside a 40x40 (1:1) box is width-limited
    // (scale 0.4), letterboxed and centered on the taller axis.
    const auto contained = entt_backend::compute_image_draw_rects(kContain,
                                                                  Vector2{.x = 0.0F, .y = 0.0F},
                                                                  Vector2{.x = 40.0F, .y = 40.0F},
                                                                  Vector2{.x = 100.0F, .y = 50.0F},
                                                                  0,
                                                                  1);
    CHECK(contained.source.width == Catch::Approx(100.0F));
    CHECK(contained.source.height == Catch::Approx(50.0F));
    CHECK(contained.dest.width == Catch::Approx(40.0F));
    CHECK(contained.dest.height == Catch::Approx(20.0F));
    CHECK(contained.dest.x == Catch::Approx(0.0F));
    CHECK(contained.dest.y == Catch::Approx(10.0F));  // (40 - 20) / 2

    // Cover: the same 2:1 image filling a 40x40 box crops the source's width
    // down to match the box's aspect ratio (height-limited, scale 0.8),
    // centered horizontally, while the destination fills the whole box.
    const auto covered = entt_backend::compute_image_draw_rects(
        kCover, Vector2{.x = 0.0F, .y = 0.0F}, Vector2{.x = 40.0F, .y = 40.0F}, Vector2{.x = 100.0F, .y = 50.0F}, 0, 1);
    CHECK(covered.dest.width == Catch::Approx(40.0F));
    CHECK(covered.dest.height == Catch::Approx(40.0F));
    CHECK(covered.source.width == Catch::Approx(50.0F));
    CHECK(covered.source.height == Catch::Approx(50.0F));
    CHECK(covered.source.x == Catch::Approx(25.0F));  // (100 - 50) / 2

    // Horizontal-strip frame slicing: a 400x100 4-frame strip's frame 2 (0-based)
    // occupies x in [200, 300), independent of fit mode.
    const auto frame2 = entt_backend::compute_image_draw_rects(kStretch,
                                                               Vector2{.x = 0.0F, .y = 0.0F},
                                                               Vector2{.x = 100.0F, .y = 100.0F},
                                                               Vector2{.x = 400.0F, .y = 100.0F},
                                                               /*frame_index=*/2,
                                                               /*frame_count=*/4);
    CHECK(frame2.source.x == Catch::Approx(200.0F));
    CHECK(frame2.source.width == Catch::Approx(100.0F));

    // A negative/out-of-range frame index wraps modulo frame_count rather than
    // producing a negative or out-of-bounds source rect.
    const auto wrapped = entt_backend::compute_image_draw_rects(kStretch,
                                                                Vector2{.x = 0.0F, .y = 0.0F},
                                                                Vector2{.x = 100.0F, .y = 100.0F},
                                                                Vector2{.x = 400.0F, .y = 100.0F},
                                                                /*frame_index=*/-1,
                                                                /*frame_count=*/4);
    CHECK(wrapped.source.x == Catch::Approx(300.0F));  // frame 3 of 4
}

TEST_CASE("Runtime stdlib: pointer candidate sorting orders each domain deterministically",
          "[runtime][stdlib][pointer]") {
    using entt_backend::PointerCandidate;

    // Window: descending draw_order ("greater computed draw order is
    // considered first").
    std::vector<PointerCandidate> window{
        PointerCandidate{.entity = entt::entity{1}, .draw_order = 2},
        PointerCandidate{.entity = entt::entity{2}, .draw_order = 5},
        PointerCandidate{.entity = entt::entity{3}, .draw_order = 0},
    };
    entt_backend::sort_window_pointer_candidates(window);
    CHECK(window[0].entity == entt::entity{2});
    CHECK(window[1].entity == entt::entity{1});
    CHECK(window[2].entity == entt::entity{3});

    // Flat world: priority descending, then stable creation ordinal ascending.
    std::vector<PointerCandidate> flat{
        PointerCandidate{.entity = entt::entity{1}, .priority = 0, .creation_ordinal = 5},
        PointerCandidate{.entity = entt::entity{2}, .priority = 1, .creation_ordinal = 9},
        PointerCandidate{.entity = entt::entity{3}, .priority = 0, .creation_ordinal = 1},
    };
    entt_backend::sort_flat_world_pointer_candidates(flat);
    CHECK(flat[0].entity == entt::entity{2});  // highest priority
    CHECK(flat[1].entity == entt::entity{3});  // tie on priority, lower creation ordinal first
    CHECK(flat[2].entity == entt::entity{1});

    // Volume world: nearest positive distance first.
    std::vector<PointerCandidate> volume{
        PointerCandidate{.entity = entt::entity{1}, .distance = 10.0F},
        PointerCandidate{.entity = entt::entity{2}, .distance = 2.5F},
        PointerCandidate{.entity = entt::entity{3}, .distance = 6.0F},
    };
    entt_backend::sort_volume_world_pointer_candidates(volume);
    CHECK(volume[0].entity == entt::entity{2});
    CHECK(volume[1].entity == entt::entity{3});
    CHECK(volume[2].entity == entt::entity{1});
}

TEST_CASE("Runtime stdlib: pointer candidate ties go to the oldest entity", "[runtime][stdlib][pointer]") {
    using entt_backend::PointerCandidate;

    std::vector<PointerCandidate> window{
        PointerCandidate{.entity = entt::entity{1}, .draw_order = 3, .creation_ordinal = 8},
        PointerCandidate{.entity = entt::entity{2}, .draw_order = 3, .creation_ordinal = 4},
    };
    entt_backend::sort_window_pointer_candidates(window);
    CHECK(window[0].entity == entt::entity{2});

    std::vector<PointerCandidate> volume{
        PointerCandidate{.entity = entt::entity{1}, .distance = 2.0F, .creation_ordinal = 8},
        PointerCandidate{.entity = entt::entity{2}, .distance = 2.0F, .creation_ordinal = 4},
    };
    entt_backend::sort_volume_world_pointer_candidates(volume);
    CHECK(volume[0].entity == entt::entity{2});
}

TEST_CASE("Runtime stdlib: pointer target resolution respects front-to-back blocking", "[runtime][stdlib][pointer]") {
    using entt_backend::PointerCandidate;
    using entt_backend::resolve_pointer_target;

    // Window overlay wins over world entity: window candidates are simply
    // ordered first in the concatenated list.
    CHECK(resolve_pointer_target({PointerCandidate{.entity = entt::entity{1}, .enabled = true},
                                  PointerCandidate{.entity = entt::entity{2}, .enabled = true}}) == entt::entity{1});

    // Disabled control prevents click-through: a disabled blocking candidate
    // stops evaluation, so neither it nor anything behind it is selected.
    CHECK(resolve_pointer_target({PointerCandidate{.entity = entt::entity{1}, .enabled = false, .blocks_lower = true},
                                  PointerCandidate{.entity = entt::entity{2}, .enabled = true}}) ==
          entt::entity{entt::null});

    // Nonblocking overlay permits the lower target.
    CHECK(resolve_pointer_target({PointerCandidate{.entity = entt::entity{1}, .enabled = false, .blocks_lower = false},
                                  PointerCandidate{.entity = entt::entity{2}, .enabled = true}}) == entt::entity{2});

    // No candidates, or every candidate declines and none block: no target.
    CHECK(resolve_pointer_target({}) == entt::entity{entt::null});
    CHECK(resolve_pointer_target({PointerCandidate{
              .entity = entt::entity{1}, .enabled = false, .blocks_lower = false}}) == entt::entity{entt::null});
}

TEST_CASE("Runtime stdlib: pointer hit-test geometry covers rect/box/circle point containment",
          "[runtime][stdlib][pointer]") {
    using entt_backend::point_in_flat_box;
    using entt_backend::point_in_flat_circle;
    using entt_backend::point_in_rect;

    CHECK(point_in_rect(Vector2{.x = 5.0F, .y = 5.0F}, Vector2{.x = 0.0F, .y = 0.0F}, Vector2{.x = 10.0F, .y = 10.0F}));
    CHECK_FALSE(
        point_in_rect(Vector2{.x = 15.0F, .y = 5.0F}, Vector2{.x = 0.0F, .y = 0.0F}, Vector2{.x = 10.0F, .y = 10.0F}));
    // Boundary is inclusive.
    CHECK(
        point_in_rect(Vector2{.x = 10.0F, .y = 10.0F}, Vector2{.x = 0.0F, .y = 0.0F}, Vector2{.x = 10.0F, .y = 10.0F}));

    CHECK(
        point_in_flat_box(Vector2{.x = 1.0F, .y = 1.0F}, Vector2{.x = 0.0F, .y = 0.0F}, Vector2{.x = 4.0F, .y = 4.0F}));
    CHECK_FALSE(
        point_in_flat_box(Vector2{.x = 3.0F, .y = 0.0F}, Vector2{.x = 0.0F, .y = 0.0F}, Vector2{.x = 4.0F, .y = 4.0F}));

    CHECK(point_in_flat_circle(Vector2{.x = 1.0F, .y = 0.0F}, Vector2{.x = 0.0F, .y = 0.0F}, 2.0F));
    CHECK_FALSE(point_in_flat_circle(Vector2{.x = 3.0F, .y = 0.0F}, Vector2{.x = 0.0F, .y = 0.0F}, 2.0F));
}

TEST_CASE("Runtime stdlib: allocation-free helper contracts stay constexpr and noexcept",
          "[runtime][stdlib][contract]") {
    CHECK(kConstexprScalarLerp == Catch::Approx(5.0F));
    CHECK(kConstexprVec2Lerp.x == Catch::Approx(2.5F));
    CHECK(kConstexprVec2Lerp.y == Catch::Approx(5.0F));
    CHECK(kConstexprVec3Cross.z == Catch::Approx(1.0F));
    CHECK(kConstexprVec2Clamp.x == Catch::Approx(10.0F));
    CHECK(kConstexprVec3Clamp.z == Catch::Approx(2.0F));
    CHECK(kConstexprQuatMultiply.w == Catch::Approx(1.0F));
    CHECK(noexcept(stdlib::math::lerp(0.0F, 1.0F, 0.5F)));
    CHECK(noexcept(stdlib::math::vec2::lerp(Vector2{0.0F, 0.0F}, Vector2{1.0F, 1.0F}, 0.5F)));
    CHECK(noexcept(stdlib::math::vec2::clamp(Vector2{0.0F, 0.0F}, Vector2{0.0F, 0.0F}, Vector2{1.0F, 1.0F})));
    CHECK(noexcept(stdlib::math::vec3::cross(Vector3{1.0F, 0.0F, 0.0F}, Vector3{0.0F, 1.0F, 0.0F})));
    CHECK(noexcept(
        stdlib::math::vec3::clamp(Vector3{0.0F, 0.0F, 0.0F}, Vector3{0.0F, 0.0F, 0.0F}, Vector3{1.0F, 1.0F, 1.0F})));
    CHECK(noexcept(stdlib::math::quat::identity()));
    CHECK(noexcept(stdlib::math::quat::multiply(stdlib::math::quat::identity(), stdlib::math::quat::identity())));
}

TEST_CASE("Runtime stdlib: shared asset registry supports eager and lazy resolution", "[runtime][assets]") {
    auto& registry = shared_asset_registry();
    registry.clear();

    registry.register_texture(1U, "hero", 101);
    const auto eager = registry.resolve(AssetKind::Texture, 1U);
    CHECK(eager.ready());
    CHECK(eager.runtime_id == 101);

    registry.set_lazy_resolver(AssetKind::Mesh, [](AssetHandle handle) -> std::optional<AssetRecord> {
        if (handle != 2U) {
            return std::nullopt;
        }
        return AssetRecord{
            .handle = handle, .kind = AssetKind::Mesh, .asset_id = "enemy", .runtime_id = 202, .materialized = true};
    });
    const auto lazy = registry.resolve(AssetKind::Mesh, 2U);
    CHECK(lazy.ready());
    CHECK(lazy.runtime_id == 202);

    const auto missing = registry.resolve(AssetKind::Material, 99U);
    CHECK_FALSE(missing.valid());
    CHECK(registry.missing_count() >= 1);
}

TEST_CASE("Runtime stdlib: shared asset registry resolves fake model records through the shared contract",
          "[runtime][assets][dsl-model-assets]") {
    auto& registry = shared_asset_registry();
    registry.clear();

    // Eager fake record (test seam): no filesystem access involved.
    registry.register_model(11U, "art/robot.glb", 501);
    const auto eager = registry.resolve(AssetKind::Model, 11U);
    CHECK(eager.ready());
    CHECK(eager.runtime_id == 501);
    CHECK(eager.asset_id == "art/robot.glb");

    // Registered-but-unmaterialized record mirrors lazy-load registration.
    registry.register_model(12U, "art/player.glb", 502, false);
    const auto registered = registry.resolve(AssetKind::Model, 12U);
    CHECK(registered.valid());
    CHECK_FALSE(registered.ready());
    CHECK(registered.runtime_id == 502);

    // Lazy resolver slot works for models like other kinds.
    registry.set_lazy_resolver(AssetKind::Model, [](AssetHandle handle) -> std::optional<AssetRecord> {
        if (handle != 13U) {
            return std::nullopt;
        }
        return AssetRecord{
            .handle = handle, .kind = AssetKind::Model, .asset_id = "lazy", .runtime_id = 503, .materialized = true};
    });
    const auto lazy = registry.resolve(AssetKind::Model, 13U);
    CHECK(lazy.ready());
    CHECK(lazy.runtime_id == 503);

    // Missing model handles follow the defined diagnostic path.
    const auto missing = registry.resolve(AssetKind::Model, 99U);
    CHECK_FALSE(missing.valid());
    CHECK(registry.missing_count() >= 1);
    registry.clear();
}

TEST_CASE("Runtime stdlib: EnTT mesh submission respects visibility and missing assets", "[runtime][assets][entt]") {
    auto& registry = shared_asset_registry();
    registry.clear();
    registry.register_mesh(21U, "mesh", 7);
    registry.register_material(22U, "mat", 8);

    cactus::runtime::entt_backend::reset_render_debug_state();
    cactus::runtime::entt_backend::submit_mesh(Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F},
                                               stdlib::math::quat::identity(),
                                               Vector3{.x = 1.0F, .y = 1.0F, .z = 1.0F},
                                               21U,
                                               22U,
                                               true,
                                               true,
                                               color_from_raylib(WHITE));
    CHECK(cactus::runtime::entt_backend::render_debug_state().submitted_meshes == 1);

    cactus::runtime::entt_backend::submit_mesh(Vector3{.x = 1.0F, .y = 2.0F, .z = 3.0F},
                                               stdlib::math::quat::identity(),
                                               Vector3{.x = 1.0F, .y = 1.0F, .z = 1.0F},
                                               21U,
                                               22U,
                                               false,
                                               true,
                                               color_from_raylib(WHITE));
    CHECK(cactus::runtime::entt_backend::render_debug_state().submitted_meshes == 1);

    cactus::runtime::entt_backend::submit_mesh(Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F},
                                               stdlib::math::quat::identity(),
                                               Vector3{.x = 1.0F, .y = 1.0F, .z = 1.0F},
                                               999U,
                                               22U,
                                               true,
                                               true,
                                               color_from_raylib(WHITE));
    CHECK(cactus::runtime::entt_backend::render_debug_state().missing_assets >= 1);
}

TEST_CASE("Runtime stdlib: EnTT model submissions count visible entities and respect visibility",
          "[runtime][assets][entt][dsl-model-assets]") {
    auto& registry = shared_asset_registry();
    registry.clear();
    registry.register_model(61U, "art/robot.glb", 61);

    cactus::runtime::entt_backend::reset_render_debug_state();
    const auto identity = stdlib::math::quat::identity();
    const auto origin   = Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F};
    const auto unit     = Vector3{.x = 1.0F, .y = 1.0F, .z = 1.0F};

    cactus::runtime::entt_backend::submit_model(origin, identity, unit, 61U, true, true);
    cactus::runtime::entt_backend::submit_model(origin, identity, unit, 61U, true, true);
    CHECK(cactus::runtime::entt_backend::render_debug_state().submitted_models == 2);

    // Invisible models are not submitted.
    cactus::runtime::entt_backend::submit_model(origin, identity, unit, 61U, false, true);
    CHECK(cactus::runtime::entt_backend::render_debug_state().submitted_models == 2);
}

TEST_CASE("Runtime stdlib: EnTT missing model file skips draw without placeholder and reports one diagnostic",
          "[runtime][assets][entt][dsl-model-assets]") {
    auto& registry = shared_asset_registry();
    registry.clear();
    registry.register_model(71U, "does/not/exist.glb", 71);

    cactus::runtime::entt_backend::reset_render_debug_state();
    const auto identity = stdlib::math::quat::identity();
    const auto origin   = Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F};
    const auto unit     = Vector3{.x = 1.0F, .y = 1.0F, .z = 1.0F};

    // Repeated frames must not repeat the diagnostic or retry the load.
    for (int frame = 0; frame < 3; ++frame) {
        cactus::runtime::entt_backend::begin_render_frame();
        cactus::runtime::entt_backend::submit_model(origin, identity, unit, 71U, true, true);
        cactus::runtime::entt_backend::end_render_frame();
    }

    const auto& debug = cactus::runtime::entt_backend::render_debug_state();
    CHECK(debug.submitted_models == 3);
    CHECK(debug.drawn_models == 0);
    REQUIRE(debug.model_diagnostics.size() == 1);
    CHECK(debug.model_diagnostics[0].contains("does/not/exist.glb"));
}

TEST_CASE("Runtime stdlib: EnTT unregistered model handle reports one diagnostic across submissions",
          "[runtime][assets][entt][dsl-model-assets]") {
    auto& registry = shared_asset_registry();
    registry.clear();

    cactus::runtime::entt_backend::reset_render_debug_state();
    const auto identity = stdlib::math::quat::identity();
    const auto origin   = Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F};
    const auto unit     = Vector3{.x = 1.0F, .y = 1.0F, .z = 1.0F};

    cactus::runtime::entt_backend::submit_model(origin, identity, unit, 999U, true, true);
    cactus::runtime::entt_backend::submit_model(origin, identity, unit, 999U, true, true);

    const auto& debug = cactus::runtime::entt_backend::render_debug_state();
    CHECK(debug.submitted_models == 0);
    CHECK(debug.missing_assets >= 2);
    CHECK(debug.model_diagnostics.size() == 1);
}

TEST_CASE("Runtime stdlib: EnTT animation introspection stays total on fake records and missing handles",
          "[runtime][assets][entt][dsl-model-animation]") {
    auto& registry = shared_asset_registry();
    registry.clear();
    cactus::runtime::entt_backend::reset_render_debug_state();

    // Unregistered handle: count 0, empty name, no crash.
    CHECK(cactus::runtime::entt_backend::model_animation_count(999U) == 0);
    CHECK(cactus::runtime::entt_backend::model_animation_name(999U, 0).empty());
    CHECK(cactus::runtime::entt_backend::model_animation_duration(999U, 0) == 0.0F);

    // Fake record (test seam) pointing at a missing file: same degradation.
    registry.register_model(81U, "does/not/exist.glb", 81);
    CHECK(cactus::runtime::entt_backend::model_animation_count(81U) == 0);
    CHECK(cactus::runtime::entt_backend::model_animation_name(81U, 0).empty());
    CHECK(cactus::runtime::entt_backend::model_animation_duration(81U, 0) == 0.0F);
    registry.clear();
}

TEST_CASE("Runtime stdlib: EnTT animation introspection reads real GLB clips before first draw",
          "[runtime][assets][entt][dsl-model-animation]") {
    auto& registry = shared_asset_registry();
    registry.clear();
    cactus::runtime::entt_backend::reset_render_debug_state();
    const auto robot_path = (repo_root() / "examples/model-renderer/art/robot.glb").string();
    REQUIRE(fs::exists(robot_path));
    registry.register_model(82U, robot_path, 82);

    // No begin/end render frame has run: introspection triggers the lazy load
    // itself (animation data is CPU-side, so this works headless too).
    const int count = cactus::runtime::entt_backend::model_animation_count(82U);
    CHECK(count == 14);
    const auto first_clip = cactus::runtime::entt_backend::model_animation_name(82U, 0);
    CHECK_FALSE(first_clip.empty());
    CHECK(first_clip.rfind("Robot_", 0) == 0);
    CHECK(cactus::runtime::entt_backend::model_animation_duration(82U, 0) > 0.0F);

    // Out-of-range indices degrade to empty/zero, never crash.
    CHECK(cactus::runtime::entt_backend::model_animation_name(82U, count).empty());
    CHECK(cactus::runtime::entt_backend::model_animation_name(82U, -1).empty());
    CHECK(cactus::runtime::entt_backend::model_animation_duration(82U, count) == 0.0F);
    registry.clear();
    cactus::runtime::entt_backend::reset_render_debug_state();
}

TEST_CASE(
    "Runtime stdlib: EnTT model materializes from a project-root-relative path when the process cwd "
    "does not match the compiler's cwd",
    "[runtime][assets][entt][asset-runtime-infrastructure]") {
    auto& registry = shared_asset_registry();
    registry.clear();
    cactus::runtime::entt_backend::reset_render_debug_state();

    // Compile-time-baked asset paths are project-root-relative
    // (dsl-asset-declarations), not relative to wherever the executable
    // happens to be launched from. The test binary's own cwd (this test
    // suite's working directory, e.g. build/tests) is neither the repo root
    // nor an ancestor with "examples" directly under it in one hop, so this
    // registered path is resolvable only if the runtime searches beyond the
    // raw working directory (design.md Decision 2).
    REQUIRE_FALSE(fs::exists("examples/model-renderer/art/robot.glb"));
    registry.register_model(87U, "examples/model-renderer/art/robot.glb", 87);

    // Animation introspection is CPU-side and needs no window, so it proves
    // materialization succeeded without depending on a real GL context.
    const int count = cactus::runtime::entt_backend::model_animation_count(87U);
    CHECK(count == 14);

    registry.clear();
    cactus::runtime::entt_backend::reset_render_debug_state();
}

TEST_CASE("Runtime stdlib: EnTT model bounds introspection stays total without a loadable model",
          "[runtime][assets][entt][dynamic-model-spawning]") {
    auto& registry = shared_asset_registry();
    registry.clear();
    cactus::runtime::entt_backend::reset_render_debug_state();

    // Unregistered handle: zero extents, no crash.
    const auto missing = cactus::runtime::entt_backend::model_bounds_size(999U);
    CHECK(missing.x == 0.0F);
    CHECK(missing.y == 0.0F);
    CHECK(missing.z == 0.0F);

    // Fake record (test seam) pointing at a missing file: same degradation.
    registry.register_model(84U, "does/not/exist.glb", 84);
    const auto failed = cactus::runtime::entt_backend::model_bounds_size(84U);
    CHECK(failed.x == 0.0F);
    CHECK(failed.y == 0.0F);
    CHECK(failed.z == 0.0F);

    // Real GLB but no rendering window (headless test run): the lazy load
    // cannot complete, so bounds_size reports zero extents instead of crashing.
    const auto robot_path = (repo_root() / "examples/model-renderer/art/robot.glb").string();
    REQUIRE(fs::exists(robot_path));
    registry.register_model(85U, robot_path, 85);
    const auto headless = cactus::runtime::entt_backend::model_bounds_size(85U);
    CHECK(headless.x == 0.0F);
    CHECK(headless.y == 0.0F);
    CHECK(headless.z == 0.0F);

    registry.clear();
    cactus::runtime::entt_backend::reset_render_debug_state();
}

TEST_CASE("Runtime stdlib: EnTT invalid animation clip degrades to bind pose with one diagnostic per (asset, clip)",
          "[runtime][assets][entt][dsl-model-animation]") {
    auto& registry = shared_asset_registry();
    registry.clear();
    cactus::runtime::entt_backend::reset_render_debug_state();
    const auto robot_path = (repo_root() / "examples/model-renderer/art/robot.glb").string();
    registry.register_model(83U, robot_path, 83);

    const auto identity = stdlib::math::quat::identity();
    const auto origin   = Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F};
    const auto unit     = Vector3{.x = 1.0F, .y = 1.0F, .z = 1.0F};

    // Repeated frames with the same out-of-range clip: exactly one diagnostic.
    for (int frame = 0; frame < 3; ++frame) {
        cactus::runtime::entt_backend::begin_render_frame();
        cactus::runtime::entt_backend::submit_model(origin, identity, unit, 83U, true, true, 99, 0.0F);
        cactus::runtime::entt_backend::end_render_frame();
    }
    const auto& debug = cactus::runtime::entt_backend::render_debug_state();
    REQUIRE(debug.model_diagnostics.size() == 1);
    CHECK(debug.model_diagnostics[0].contains("invalid animation clip 99"));

    // A different invalid clip on the same asset gets its own diagnostic.
    cactus::runtime::entt_backend::begin_render_frame();
    cactus::runtime::entt_backend::submit_model(origin, identity, unit, 83U, true, true, -1, 0.0F);
    cactus::runtime::entt_backend::end_render_frame();
    CHECK(debug.model_diagnostics.size() == 2);

    // A valid clip produces no diagnostic.
    cactus::runtime::entt_backend::begin_render_frame();
    cactus::runtime::entt_backend::submit_model(origin, identity, unit, 83U, true, true, 0, 0.25F);
    cactus::runtime::entt_backend::end_render_frame();
    CHECK(debug.model_diagnostics.size() == 2);
    registry.clear();
    cactus::runtime::entt_backend::reset_render_debug_state();
}

TEST_CASE("Runtime stdlib: EnTT animator on a clip-less model reports a single bind-pose diagnostic",
          "[runtime][assets][entt][dsl-model-animation]") {
    auto& registry = shared_asset_registry();
    registry.clear();
    cactus::runtime::entt_backend::reset_render_debug_state();

    // A present file that carries no animation clips (junk .glb: the loader
    // yields zero clips, mirroring an animation-less model).
    const auto junk_path = fs::temp_directory_path() / "cactus_test_clipless.glb";
    {
        std::ofstream junk(junk_path);
        junk << "not a model";
    }
    registry.register_model(84U, junk_path.string(), 84);

    const auto identity = stdlib::math::quat::identity();
    const auto origin   = Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F};
    const auto unit     = Vector3{.x = 1.0F, .y = 1.0F, .z = 1.0F};

    for (int frame = 0; frame < 3; ++frame) {
        cactus::runtime::entt_backend::begin_render_frame();
        cactus::runtime::entt_backend::submit_model(origin, identity, unit, 84U, true, true, 0, 0.0F);
        cactus::runtime::entt_backend::end_render_frame();
    }

    const auto& debug = cactus::runtime::entt_backend::render_debug_state();
    REQUIRE(debug.model_diagnostics.size() == 1);
    CHECK(debug.model_diagnostics[0].contains("invalid animation clip 0 (model has 0)"));
    fs::remove(junk_path);
    registry.clear();
    cactus::runtime::entt_backend::reset_render_debug_state();
}

TEST_CASE("Runtime stdlib: EnTT entities sharing a model asset submit independent animator poses",
          "[runtime][assets][entt][dsl-model-animation]") {
    auto& registry = shared_asset_registry();
    registry.clear();
    cactus::runtime::entt_backend::reset_render_debug_state();
    registry.register_model(85U, "art/robot.glb", 85);

    const auto identity = stdlib::math::quat::identity();
    const auto origin   = Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F};
    const auto unit     = Vector3{.x = 1.0F, .y = 1.0F, .z = 1.0F};

    cactus::runtime::entt_backend::begin_render_frame();
    cactus::runtime::entt_backend::submit_model(origin, identity, unit, 85U, true, true, 0, 0.0F);
    cactus::runtime::entt_backend::submit_model(origin, identity, unit, 85U, true, true, 3, 0.5F);
    cactus::runtime::entt_backend::submit_model(origin, identity, unit, 85U, true, true, 7, 1.25F);
    // A fourth entity without ModelAnimator shares the asset at bind pose.
    cactus::runtime::entt_backend::submit_model(origin, identity, unit, 85U, true, true);

    const auto& debug = cactus::runtime::entt_backend::render_debug_state();
    CHECK(debug.submitted_models == 4);
    REQUIRE(debug.animated_model_submissions.size() == 3);
    CHECK(debug.animated_model_submissions[0].clip == 0);
    CHECK(debug.animated_model_submissions[0].time == Catch::Approx(0.0F));
    CHECK(debug.animated_model_submissions[1].clip == 3);
    CHECK(debug.animated_model_submissions[1].time == Catch::Approx(0.5F));
    CHECK(debug.animated_model_submissions[2].clip == 7);
    CHECK(debug.animated_model_submissions[2].time == Catch::Approx(1.25F));
    cactus::runtime::entt_backend::end_render_frame();

    // The per-frame pose record clears with the other render queues.
    cactus::runtime::entt_backend::begin_render_frame();
    CHECK(debug.animated_model_submissions.empty());
    cactus::runtime::entt_backend::end_render_frame();
    registry.clear();
}

TEST_CASE("Runtime stdlib: EnTT static and animated model submissions retain independent RGBA tints",
          "[runtime][assets][entt][stdlib-models]") {
    auto& registry = shared_asset_registry();
    registry.clear();
    cactus::runtime::entt_backend::reset_render_debug_state();
    registry.register_model(86U, "art/robot.glb", 86);

    const auto identity      = stdlib::math::quat::identity();
    const auto origin        = Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F};
    const auto unit          = Vector3{.x = 1.0F, .y = 1.0F, .z = 1.0F};
    const auto static_tint   = color_from_components(1.5F, 0.25F, 0.125F, 0.5F);
    const auto animated_tint = color_from_bytes(32, 160, 255, 64);

    cactus::runtime::entt_backend::begin_render_frame();
    cactus::runtime::entt_backend::submit_model(origin, identity, unit, 86U, true, true, static_tint);
    cactus::runtime::entt_backend::submit_model(origin, identity, unit, 86U, true, true, 2, 0.5F, animated_tint);

    const auto& debug = cactus::runtime::entt_backend::render_debug_state();
    REQUIRE(debug.submitted_model_colors.size() == 2);
    CHECK(debug.submitted_model_colors[0].r == static_tint.r);
    CHECK(debug.submitted_model_colors[0].g == static_tint.g);
    CHECK(debug.submitted_model_colors[0].b == static_tint.b);
    CHECK(debug.submitted_model_colors[0].a == static_tint.a);
    CHECK(debug.submitted_model_colors[1].r == animated_tint.r);
    CHECK(debug.submitted_model_colors[1].g == animated_tint.g);
    CHECK(debug.submitted_model_colors[1].b == animated_tint.b);
    CHECK(debug.submitted_model_colors[1].a == animated_tint.a);
    cactus::runtime::entt_backend::end_render_frame();
    registry.clear();
}

TEST_CASE("Runtime stdlib: EnTT screen label submissions count visible labels only",
          "[runtime][assets][entt][dsl-model-animation]") {
    cactus::runtime::entt_backend::reset_render_debug_state();

    cactus::runtime::entt_backend::begin_render_frame();
    cactus::runtime::entt_backend::submit_screen_label(
        Vector2{.x = 16.0F, .y = 16.0F}, 32, color_from_raylib(WHITE), "Robot 1 - Idle", true);
    cactus::runtime::entt_backend::submit_screen_label(Vector2{.x = 16.0F, .y = 48.0F}, 32, color_from_raylib(WHITE), "hidden", false);
    cactus::runtime::entt_backend::submit_screen_label(Vector2{.x = 16.0F, .y = 80.0F}, 24, color_from_raylib(WHITE), "second", true);
    cactus::runtime::entt_backend::end_render_frame();

    CHECK(cactus::runtime::entt_backend::render_debug_state().submitted_screen_labels == 2);
}

TEST_CASE("Runtime stdlib: EnTT render frame marks default 3D camera for queued meshes", "[runtime][assets][entt]") {
    auto& registry = shared_asset_registry();
    registry.clear();
    registry.register_mesh(41U, "mesh", 41);
    registry.register_material(42U, "mat", 42);

    cactus::runtime::entt_backend::reset_render_debug_state();
    cactus::runtime::entt_backend::begin_render_frame();
    cactus::runtime::entt_backend::submit_mesh(Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F},
                                               stdlib::math::quat::identity(),
                                               Vector3{.x = 1.0F, .y = 1.0F, .z = 1.0F},
                                               41U,
                                               42U,
                                               true,
                                               true,
                                               color_from_raylib(WHITE));
    cactus::runtime::entt_backend::end_render_frame();

    CHECK(cactus::runtime::entt_backend::render_debug_state().submitted_meshes == 1);
    CHECK(cactus::runtime::entt_backend::render_debug_state().used_default_3d_camera);
}

TEST_CASE("Runtime stdlib: EnTT point lights participate in lit mesh frame state", "[runtime][assets][entt]") {
    auto& registry = shared_asset_registry();
    registry.clear();
    registry.register_mesh(51U, "blue_cube", 51);
    registry.register_material(52U, "blue_material", 52);

    cactus::runtime::entt_backend::reset_render_debug_state();
    cactus::runtime::entt_backend::begin_render_frame();
    cactus::runtime::entt_backend::submit_mesh(Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F},
                                               stdlib::math::quat::identity(),
                                               Vector3{.x = 1.0F, .y = 1.0F, .z = 1.0F},
                                               51U,
                                               52U,
                                               true,
                                               true,
                                               color_from_bytes(255, 255, 255, 255));
    cactus::runtime::entt_backend::register_point_light(
        Vector3{.x = -2.0F, .y = 1.0F, .z = 2.0F}, color_from_bytes(255, 255, 255, 255) * 2.0F, 8.0F, true);
    cactus::runtime::entt_backend::register_point_light(
        Vector3{.x = 2.0F, .y = 1.0F, .z = 2.0F}, color_from_bytes(102, 191, 255, 255), 8.0F, true);
    cactus::runtime::entt_backend::register_point_light(
        Vector3{.x = 0.0F, .y = 3.0F, .z = 0.0F}, color_from_bytes(255, 255, 255, 255), 8.0F, false);
    cactus::runtime::entt_backend::end_render_frame();

    // A light brighter than white reaches the shader unclamped.
    const auto& uploaded = cactus::runtime::entt_backend::render_debug_state().uploaded_light_colors;
    REQUIRE(uploaded.size() == 2);
    CHECK(uploaded[0].r == 2.0F);
    CHECK(uploaded[0].g == 2.0F);
    CHECK(uploaded[0].b == 2.0F);
    CHECK(uploaded[1].g == 191.0F / 255.0F);
    CHECK(cactus::runtime::entt_backend::render_debug_state().registered_point_lights == 2);
    CHECK(cactus::runtime::entt_backend::render_debug_state().active_point_lights == 2);
    CHECK(cactus::runtime::entt_backend::render_debug_state().used_lit_mesh_shader);
    CHECK(cactus::runtime::entt_backend::render_debug_state().used_default_3d_camera);
}

TEST_CASE("Runtime stdlib: EnTT directional lights participate in lit mesh frame state", "[runtime][assets][entt]") {
    auto& registry = shared_asset_registry();
    registry.clear();
    registry.register_mesh(61U, "sun_lit_cube", 61);
    registry.register_material(62U, "sun_lit_material", 62);

    cactus::runtime::entt_backend::reset_render_debug_state();
    cactus::runtime::entt_backend::begin_render_frame();
    cactus::runtime::entt_backend::submit_mesh(Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F},
                                               stdlib::math::quat::identity(),
                                               Vector3{.x = 1.0F, .y = 1.0F, .z = 1.0F},
                                               61U,
                                               62U,
                                               true,
                                               true,
                                               color_from_bytes(255, 255, 255, 255));
    cactus::runtime::entt_backend::register_directional_light(
        Vector3{.x = -0.4F, .y = -1.0F, .z = -0.3F}, color_from_bytes(255, 224, 192, 255) * 1.5F, true);
    cactus::runtime::entt_backend::register_directional_light(
        Vector3{.x = 0.0F, .y = -1.0F, .z = 0.0F}, color_from_bytes(255, 255, 255, 255), false);
    cactus::runtime::entt_backend::end_render_frame();

    REQUIRE(cactus::runtime::entt_backend::render_debug_state().uploaded_light_colors.size() == 1);
    CHECK(cactus::runtime::entt_backend::render_debug_state().uploaded_light_colors[0].r == 1.5F);
    CHECK(cactus::runtime::entt_backend::render_debug_state().registered_directional_lights == 1);
    CHECK(cactus::runtime::entt_backend::render_debug_state().active_directional_lights == 1);
    CHECK(cactus::runtime::entt_backend::render_debug_state().used_lit_mesh_shader);
    CHECK(cactus::runtime::entt_backend::render_debug_state().used_default_3d_camera);
}

TEST_CASE("Runtime stdlib: mesh asset id containing \"sphere\" resolves to sphere placeholder shape",
          "[runtime][assets][entt][render]") {
    using cactus::runtime::entt_backend::MeshPlaceholderShape;
    using cactus::runtime::entt_backend::placeholder_mesh_shape;

    CHECK(placeholder_mesh_shape("models/sphere_lowpoly.mesh") == MeshPlaceholderShape::Sphere);
    CHECK(placeholder_mesh_shape("art/crate.mesh") == MeshPlaceholderShape::Cube);
    // Both raylib's GenMeshCube and GenMeshSphere upload to the GPU
    // internally, so neither is safe to call directly in this headless
    // (no-window) test binary; the shape distinction is exercised at the
    // ensure_mesh_resource level instead, which only reaches those
    // generators once a real window exists (see runtime.cpp).
}

TEST_CASE("Runtime stdlib: Renderer.color tints the resolved placeholder material color",
          "[runtime][assets][entt][render]") {
    auto& registry = shared_asset_registry();
    registry.clear();
    registry.register_mesh(61U, "sphere_lowpoly", 61);
    registry.register_material(62U, "blue_material", 62);

    cactus::runtime::entt_backend::reset_render_debug_state();
    cactus::runtime::entt_backend::begin_render_frame();
    cactus::runtime::entt_backend::submit_mesh(Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F},
                                               stdlib::math::quat::identity(),
                                               Vector3{.x = 1.0F, .y = 1.0F, .z = 1.0F},
                                               61U,
                                               62U,
                                               true,
                                               true,
                                               color_from_bytes(255, 255, 255, 255));
    cactus::runtime::entt_backend::end_render_frame();

    // Default color (#FFFFFFFF) leaves the resolved placeholder color unchanged.
    REQUIRE(cactus::runtime::entt_backend::render_debug_state().submitted_mesh_colors.size() == 1);
    const Color untinted = cactus::runtime::entt_backend::render_debug_state().submitted_mesh_colors[0];
    const Color blue_placeholder{.r = 66, .g = 139, .b = 255, .a = 255};
    CHECK(untinted.r == blue_placeholder.r);
    CHECK(untinted.g == blue_placeholder.g);
    CHECK(untinted.b == blue_placeholder.b);
    CHECK(untinted.a == blue_placeholder.a);

    // A non-default color multiplies the resolved placeholder color.
    cactus::runtime::entt_backend::begin_render_frame();
    const CactusColor tint = color_from_components(0.5F, 2.0F, 0.125F, 1.0F);
    cactus::runtime::entt_backend::submit_mesh(Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F},
                                               stdlib::math::quat::identity(),
                                               Vector3{.x = 1.0F, .y = 1.0F, .z = 1.0F},
                                               61U,
                                               62U,
                                               true,
                                               true,
                                               tint);
    cactus::runtime::entt_backend::end_render_frame();

    REQUIRE(cactus::runtime::entt_backend::render_debug_state().submitted_mesh_colors.size() == 1);
    const Color tinted   = cactus::runtime::entt_backend::render_debug_state().submitted_mesh_colors[0];
    const Color expected = to_raylib_color(color_from_raylib(blue_placeholder) * tint);
    CHECK(tinted.r == expected.r);
    CHECK(tinted.g == expected.g);
    CHECK(tinted.b == expected.b);
    CHECK(tinted.a == expected.a);
    // Sanity: the tint actually changed something (not silently a no-op).
    CHECK(tinted.r != untinted.r);
}

// ── std.random tests ──────────────────────────────────────────────────────────

TEST_CASE("Runtime stdlib: seeded is deterministic", "[runtime][stdlib][random]") {
    const auto a = stdlib::random::seeded(42);
    const auto b = stdlib::random::seeded(42);
    CHECK(a.state == b.state);

    const auto c = stdlib::random::seeded(99);
    const auto d = stdlib::random::seeded(99);
    CHECK(c.state == d.state);

    // Different seeds should (almost certainly) produce different states.
    CHECK(a.state != c.state);
}

TEST_CASE("Runtime stdlib: advance is deterministic", "[runtime][stdlib][random]") {
    const auto rng = stdlib::random::seeded(1);

    const auto a = stdlib::random::advance(rng);
    const auto b = stdlib::random::advance(rng);
    CHECK(a.state == b.state);

    // Advance must change the state.
    CHECK(a.state != rng.state);
}

TEST_CASE("Runtime stdlib: sample is in [lo, hi)", "[runtime][stdlib][random]") {
    const auto dist = stdlib::random::uniform(0.0F, 10.0F);
    auto rng        = stdlib::random::seeded(7);

    for (int i = 0; i < 200; ++i) {
        rng           = stdlib::random::advance(rng);
        const float v = stdlib::random::sample(rng, dist);
        CHECK(v >= 0.0F);
        CHECK(v < 10.0F);
    }
}

TEST_CASE("Runtime stdlib: sample_int is in [lo, hi] inclusive", "[runtime][stdlib][random]") {
    const auto dist = stdlib::random::uniform_int(1, 6);
    auto rng        = stdlib::random::seeded(13);

    std::array<bool, 7> seen{};
    for (int i = 0; i < 500; ++i) {
        rng         = stdlib::random::advance(rng);
        const int v = stdlib::random::sample_int(rng, dist);
        CHECK(v >= 1);
        CHECK(v <= 6);
        if (v >= 1 && v <= 6) {
            seen[static_cast<std::size_t>(v)] = true;
        }
    }
    for (int k = 1; k <= 6; ++k) {
        CHECK(seen[static_cast<std::size_t>(k)]);
    }
}

TEST_CASE("Runtime stdlib: chance boundaries", "[runtime][stdlib][random]") {
    const auto rng = stdlib::random::seeded(0);
    CHECK(stdlib::random::chance(rng, 0.0F) == false);
    CHECK(stdlib::random::chance(rng, 1.0F) == true);
}

TEST_CASE("Runtime stdlib: palette_color is deterministic", "[runtime][stdlib][random]") {
    const auto a = stdlib::random::palette_color(3);
    const auto b = stdlib::random::palette_color(3);
    CHECK(a.r == b.r);
    CHECK(a.g == b.g);
    CHECK(a.b == b.b);
    CHECK(a.a == b.a);
}

TEST_CASE("Runtime stdlib: palette_color gives 8 distinct colors for indices 0..7", "[runtime][stdlib][random]") {
    std::array<CactusColor, 8> colors{};
    for (int i = 0; i < 8; ++i) {
        colors[static_cast<std::size_t>(i)] = stdlib::random::palette_color(i);
    }
    for (int i = 0; i < 8; ++i) {
        for (int j = i + 1; j < 8; ++j) {
            const CactusColor& color_i = colors[static_cast<std::size_t>(i)];
            const CactusColor& color_j = colors[static_cast<std::size_t>(j)];
            const bool distinct =
                color_i.r != color_j.r || color_i.g != color_j.g || color_i.b != color_j.b || color_i.a != color_j.a;
            CHECK(distinct);
        }
    }
}

TEST_CASE("Runtime stdlib: palette_color wraps out-of-range indices", "[runtime][stdlib][random]") {
    const auto wrapped  = stdlib::random::palette_color(11);
    const auto in_range = stdlib::random::palette_color(3);
    CHECK(wrapped.r == in_range.r);
    CHECK(wrapped.g == in_range.g);
    CHECK(wrapped.b == in_range.b);
    CHECK(wrapped.a == in_range.a);
}

TEST_CASE("Runtime stdlib: the renderer's camera basis is the rotation applied to -Z, level with world up",
          "[runtime][camera][entt]") {
    std::mt19937 rng{1234U};
    std::uniform_real_distribution<float> component{-1.0F, 1.0F};
    constexpr Vector3 kWorldUp{.x = 0.0F, .y = 1.0F, .z = 0.0F};
    for (int sample = 0; sample < 200; ++sample) {
        const Quaternion rotation = QuaternionNormalize(
            Quaternion{.x = component(rng), .y = component(rng), .z = component(rng), .w = component(rng)});
        const Vector3 forward = Vector3RotateByQuaternion(Vector3{.x = 0.0F, .y = 0.0F, .z = -1.0F}, rotation);
        const Vector3 right   = Vector3Normalize(Vector3CrossProduct(forward, kWorldUp));
        const Vector3 up      = Vector3CrossProduct(right, forward);

        const auto basis = entt_backend::camera_basis(rotation);
        CHECK(Vector3Distance(basis.forward, forward) < 1e-5F);
        CHECK(Vector3Distance(basis.right, right) < 1e-5F);
        CHECK(Vector3Distance(basis.up, up) < 1e-5F);

        const Vector3 position{.x = component(rng) * 10.0F, .y = component(rng) * 10.0F, .z = 3.0F};
        const Camera3D camera = entt_backend::camera_3d_from_pose(position, rotation, 50.0F);
        CHECK(camera.fovy == 50.0F);
        CHECK(camera.projection == CAMERA_PERSPECTIVE);
        CHECK(Vector3Distance(Vector3Subtract(camera.target, camera.position), forward) < 1e-5F);
        // The view matrix rows are what the GPU sees: right, up and backward.
        const Matrix view = MatrixLookAt(camera.position, camera.target, camera.up);
        CHECK(Vector3Distance(Vector3{.x = view.m0, .y = view.m4, .z = view.m8}, right) < 1e-4F);
        CHECK(Vector3Distance(Vector3{.x = view.m1, .y = view.m5, .z = view.m9}, up) < 1e-4F);
        CHECK(Vector3Distance(Vector3{.x = view.m2, .y = view.m6, .z = view.m10}, Vector3Negate(forward)) < 1e-4F);
    }
}

TEST_CASE("Runtime stdlib: a camera looking straight down takes right from its rotation", "[runtime][camera][entt]") {
    const Quaternion down = QuaternionFromAxisAngle(Vector3{.x = 1.0F, .y = 0.0F, .z = 0.0F}, -PI / 2.0F);
    const auto basis      = entt_backend::camera_basis(down);
    CHECK(Vector3Distance(basis.forward, Vector3{.x = 0.0F, .y = -1.0F, .z = 0.0F}) < 1e-5F);
    CHECK(Vector3Distance(basis.right, Vector3{.x = 1.0F, .y = 0.0F, .z = 0.0F}) < 1e-5F);
    CHECK(Vector3Distance(basis.up, Vector3{.x = 0.0F, .y = 0.0F, .z = -1.0F}) < 1e-5F);
}

TEST_CASE("Runtime stdlib: a 3D viewport projects with its own rectangle's aspect", "[runtime][camera][entt]") {
    const Camera3D camera = entt_backend::camera_3d_from_pose(
        Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F}, Quaternion{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F}, 60.0F);
    const Matrix wide = entt_backend::viewport_projection(camera, Rectangle{.x = 0.0F, .y = 0.0F, .width = 1280.0F, .height = 720.0F});
    const Matrix half = entt_backend::viewport_projection(camera, Rectangle{.x = 640.0F, .y = 0.0F, .width = 640.0F, .height = 720.0F});
    CHECK(wide.m5 == Catch::Approx(half.m5));
    CHECK(wide.m0 * 1280.0F / 720.0F == Catch::Approx(wide.m5));
    CHECK(half.m0 * 640.0F / 720.0F == Catch::Approx(half.m5));

    // The center pixel of the right half looks straight ahead.
    entt_backend::set_active_viewport_rect(Rectangle{.x = 640.0F, .y = 0.0F, .width = 640.0F, .height = 720.0F});
    const Ray center = entt_backend::screen_to_world_ray(Vector2{.x = 960.0F, .y = 360.0F}, camera);
    entt_backend::set_active_viewport_rect(Rectangle{});
    CHECK(center.direction.x == Catch::Approx(0.0F).margin(1e-5));
    CHECK(center.direction.y == Catch::Approx(0.0F).margin(1e-5));
    CHECK(center.direction.z == Catch::Approx(-1.0F));
}

TEST_CASE("Runtime stdlib: an orthographic camera shows a box of its height", "[runtime][camera][entt]") {
    constexpr Vector3 kOrigin{.x = 0.0F, .y = 0.0F, .z = 0.0F};
    constexpr Quaternion kIdentity{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    const Camera3D camera = entt_backend::camera_3d_from_pose(kOrigin, kIdentity, 60.0F, true, 20.0F);
    CHECK(camera.projection == CAMERA_ORTHOGRAPHIC);
    CHECK(camera.fovy == 20.0F);
    const Matrix projection =
        entt_backend::viewport_projection(camera, Rectangle{.x = 0.0F, .y = 0.0F, .width = 400.0F, .height = 200.0F});
    // Half the height up reaches the top edge; the 2:1 rectangle doubles the width.
    CHECK(projection.m5 * 10.0F == Catch::Approx(1.0F));
    CHECK(projection.m0 * 20.0F == Catch::Approx(1.0F));
    // No perspective divide: w stays 1 at every depth.
    CHECK(projection.m11 == 0.0F);
    CHECK(projection.m15 == 1.0F);
}

TEST_CASE("Runtime stdlib: an orthographic height at or below zero acts as 0.001", "[runtime][camera][entt]") {
    constexpr Vector3 kOrigin{.x = 0.0F, .y = 0.0F, .z = 0.0F};
    constexpr Quaternion kIdentity{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    for (const float height : {0.0F, -5.0F}) {
        CHECK(entt_backend::camera_3d_from_pose(kOrigin, kIdentity, 60.0F, true, height).fovy == 0.001F);
    }
}

TEST_CASE("Runtime stdlib: a perspective camera ignores the orthographic height", "[runtime][camera][entt]") {
    const Camera3D camera = entt_backend::camera_3d_from_pose(Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F},
                                                              Quaternion{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F},
                                                              60.0F,
                                                              false,
                                                              20.0F);
    CHECK(camera.projection == CAMERA_PERSPECTIVE);
    CHECK(camera.fovy == 60.0F);
}

TEST_CASE("Runtime stdlib: editor_raycast_3d without a registered impl returns null", "[runtime][editor][entt]") {
    entt::registry registry;
    entt_backend::register_editor_raycast_impl({});
    CHECK(entt_backend::editor_raycast_3d(registry, Vector2{.x = 100.0F, .y = 100.0F}, 1) == entt::entity{entt::null});
}

TEST_CASE("Runtime stdlib: editor_hit_test_2d without a registered impl returns null", "[runtime][editor][entt]") {
    entt::registry registry;
    entt_backend::register_editor_hit_test_impl({});
    CHECK(entt_backend::editor_hit_test_2d(registry, Vector2{.x = 50.0F, .y = 50.0F}, 1) == entt::entity{entt::null});
}

TEST_CASE("Runtime stdlib: editor_spawn_template without a registered impl returns null", "[runtime][editor][entt]") {
    entt::registry registry;
    entt_backend::register_editor_spawn_impl({});
    CHECK(entt_backend::editor_spawn_template(
              registry, "Enemy", Vector2{.x = 0.0F, .y = 0.0F}, Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F}) ==
          entt::entity{entt::null});
}

TEST_CASE("Runtime stdlib: consumed input state reset clears all consumed keys and buttons",
          "[runtime][editor][entt]") {
    entt_backend::reset_consumed_input();

    CHECK_FALSE(entt_backend::is_input_key_consumed(87));   // KEY_W — starts clear
    CHECK_FALSE(entt_backend::is_input_mouse_consumed(1));  // MOUSE_BUTTON_RIGHT — starts clear

    entt_backend::mark_input_key_consumed(87);
    entt_backend::mark_input_mouse_consumed(1);
    CHECK(entt_backend::is_input_key_consumed(87));
    CHECK(entt_backend::is_input_mouse_consumed(1));

    entt_backend::reset_consumed_input();
    CHECK_FALSE(entt_backend::is_input_key_consumed(87));
    CHECK_FALSE(entt_backend::is_input_mouse_consumed(1));
}

TEST_CASE("Runtime stdlib: mark_input_key_consumed is code-specific and does not affect other codes",
          "[runtime][editor][entt]") {
    entt_backend::reset_consumed_input();
    entt_backend::mark_input_key_consumed(65);  // KEY_A
    CHECK(entt_backend::is_input_key_consumed(65));
    CHECK_FALSE(entt_backend::is_input_key_consumed(66));   // KEY_B — not consumed
    CHECK_FALSE(entt_backend::is_input_mouse_consumed(0));  // mouse codes are separate
}

TEST_CASE("Runtime stdlib: editor camera rig lifecycle functions are safe without registered impls",
          "[runtime][editor][entt]") {
    entt::registry registry;
    entt_backend::register_editor_camera_enter_impl({});
    entt_backend::register_editor_camera_exit_impl({});
    entt_backend::register_editor_apply_camera_2d_impl({});
    entt_backend::register_editor_apply_camera_3d_impl({});
    entt_backend::register_editor_entity_position_2d_impl({});
    entt_backend::register_editor_entity_position_3d_impl({});

    // enter with no impl returns null and records null as rig
    const auto rig = entt_backend::editor_camera_enter(registry, false);
    CHECK(rig == entt::entity{entt::null});

    // apply and query with no impls don't crash and return zero values
    entt_backend::editor_apply_camera_2d(registry, Vector2{.x = 0.0F, .y = 0.0F}, 1.0F);
    entt_backend::editor_apply_camera_3d(
        registry, Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F}, Quaternion{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F});
    const auto pos2 = entt_backend::editor_entity_position_2d(registry, entt::entity{entt::null});
    CHECK(pos2.x == Catch::Approx(0.0F));
    CHECK(pos2.y == Catch::Approx(0.0F));
    const auto pos3 = entt_backend::editor_entity_position_3d(registry, entt::entity{entt::null});
    CHECK(pos3.x == Catch::Approx(0.0F));
    CHECK(pos3.z == Catch::Approx(0.0F));

    // exit with no impl doesn't crash
    entt_backend::editor_camera_exit(registry);
}

// ── Spatial query helpers (extract-spatial-query-helpers) ──────────────────────
// Behavioral coverage for the runtime search algorithms behind
// std.physics.flat.query / std.physics.volume.query, exercised directly
// against a real registry so a math regression fails here rather than only
// showing up as a generated-code text mismatch.

namespace {
struct SpatialPos2 {
    Vector2 position;
};
struct SpatialPos3 {
    Vector3 position;
};

// Spatial queries order their results by creation, so test entities carry an ordinal.
entt::entity create_ordered(entt::registry& registry) {
    const auto entity = registry.create();
    registry.emplace<entt_backend::CreationOrdinal>(entity, static_cast<std::uint64_t>(registry.storage<entt::entity>().size()));
    return entity;
}
}  // namespace

TEST_CASE("Runtime stdlib: query_nearest (2D) returns the closest entity and null on an empty view",
          "[runtime][stdlib][query][spatial]") {
    entt::registry registry;
    const auto near_e = create_ordered(registry);
    const auto mid_e  = create_ordered(registry);
    const auto far_e  = create_ordered(registry);
    registry.emplace<SpatialPos2>(near_e, Vector2{.x = 1.0F, .y = 0.0F});
    registry.emplace<SpatialPos2>(mid_e, Vector2{.x = 5.0F, .y = 0.0F});
    registry.emplace<SpatialPos2>(far_e, Vector2{.x = 10.0F, .y = 0.0F});

    auto position_of = [&](entt::entity e) { return registry.get<SpatialPos2>(e).position; };
    auto view        = registry.view<SpatialPos2>();
    CHECK(entt_backend::query_nearest(registry, view, Vector2{.x = 0.0F, .y = 0.0F}, position_of) == near_e);

    entt::registry empty_registry;
    auto empty_view = empty_registry.view<SpatialPos2>();
    CHECK(entt_backend::query_nearest(empty_registry, empty_view, Vector2{.x = 0.0F, .y = 0.0F}, position_of) ==
          entt::entity{entt::null});
}

TEST_CASE("Runtime stdlib: Closest gives an exact distance tie to the oldest entity",
          "[runtime][stdlib][query][spatial][native-result-ordering]") {
    entt::registry registry;
    const auto older = create_ordered(registry);
    const auto newer = create_ordered(registry);
    const auto far   = create_ordered(registry);

    entt_backend::Closest closest(registry);
    closest.offer(far, 3.0F);
    closest.offer(newer, 2.0F);
    closest.offer(older, 2.0F);
    CHECK(closest.entity() == older);

    entt_backend::Closest reversed(registry);
    reversed.offer(older, 2.0F);
    reversed.offer(newer, 2.0F);
    CHECK(reversed.entity() == older);
}

TEST_CASE("Runtime stdlib: query_nearest (3D) accounts for the z axis", "[runtime][stdlib][query][spatial][3d]") {
    entt::registry registry;
    const auto in_plane = create_ordered(registry);
    const auto off_axis = create_ordered(registry);
    registry.emplace<SpatialPos3>(in_plane, Vector3{.x = 1.0F, .y = 0.0F, .z = 0.0F});
    registry.emplace<SpatialPos3>(off_axis, Vector3{.x = 0.0F, .y = 0.0F, .z = 5.0F});

    auto position_of = [&](entt::entity e) { return registry.get<SpatialPos3>(e).position; };
    auto view        = registry.view<SpatialPos3>();
    CHECK(entt_backend::query_nearest(registry, view, Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F}, position_of) == in_plane);
}

TEST_CASE("Runtime stdlib: query_overlap_box (2D/3D) matches only entities within the half-extents",
          "[runtime][stdlib][query][spatial]") {
    entt::registry registry;
    const auto inside  = create_ordered(registry);
    const auto outside = create_ordered(registry);
    registry.emplace<SpatialPos2>(inside, Vector2{.x = 1.0F, .y = 1.0F});
    registry.emplace<SpatialPos2>(outside, Vector2{.x = 10.0F, .y = 10.0F});

    auto position_of = [&](entt::entity e) { return registry.get<SpatialPos2>(e).position; };
    auto view        = registry.view<SpatialPos2>();
    const auto hits  = entt_backend::query_overlap_box(registry, view, Vector2{.x = 0.0F, .y = 0.0F}, Vector2{.x = 4.0F, .y = 4.0F}, position_of);
    CHECK(hits.size() == 1);
    CHECK(std::ranges::find(hits, inside) != hits.end());

    entt::registry registry3d;
    const auto inside3d  = create_ordered(registry3d);
    const auto outside3d = create_ordered(registry3d);
    registry3d.emplace<SpatialPos3>(inside3d, Vector3{.x = 1.0F, .y = 1.0F, .z = 1.0F});
    registry3d.emplace<SpatialPos3>(outside3d, Vector3{.x = 1.0F, .y = 1.0F, .z = 10.0F});

    auto position_of_3d = [&](entt::entity e) { return registry3d.get<SpatialPos3>(e).position; };
    auto view3d         = registry3d.view<SpatialPos3>();
    const auto hits3d   = entt_backend::query_overlap_box(registry3d, view3d, Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F}, Vector3{.x = 4.0F, .y = 4.0F, .z = 4.0F}, position_of_3d);
    CHECK(hits3d.size() == 1);
    CHECK(std::ranges::find(hits3d, inside3d) != hits3d.end());
}

TEST_CASE("Runtime stdlib: query_overlap_circle matches only entities within the radius",
          "[runtime][stdlib][query][spatial]") {
    entt::registry registry;
    const auto inside  = create_ordered(registry);
    const auto outside = create_ordered(registry);
    registry.emplace<SpatialPos2>(inside, Vector2{.x = 1.0F, .y = 0.0F});
    registry.emplace<SpatialPos2>(outside, Vector2{.x = 10.0F, .y = 0.0F});

    auto position_of = [&](entt::entity e) { return registry.get<SpatialPos2>(e).position; };
    auto view        = registry.view<SpatialPos2>();
    const auto hits  = entt_backend::query_overlap_circle(registry, view, Vector2{.x = 0.0F, .y = 0.0F}, 2.0F, position_of);
    CHECK(hits.size() == 1);
    CHECK(std::ranges::find(hits, inside) != hits.end());
}

TEST_CASE("Runtime stdlib: query_overlap_sphere matches only entities within the radius",
          "[runtime][stdlib][query][spatial][3d]") {
    entt::registry registry;
    const auto inside  = create_ordered(registry);
    const auto outside = create_ordered(registry);
    registry.emplace<SpatialPos3>(inside, Vector3{.x = 1.0F, .y = 0.0F, .z = 0.0F});
    registry.emplace<SpatialPos3>(outside, Vector3{.x = 10.0F, .y = 0.0F, .z = 0.0F});

    auto position_of = [&](entt::entity e) { return registry.get<SpatialPos3>(e).position; };
    auto view        = registry.view<SpatialPos3>();
    const auto hits =
        entt_backend::query_overlap_sphere(registry, view, Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F}, 2.0F, position_of);
    CHECK(hits.size() == 1);
    CHECK(std::ranges::find(hits, inside) != hits.end());
}

TEST_CASE("Runtime stdlib: query_raycast (2D) hits an entity within the perpendicular threshold and max_dist",
          "[runtime][stdlib][query][spatial]") {
    entt::registry registry;
    const auto on_ray     = create_ordered(registry);
    const auto off_ray    = create_ordered(registry);
    const auto behind_ray = create_ordered(registry);
    const auto too_far    = create_ordered(registry);
    registry.emplace<SpatialPos2>(on_ray, Vector2{.x = 5.0F, .y = 0.0F});
    registry.emplace<SpatialPos2>(off_ray, Vector2{.x = 5.0F, .y = 5.0F});
    registry.emplace<SpatialPos2>(behind_ray, Vector2{.x = -5.0F, .y = 0.0F});
    registry.emplace<SpatialPos2>(too_far, Vector2{.x = 50.0F, .y = 0.0F});

    auto position_of = [&](entt::entity e) { return registry.get<SpatialPos2>(e).position; };
    auto view        = registry.view<SpatialPos2>();
    const auto hit   = entt_backend::query_raycast(registry, view, Vector2{.x = 0.0F, .y = 0.0F}, Vector2{.x = 1.0F, .y = 0.0F}, 20.0F, position_of);
    CHECK(hit == on_ray);
}

TEST_CASE("Runtime stdlib: query_raycast (3D) hits an entity within the perpendicular threshold and max_dist",
          "[runtime][stdlib][query][spatial][3d]") {
    entt::registry registry;
    const auto on_ray  = create_ordered(registry);
    const auto off_ray = create_ordered(registry);
    registry.emplace<SpatialPos3>(on_ray, Vector3{.x = 5.0F, .y = 0.0F, .z = 0.0F});
    registry.emplace<SpatialPos3>(off_ray, Vector3{.x = 5.0F, .y = 5.0F, .z = 5.0F});

    auto position_of = [&](entt::entity e) { return registry.get<SpatialPos3>(e).position; };
    auto view        = registry.view<SpatialPos3>();
    const auto hit   = entt_backend::query_raycast(registry, view, Vector3{.x = 0.0F, .y = 0.0F, .z = 0.0F}, Vector3{.x = 1.0F, .y = 0.0F, .z = 0.0F}, 20.0F, position_of);
    CHECK(hit == on_ray);
}

// ── Hierarchy propagation (quaternion-rotation-semantics) ──────────────────────
// HierarchyFixture's callbacks mirror the volume bindings system_emitter.cpp
// generates, so a drift/normalization regression fails here rather than only
// showing up as a generated-code text mismatch.

namespace {
struct HierarchyParent {
    entt::entity parent{entt::null};
};
struct HierarchyLocalTransform {
    Vector3 position{};
    Quat rotation{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    Vector3 scale{.x = 1.0F, .y = 1.0F, .z = 1.0F};
};
struct HierarchyWorldTransform {
    Vector3 position{};
    Quat rotation{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    Vector3 scale{.x = 1.0F, .y = 1.0F, .z = 1.0F};
};
struct HierarchyScopeRoot {};

struct HierarchyFixture {
    entt::registry registry;

    // Connected before any Parent exists, so siblings keep their creation order.
    HierarchyFixture() {
        (void)index();
    }

    entt_backend::HierarchyIndex& index() {
        return entt_backend::hierarchy_index<HierarchyParent>(registry);
    }

    entt::entity pose_root(Vector3 position) {
        const auto entity = registry.create();
        registry.emplace<HierarchyWorldTransform>(entity, HierarchyWorldTransform{.position = position});
        return entity;
    }

    entt::entity child(entt::entity parent, HierarchyLocalTransform local) {
        const auto entity = registry.create();
        registry.emplace<HierarchyParent>(entity, HierarchyParent{.parent = parent});
        registry.emplace<HierarchyLocalTransform>(entity, local);
        registry.emplace<HierarchyWorldTransform>(entity, HierarchyWorldTransform{});
        return entity;
    }

    Vector3 world_position(entt::entity entity) {
        return registry.get<HierarchyWorldTransform>(entity).position;
    }

    [[nodiscard]] entt_backend::HierarchyPropagation propagation() {
        return {
            .has_local_world =
                [this](entt::entity e) { return registry.all_of<HierarchyLocalTransform, HierarchyWorldTransform>(e); },
            .has_world = [this](entt::entity e) { return registry.all_of<HierarchyWorldTransform>(e); },
            .copy_local =
                [this](entt::entity e) {
                    const auto& local = registry.get<HierarchyLocalTransform>(e);
                    auto& world       = registry.get<HierarchyWorldTransform>(e);
                    world.position    = local.position;
                    world.rotation    = local.rotation;
                    world.scale       = local.scale;
                },
            .accumulate_from_parent =
                [this](entt::entity parent_entity, entt::entity e) {
                    const auto& local        = registry.get<HierarchyLocalTransform>(e);
                    auto& world              = registry.get<HierarchyWorldTransform>(e);
                    const auto& parent_world = registry.get<HierarchyWorldTransform>(parent_entity);
                    world.position           = Vector3{
                        .x = parent_world.position.x + local.position.x,
                        .y = parent_world.position.y + local.position.y,
                        .z = parent_world.position.z + local.position.z,
                    };
                    world.rotation = stdlib::math::quat::compose(parent_world.rotation, local.rotation);
                    world.scale    = Vector3{
                        .x = parent_world.scale.x * local.scale.x,
                        .y = parent_world.scale.y * local.scale.y,
                        .z = parent_world.scale.z * local.scale.z,
                    };
                },
        };
    }

    void propagate() {
        for (const auto strategy :
             {entt_backend::HierarchyStrategy::CreationSweep, entt_backend::HierarchyStrategy::DepthOrder}) {
            entt_backend::propagate_hierarchy<HierarchyWorldTransform>(registry, index(), propagation(), strategy);
        }
    }

    void propagate_below_scope_roots() {
        const auto roots = registry.view<HierarchyScopeRoot>();
        const std::vector<entt::entity> scope_roots(roots.begin(), roots.end());
        entt_backend::propagate_hierarchy_below(index(), propagation(), scope_roots, [this](entt::entity e) {
            return registry.all_of<HierarchyScopeRoot>(e);
        });
    }
};

void check_position(Vector3 actual, Vector3 expected) {
    CHECK(actual.x == Catch::Approx(expected.x));
    CHECK(actual.y == Catch::Approx(expected.y));
    CHECK(actual.z == Catch::Approx(expected.z));
}
}  // namespace

TEST_CASE("Runtime stdlib: propagate_hierarchy composes quaternion rotation through a multi-level volume parent chain",
          "[runtime][backend][hierarchy][quat]") {
    HierarchyFixture fixture;
    auto& registry = fixture.registry;

    const auto root = registry.create();
    registry.emplace<HierarchyLocalTransform>(
        root,
        HierarchyLocalTransform{
            .rotation = stdlib::math::quat::from_axis_angle(Vector3{.x = 0.0F, .y = 1.0F, .z = 0.0F}, 0.7F),
        });
    registry.emplace<HierarchyWorldTransform>(root, HierarchyWorldTransform{});
    const auto child = fixture.child(
        root,
        HierarchyLocalTransform{
            .position = Vector3{.x = 1.0F, .y = 0.0F, .z = 0.0F},
            .rotation = stdlib::math::quat::from_axis_angle(Vector3{.x = 1.0F, .y = 0.0F, .z = 0.0F}, 0.9F),
        });
    const auto grandchild = fixture.child(
        child,
        HierarchyLocalTransform{
            .position = Vector3{.x = 0.0F, .y = 1.0F, .z = 0.0F},
            .rotation = stdlib::math::quat::from_axis_angle(Vector3{.x = 0.0F, .y = 0.0F, .z = 1.0F}, 1.1F),
        });

    fixture.propagate();

    auto length_squared_of = [](Quat q) { return (q.x * q.x) + (q.y * q.y) + (q.z * q.z) + (q.w * q.w); };
    CHECK(length_squared_of(registry.get<HierarchyWorldTransform>(root).rotation) == Catch::Approx(1.0F));
    CHECK(length_squared_of(registry.get<HierarchyWorldTransform>(child).rotation) == Catch::Approx(1.0F));
    CHECK(length_squared_of(registry.get<HierarchyWorldTransform>(grandchild).rotation) == Catch::Approx(1.0F));

    const auto expected_child_world = stdlib::math::quat::compose(
        registry.get<HierarchyLocalTransform>(root).rotation, registry.get<HierarchyLocalTransform>(child).rotation);
    const auto expected_grandchild_world =
        stdlib::math::quat::compose(expected_child_world, registry.get<HierarchyLocalTransform>(grandchild).rotation);
    const auto actual_grandchild_world = registry.get<HierarchyWorldTransform>(grandchild).rotation;
    CHECK(actual_grandchild_world.x == Catch::Approx(expected_grandchild_world.x));
    CHECK(actual_grandchild_world.y == Catch::Approx(expected_grandchild_world.y));
    CHECK(actual_grandchild_world.z == Catch::Approx(expected_grandchild_world.z));
    CHECK(actual_grandchild_world.w == Catch::Approx(expected_grandchild_world.w));
}

TEST_CASE("Runtime stdlib: propagate_hierarchy composes children onto a pose root and never writes it",
          "[runtime][backend][hierarchy]") {
    HierarchyFixture fixture;
    const auto root = fixture.pose_root(Vector3{.x = 5.0F, .y = 0.0F, .z = 0.0F});
    const auto child =
        fixture.child(root, HierarchyLocalTransform{.position = Vector3{.x = 0.0F, .y = -1.0F, .z = 0.0F}});

    fixture.propagate();

    check_position(fixture.world_position(child), Vector3{.x = 5.0F, .y = -1.0F, .z = 0.0F});
    check_position(fixture.world_position(root), Vector3{.x = 5.0F, .y = 0.0F, .z = 0.0F});
}

TEST_CASE("Runtime stdlib: propagate_hierarchy_below derives only subtrees under scope roots",
          "[runtime][backend][hierarchy]") {
    HierarchyFixture fixture;
    auto& registry = fixture.registry;

    // A scope root with its own LocalTransform keeps the world pose rules wrote.
    const auto body = fixture.pose_root(Vector3{.x = 1.0F, .y = 2.0F, .z = 3.0F});
    registry.emplace<HierarchyScopeRoot>(body);
    registry.emplace<HierarchyLocalTransform>(body);
    const auto hurtbox =
        fixture.child(body, HierarchyLocalTransform{.position = Vector3{.x = 0.0F, .y = 1.0F, .z = 0.0F}});
    const auto crest =
        fixture.child(hurtbox, HierarchyLocalTransform{.position = Vector3{.x = 0.0F, .y = 0.5F, .z = 0.0F}});

    const auto cart = fixture.pose_root(Vector3{.x = 9.0F, .y = 0.0F, .z = 0.0F});
    const auto load =
        fixture.child(cart, HierarchyLocalTransform{.position = Vector3{.x = 0.0F, .y = 1.0F, .z = 0.0F}});
    const auto orphan = fixture.child(entt::null, HierarchyLocalTransform{.position = Vector3{.x = 7.0F}});

    fixture.propagate_below_scope_roots();

    check_position(fixture.world_position(body), Vector3{.x = 1.0F, .y = 2.0F, .z = 3.0F});
    check_position(fixture.world_position(hurtbox), Vector3{.x = 1.0F, .y = 3.0F, .z = 3.0F});
    check_position(fixture.world_position(crest), Vector3{.x = 1.0F, .y = 3.5F, .z = 3.0F});
    check_position(fixture.world_position(load), Vector3{});
    check_position(fixture.world_position(orphan), Vector3{});
}

TEST_CASE("Runtime stdlib: sequence reproducibility", "[runtime][stdlib][random]") {
    auto rng_a = stdlib::random::seeded(5);
    auto rng_b = stdlib::random::seeded(5);

    const auto dist = stdlib::random::uniform(0.0F, 1.0F);
    for (int i = 0; i < 20; ++i) {
        rng_a          = stdlib::random::advance(rng_a);
        rng_b          = stdlib::random::advance(rng_b);
        const float va = stdlib::random::sample(rng_a, dist);
        const float vb = stdlib::random::sample(rng_b, dist);
        CHECK(va == Catch::Approx(vb));
    }
}

// ── Opt-in model playback: controlled fake-clip interval arithmetic ───────────
// (add-model-animation-lifecycle-events). No asset loading, no ECS, no GL —
// advance_model_playback/resolve_playback_baseline are pure functions over
// caller-supplied durations/cues, exercised the same way PointerCandidate's
// pure sort/blocking rules are above.

namespace {
using entt_backend::AnimationCueEntry;
using entt_backend::ModelPlaybackBookkeeping;
using entt_backend::PlaybackAdvanceResult;

const std::vector<AnimationCueEntry>& left_right_cues() {
    static const std::vector<AnimationCueEntry> value{
        {.clip = 0, .time = 0.25F, .name = "left"},
        {.clip = 0, .time = 0.75F, .name = "right"},
    };
    return value;
}
const std::vector<AnimationCueEntry>& mid_cue() {
    static const std::vector<AnimationCueEntry> value{{.clip = 0, .time = 0.5F, .name = "mid"}};
    return value;
}
}  // namespace

TEST_CASE("Runtime stdlib: model playback forward loop crosses multiple cues in order",
          "[runtime][entt][dsl-model-animation-events]") {
    const auto result = entt_backend::advance_model_playback(0.0F, 1.0F, 1.0F, false, left_right_cues());
    REQUIRE(result.crossed_cue_names.size() == 2);
    CHECK(result.crossed_cue_names[0] == "left");
    CHECK(result.crossed_cue_names[1] == "right");
    CHECK(result.new_time == Catch::Approx(0.0F).margin(1e-5));
    CHECK_FALSE(result.completed);
    CHECK_FALSE(result.capped);
}

TEST_CASE("Runtime stdlib: model playback reverse loop crosses cues back to front",
          "[runtime][entt][dsl-model-animation-events]") {
    // old_time=1.0 normalizes to 0.0 (the same loop phase); moving back a
    // full duration returns to that same phase, i.e. 0.0, not 1.0.
    const auto result = entt_backend::advance_model_playback(1.0F, -1.0F, 1.0F, false, left_right_cues());
    REQUIRE(result.crossed_cue_names.size() == 2);
    CHECK(result.crossed_cue_names[0] == "right");
    CHECK(result.crossed_cue_names[1] == "left");
    CHECK(result.new_time == Catch::Approx(0.0F).margin(1e-5));
}

TEST_CASE("Runtime stdlib: model playback loop crossing wraps and re-crosses next traversal's cue",
          "[runtime][entt][dsl-model-animation-events]") {
    // duration=1.0, old=0.9, delta=+0.3 => crosses 1.0 (wrap) then 0.2.
    const std::vector<AnimationCueEntry> cues{{.clip = 0, .time = 0.2F, .name = "step"}};
    const auto result = entt_backend::advance_model_playback(0.9F, 0.3F, 1.0F, false, cues);
    REQUIRE(result.crossed_cue_names.size() == 1);
    CHECK(result.crossed_cue_names[0] == "step");
    CHECK(result.new_time == Catch::Approx(0.2F).margin(1e-5));
    CHECK_FALSE(result.completed);
}

TEST_CASE("Runtime stdlib: model playback loop reverse wrap exactly to the start normalizes to zero, not duration",
          "[runtime][entt][dsl-model-animation-events]") {
    // Reaching exactly 0 from a reverse step must land in the canonical
    // [0, duration) range, not the duration endpoint upload_skinned_pose
    // treats as an Once-completion marker.
    const auto result = entt_backend::advance_model_playback(0.5F, -0.5F, 1.0F, false, {});
    CHECK(result.new_time == Catch::Approx(0.0F).margin(1e-5));

    // With leftover budget, the wrap still continues walking backward from
    // duration rather than getting stuck.
    const std::vector<AnimationCueEntry> cues{{.clip = 0, .time = 0.8F, .name = "late"}};
    const auto continued = entt_backend::advance_model_playback(0.3F, -0.5F, 1.0F, false, cues);
    REQUIRE(continued.crossed_cue_names.size() == 1);
    CHECK(continued.crossed_cue_names[0] == "late");
    CHECK(continued.new_time == Catch::Approx(0.8F).margin(1e-5));
}

TEST_CASE("Runtime stdlib: model playback equal-time cues cross in caller-supplied (creation) order",
          "[runtime][entt][dsl-model-animation-events]") {
    const std::vector<AnimationCueEntry> cues{
        {.clip = 0, .time = 0.5F, .name = "first-created"},
        {.clip = 0, .time = 0.5F, .name = "second-created"},
    };
    const auto result = entt_backend::advance_model_playback(0.0F, 1.0F, 1.0F, false, cues);
    REQUIRE(result.crossed_cue_names.size() == 2);
    CHECK(result.crossed_cue_names[0] == "first-created");
    CHECK(result.crossed_cue_names[1] == "second-created");
}

TEST_CASE("Runtime stdlib: model playback Once forward clamps at duration and completes once",
          "[runtime][entt][dsl-model-animation-events]") {
    const auto result = entt_backend::advance_model_playback(0.8F, 0.5F, 1.0F, true, mid_cue());
    CHECK(result.new_time == Catch::Approx(1.0F));
    CHECK(result.completed);
    CHECK(result.crossed_cue_names.empty());

    // Already parked at the endpoint: calling again must not re-fire completion.
    const auto again = entt_backend::advance_model_playback(1.0F, 0.5F, 1.0F, true, mid_cue());
    CHECK(again.new_time == Catch::Approx(1.0F));
    CHECK_FALSE(again.completed);
    CHECK(again.crossed_cue_names.empty());
}

TEST_CASE("Runtime stdlib: model playback Once crosses a cue and completes in the same update",
          "[runtime][entt][dsl-model-animation-events]") {
    // The cue sits between old_time and duration, so one update both crosses
    // it and reaches the endpoint; the result must carry both, with the
    // marker available to the caller before it looks at `completed` (the
    // codegen call site emits crossed_cue_names first, then AnimationFinished
    // — see is_model_animation in system_emitter.cpp).
    const std::vector<AnimationCueEntry> cues{{.clip = 0, .time = 0.9F, .name = "landing"}};
    const auto result = entt_backend::advance_model_playback(0.8F, 0.5F, 1.0F, true, cues);
    REQUIRE(result.crossed_cue_names.size() == 1);
    CHECK(result.crossed_cue_names[0] == "landing");
    CHECK(result.completed);
    CHECK(result.new_time == Catch::Approx(1.0F));
}

TEST_CASE("Runtime stdlib: model playback Once reverse clamps at zero and completes once",
          "[runtime][entt][dsl-model-animation-events]") {
    const std::vector<AnimationCueEntry> cues{};
    const auto result = entt_backend::advance_model_playback(0.2F, -0.5F, 1.0F, true, cues);
    CHECK(result.new_time == Catch::Approx(0.0F));
    CHECK(result.completed);

    const auto again = entt_backend::advance_model_playback(0.0F, -0.5F, 1.0F, true, cues);
    CHECK(again.new_time == Catch::Approx(0.0F));
    CHECK_FALSE(again.completed);
}

TEST_CASE("Runtime stdlib: model playback Once still completes from an out-of-range seek past the endpoint",
          "[runtime][entt][dsl-model-animation-events]") {
    // An authored seek can write ModelAnimator.time to anything, including
    // past the clip's own duration/zero. The engine's own clamp never
    // produces such a value, but a seek can, and completion must still fire
    // exactly once rather than silently stalling forever (old_time was never
    // "less than duration" to begin with).
    const auto forward = entt_backend::advance_model_playback(2.0F, 0.5F, 1.0F, true, {});
    CHECK(forward.new_time == Catch::Approx(1.0F));
    CHECK(forward.completed);

    const auto forward_again = entt_backend::advance_model_playback(1.0F, 0.5F, 1.0F, true, {});
    CHECK_FALSE(forward_again.completed);

    const auto reverse = entt_backend::advance_model_playback(-1.0F, -0.5F, 1.0F, true, {});
    CHECK(reverse.new_time == Catch::Approx(0.0F));
    CHECK(reverse.completed);

    const auto reverse_again = entt_backend::advance_model_playback(0.0F, -0.5F, 1.0F, true, {});
    CHECK_FALSE(reverse_again.completed);
}

TEST_CASE("Runtime stdlib: model playback paused or zero-speed advancement is a no-op",
          "[runtime][entt][dsl-model-animation-events]") {
    const auto result = entt_backend::advance_model_playback(0.3F, 0.0F, 1.0F, false, mid_cue());
    CHECK(result.new_time == Catch::Approx(0.3F));
    CHECK(result.crossed_cue_names.empty());
    CHECK_FALSE(result.completed);
    CHECK_FALSE(result.capped);
}

TEST_CASE("Runtime stdlib: model playback stays total on non-positive duration and non-finite inputs",
          "[runtime][entt][dsl-model-animation-events]") {
    const auto zero_duration = entt_backend::advance_model_playback(0.3F, 0.5F, 0.0F, false, mid_cue());
    CHECK(zero_duration.new_time == Catch::Approx(0.3F));
    CHECK(zero_duration.crossed_cue_names.empty());

    const auto negative_duration = entt_backend::advance_model_playback(0.3F, 0.5F, -1.0F, false, mid_cue());
    CHECK(negative_duration.new_time == Catch::Approx(0.3F));

    const auto nan_delta = entt_backend::advance_model_playback(0.3F, std::nanf(""), 1.0F, false, mid_cue());
    CHECK(nan_delta.new_time == Catch::Approx(0.3F));

    const auto nan_time = entt_backend::advance_model_playback(std::nanf(""), 0.5F, 1.0F, false, mid_cue());
    CHECK(nan_time.crossed_cue_names.empty());
}

TEST_CASE("Runtime stdlib: model playback caps loop advancement at 64 durations and flags it",
          "[runtime][entt][dsl-model-animation-events]") {
    const auto capped   = entt_backend::advance_model_playback(0.0F, 100.0F, 1.0F, false, mid_cue());
    const auto expected = entt_backend::advance_model_playback(0.0F, 64.0F, 1.0F, false, mid_cue());
    CHECK(capped.capped);
    CHECK(capped.new_time == Catch::Approx(expected.new_time).margin(1e-4));
    CHECK(capped.crossed_cue_names.size() == expected.crossed_cue_names.size());
    CHECK_FALSE(expected.capped);
}

TEST_CASE("Runtime stdlib: model playback baseline resolution detects interruption, seek, and continuation",
          "[runtime][entt][dsl-model-animation-events]") {
    SECTION("first tick ever establishes the authored baseline") {
        const ModelPlaybackBookkeeping fresh{};
        const auto baseline = entt_backend::resolve_playback_baseline(0, 0, 0.3F, fresh);
        CHECK(baseline.time == Catch::Approx(0.3F));
        CHECK_FALSE(baseline.completed);
    }

    SECTION("normal continuation reuses the committed time and latch") {
        const ModelPlaybackBookkeeping prior{.prior_clip = 2, .prior_revision = 0, .prior_time = 0.5F, .completed = false};
        const auto baseline = entt_backend::resolve_playback_baseline(2, 0, 0.5F, prior);
        CHECK(baseline.time == Catch::Approx(0.5F));
        CHECK_FALSE(baseline.completed);
    }

    SECTION("authored time diverging from committed time is an explicit seek") {
        const ModelPlaybackBookkeeping prior{.prior_clip = 2, .prior_revision = 0, .prior_time = 0.5F, .completed = false};
        const auto baseline = entt_backend::resolve_playback_baseline(2, 0, 0.9F, prior);
        CHECK(baseline.time == Catch::Approx(0.9F));
        CHECK_FALSE(baseline.completed);
    }

    SECTION("a seek while completed leaves the completion latch alone") {
        const ModelPlaybackBookkeeping prior{.prior_clip = 2, .prior_revision = 0, .prior_time = 1.0F, .completed = true};
        const auto baseline = entt_backend::resolve_playback_baseline(2, 0, 0.1F, prior);
        CHECK(baseline.time == Catch::Approx(0.1F));
        CHECK(baseline.completed);
    }

    SECTION("clip interruption clears completion and restarts at authored time") {
        const ModelPlaybackBookkeeping prior{.prior_clip = 2, .prior_revision = 0, .prior_time = 1.0F, .completed = true};
        const auto baseline = entt_backend::resolve_playback_baseline(5, 0, 0.2F, prior);
        CHECK(baseline.time == Catch::Approx(0.2F));
        CHECK_FALSE(baseline.completed);
    }

    SECTION("revision restart clears completion and restarts at authored time") {
        const ModelPlaybackBookkeeping prior{.prior_clip = 2, .prior_revision = 3, .prior_time = 1.0F, .completed = true};
        const auto baseline = entt_backend::resolve_playback_baseline(2, 4, 0.0F, prior);
        CHECK(baseline.time == Catch::Approx(0.0F));
        CHECK_FALSE(baseline.completed);
    }
}

namespace {
struct CueTestParent {
    entt::entity parent{entt::null};
};
struct CueTestAnimationCue {
    int clip{};
    float time{};
    std::string name;
};

entt::entity spawn_cue_child(entt::registry& registry,
                             const entt::entity owner,
                             const int clip,
                             const float time,
                             const std::string& name) {
    const auto child = registry.create();
    registry.emplace<CueTestParent>(child, owner);
    registry.emplace<CueTestAnimationCue>(child, clip, time, name);
    registry.emplace<entt_backend::CreationOrdinal>(child, entt_backend::generated_next_creation_ordinal());
    return child;
}
}  // namespace

TEST_CASE("Runtime stdlib: animation cue cache validates, sorts, and only rebuilds on real change",
          "[runtime][entt][dsl-model-animation-events]") {
    auto& asset_registry = shared_asset_registry();
    asset_registry.clear();
    entt_backend::reset_render_debug_state();

    const auto robot_path = (repo_root() / "examples/model-renderer/art/robot.glb").string();
    REQUIRE(fs::exists(robot_path));
    constexpr int kHandle = 210;
    asset_registry.register_model(kHandle, robot_path, kHandle);

    entt::registry registry;
    const auto owner = registry.create();
    entt_backend::AnimationCueCache cache;

    SECTION("a valid interior cue is accepted and cached") {
        spawn_cue_child(registry, owner, 3, 0.1F, "liftoff");
        const auto& entries =
            entt_backend::refresh_animation_cue_cache<CueTestParent, CueTestAnimationCue>(registry, owner, kHandle, cache);
        REQUIRE(entries.size() == 1);
        CHECK(entries[0].clip == 3);
        CHECK(entries[0].name == "liftoff");
        CHECK(entt_backend::render_debug_state().model_diagnostics.empty());
    }

    SECTION("an out-of-range cue time is diagnosed once per revision and excluded") {
        spawn_cue_child(registry, owner, 3, 0.1F, "liftoff");
        const auto invalid = spawn_cue_child(registry, owner, 3, 999.0F, "too-late");

        const auto& first = entt_backend::refresh_animation_cue_cache<CueTestParent, CueTestAnimationCue>(
            registry, owner, kHandle, cache);
        REQUIRE(first.size() == 1);
        CHECK(first[0].name == "liftoff");
        REQUIRE(entt_backend::render_debug_state().model_diagnostics.size() == 1);

        // Unchanged snapshot: no re-validation, no repeated diagnostic.
        const auto& second = entt_backend::refresh_animation_cue_cache<CueTestParent, CueTestAnimationCue>(
            registry, owner, kHandle, cache);
        CHECK(second.size() == 1);
        CHECK(entt_backend::render_debug_state().model_diagnostics.size() == 1);

        // Value change (the cue's own field, not structural) makes it valid.
        registry.get<CueTestAnimationCue>(invalid).time = 0.2F;
        const auto& third = entt_backend::refresh_animation_cue_cache<CueTestParent, CueTestAnimationCue>(
            registry, owner, kHandle, cache);
        REQUIRE(third.size() == 2);
        CHECK(entt_backend::render_debug_state().model_diagnostics.size() == 1);
    }

    SECTION("an invalid clip index degrades to a 0 duration and is diagnosed") {
        spawn_cue_child(registry, owner, 999, 0.1F, "bad-clip");
        const auto& entries = entt_backend::refresh_animation_cue_cache<CueTestParent, CueTestAnimationCue>(
            registry, owner, kHandle, cache);
        CHECK(entries.empty());
        CHECK(entt_backend::render_debug_state().model_diagnostics.size() == 1);
    }

    SECTION("equal-time cues sort by child creation order") {
        spawn_cue_child(registry, owner, 3, 0.3F, "first-created");
        spawn_cue_child(registry, owner, 3, 0.1F, "second-created");
        spawn_cue_child(registry, owner, 3, 0.3F, "third-created");
        const auto& entries = entt_backend::refresh_animation_cue_cache<CueTestParent, CueTestAnimationCue>(
            registry, owner, kHandle, cache);
        REQUIRE(entries.size() == 3);
        CHECK(entries[0].name == "second-created");
        CHECK(entries[1].name == "first-created");
        CHECK(entries[2].name == "third-created");
    }

    asset_registry.clear();
    entt_backend::reset_render_debug_state();
}
TEST_CASE("reduce: integer sums wrap, so fold order does not matter", "[runtime][rule-reduce]") {
    constexpr int top    = std::numeric_limits<int>::max();
    constexpr int bottom = std::numeric_limits<int>::min();
    STATIC_CHECK(cactus::num::add(cactus::num::add(top, 1), -1) == top);
    STATIC_CHECK(cactus::num::add(cactus::num::add(top, -1), 1) == top);
    STATIC_CHECK(cactus::num::add(cactus::num::add(bottom, -1), 1) == bottom);
}

TEST_CASE("reduce: best takes a strictly higher key and skips NaN", "[runtime][rule-reduce]") {
    STATIC_CHECK(reduce::improves(1, 9, false));
    STATIC_CHECK(reduce::improves(5, 3, true));
    STATIC_CHECK_FALSE(reduce::improves(3, 3, true));
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(reduce::improves(-1.0F, 0.0F, false));
    CHECK(reduce::improves(2.5F, 2.0F, true));
    CHECK_FALSE(reduce::improves(2.0F, 2.0F, true));
    CHECK_FALSE(reduce::improves(nan, 0.0F, false));
    CHECK_FALSE(reduce::improves(nan, 0.0F, true));
}

TEST_CASE("reduce: float min and max propagate NaN", "[runtime][rule-reduce]") {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(std::isnan(reduce::min(nan, 1.0F)));
    CHECK(std::isnan(reduce::min(1.0F, nan)));
    CHECK(std::isnan(reduce::max(reduce::max(2.0F, nan), 5.0F)));
    CHECK(reduce::min(2.0F, -1.0F) == -1.0F);
    CHECK(reduce::max(2.0F, -1.0F) == 2.0F);
    STATIC_CHECK(reduce::min(3, -4) == -4);
    STATIC_CHECK(reduce::max(3, -4) == 3);
}
TEST_CASE("num: integer add, sub, mul and neg wrap modulo 2^32", "[runtime][numeric-semantics]") {
    constexpr int top    = std::numeric_limits<int>::max();
    constexpr int bottom = std::numeric_limits<int>::min();
    STATIC_CHECK(cactus::num::add(top, 1) == bottom);
    STATIC_CHECK(cactus::num::add(bottom, -1) == top);
    STATIC_CHECK(cactus::num::sub(bottom, 1) == top);
    STATIC_CHECK(cactus::num::sub(top, -1) == bottom);
    STATIC_CHECK(cactus::num::mul(65536, 65536) == 0);
    STATIC_CHECK(cactus::num::mul(top, 2) == -2);
    STATIC_CHECK(cactus::num::neg(bottom) == bottom);
    STATIC_CHECK(cactus::num::neg(top) == bottom + 1);
    STATIC_CHECK(cactus::num::add(2, 3) == 5);
    STATIC_CHECK(cactus::num::mul(-6, 7) == -42);
}

TEST_CASE("num: integer division rounds toward minus infinity", "[runtime][numeric-semantics]") {
    STATIC_CHECK(cactus::num::div(7, 2) == 3);
    STATIC_CHECK(cactus::num::mod(7, 2) == 1);
    STATIC_CHECK(cactus::num::div(-7, 2) == -4);
    STATIC_CHECK(cactus::num::mod(-7, 2) == 1);
    STATIC_CHECK(cactus::num::div(7, -2) == -4);
    STATIC_CHECK(cactus::num::mod(7, -2) == -1);
    STATIC_CHECK(cactus::num::div(-7, -2) == 3);
    STATIC_CHECK(cactus::num::mod(-7, -2) == -1);
    STATIC_CHECK(cactus::num::div(-8, 2) == -4);
    STATIC_CHECK(cactus::num::mod(-8, 2) == 0);
    STATIC_CHECK(cactus::num::mod(-1, 8) == 7);
}

TEST_CASE("num: integer division by zero and INT_MIN / -1 are defined", "[runtime][numeric-semantics]") {
    constexpr int bottom = std::numeric_limits<int>::min();
    STATIC_CHECK(cactus::num::div(5, 0) == 0);
    STATIC_CHECK(cactus::num::mod(5, 0) == 5);
    STATIC_CHECK(cactus::num::div(-5, 0) == 0);
    STATIC_CHECK(cactus::num::mod(-5, 0) == -5);
    STATIC_CHECK(cactus::num::div(bottom, -1) == bottom);
    STATIC_CHECK(cactus::num::mod(bottom, -1) == 0);
}

TEST_CASE("num: a == div(a, b) * b + mod(a, b) for every pair", "[runtime][numeric-semantics]") {
    constexpr int top    = std::numeric_limits<int>::max();
    constexpr int bottom = std::numeric_limits<int>::min();
    constexpr std::array<int, 13> values{0, 1, -1, 2, -2, 7, -7, 8, -8, top, bottom, top - 1, bottom + 1};
    for (const int a : values) {
        for (const int b : values) {
            const int q = cactus::num::div(a, b);
            const int r = cactus::num::mod(a, b);
            CAPTURE(a, b, q, r);
            CHECK(cactus::num::add(cactus::num::mul(q, b), r) == a);
            if (b > 0) {
                CHECK((r >= 0 && r < b));
            }
            if (b < 0) {
                CHECK((r <= 0 && r > b));
            }
        }
    }
}
namespace {

// Expected results are correctly rounded binary32 values, computed independently in 400-bit precision.
// kAnyNaN accepts every NaN: NaN sign and payload are not part of a float's value.
constexpr std::uint32_t kAnyNaN = 0xFFFFFFFFU;

struct UnaryGolden {
    std::uint32_t x;
    std::uint32_t expected;
};

struct BinaryGolden {
    std::uint32_t a;
    std::uint32_t b;
    std::uint32_t expected;
};

void check_golden(float result, std::uint32_t expected) {
    const auto actual = std::bit_cast<std::uint32_t>(result);
    CAPTURE(actual, expected);
    if (expected == kAnyNaN) {
        CHECK(std::isnan(result));
    } else {
        CHECK(actual == expected);
    }
}

float from_bits(std::uint32_t bits) {
    return std::bit_cast<float>(bits);
}

}  // namespace

TEST_CASE("math: sin, cos and sqrt return correctly rounded bits", "[runtime][stdlib][math][numeric-semantics]") {
    constexpr std::array<UnaryGolden, 18> sin_table{{
        {0x00000000U, 0x00000000U}, {0x80000000U, 0x80000000U}, {0x3F000000U, 0x3EF57744U},
        {0x3F800000U, 0x3F576AA4U}, {0xBFC00000U, 0xBF7F5BD5U}, {0x40490FDBU, 0xB3BBBD2EU},
        {0x42C80000U, 0xBF01A12EU}, {0x501502F9U, 0xBEF99A64U}, {0x7E967699U, 0x3F7D39E2U},
        {0x0DA24260U, 0x0DA24260U}, {0x00000001U, 0x00000001U}, {0x7F800000U, kAnyNaN},
        {0xFF800000U, kAnyNaN},     {0x7FC00000U, kAnyNaN},     {0x46199998U, 0xBEB1FA5DU},
        {0x3F3ADC51U, 0x3F2AB445U}, {0x3FA7832AU, 0x3F7741B6U}, {0x4116CBE4U, 0xB2CCDE2EU},
    }};
    constexpr std::array<UnaryGolden, 14> cos_table{{
        {0x00000000U, 0x3F800000U}, {0x80000000U, 0x3F800000U}, {0x3F000000U, 0x3F60A940U},
        {0x3FC90FDBU, 0xB33BBD2EU}, {0x42C80000U, 0x3F5CC0EEU}, {0x501502F9U, 0x3F5F84C5U},
        {0x7E967699U, 0x3E1655CDU}, {0x7F800000U, kAnyNaN},     {0x7FC00000U, kAnyNaN},
        {0x4096CBE4U, 0x324CDE2EU}, {0x5922AA80U, 0x3F08AEBFU}, {0x5AA4542CU, 0x3EFA40A4U},
        {0x5F18B878U, 0x3F7F14BBU}, {0x6115CB11U, 0x3F78142FU},
    }};
    constexpr std::array<UnaryGolden, 7> sqrt_table{{
        {0x40000000U, 0x3FB504F3U},
        {0x00000000U, 0x00000000U},
        {0x80000000U, 0x80000000U},
        {0xBF800000U, kAnyNaN},
        {0x7F800000U, 0x7F800000U},
        {0x00000001U, 0x1A3504F3U},
        {0x7149F2CAU, 0x58635FA9U},
    }};
    for (const auto& row : sin_table) {
        CAPTURE(row.x);
        check_golden(stdlib::math::sin(from_bits(row.x)), row.expected);
    }
    for (const auto& row : cos_table) {
        CAPTURE(row.x);
        check_golden(stdlib::math::cos(from_bits(row.x)), row.expected);
    }
    for (const auto& row : sqrt_table) {
        CAPTURE(row.x);
        check_golden(stdlib::math::sqrt(from_bits(row.x)), row.expected);
    }
}

TEST_CASE("math: atan2 and pow return correctly rounded bits", "[runtime][stdlib][math][numeric-semantics]") {
    constexpr std::array<BinaryGolden, 13> atan2_table{{
        {0x00000000U, 0x00000000U, 0x00000000U},
        {0x80000000U, 0x00000000U, 0x80000000U},
        {0x00000000U, 0x80000000U, 0x40490FDBU},
        {0x80000000U, 0x80000000U, 0xC0490FDBU},
        {0x3F800000U, 0x3F800000U, 0x3F490FDBU},
        {0x3F800000U, 0xBF800000U, 0x4016CBE4U},
        {0xBF800000U, 0xBF800000U, 0xC016CBE4U},
        {0x3F800000U, 0x00000000U, 0x3FC90FDBU},
        {0x40400000U, 0x0DA24260U, 0x3FC90FDBU},
        {0x7F800000U, 0x7F800000U, 0x3F490FDBU},
        {0xFF800000U, 0xFF800000U, 0xC016CBE4U},
        {0x3F800000U, 0x7F800000U, 0x00000000U},
        {0x7FC00000U, 0x3F800000U, kAnyNaN},
    }};
    constexpr std::array<BinaryGolden, 15> pow_table{{
        {0x40000000U, 0x41200000U, 0x44800000U},
        {0x40000000U, 0x3F000000U, 0x3FB504F3U},
        {0xC0000000U, 0x40400000U, 0xC1000000U},
        {0xC0000000U, 0x3F000000U, kAnyNaN},
        {0xC1000000U, 0x3EAAAAABU, kAnyNaN},
        {0x00000000U, 0xBF800000U, 0x7F800000U},
        {0x80000000U, 0xBF800000U, 0xFF800000U},
        {0x3F000000U, 0x43160000U, 0x00000000U},
        {0x3F800000U, 0x7FC00000U, 0x3F800000U},
        {0x7FC00000U, 0x00000000U, 0x3F800000U},
        {0x41200000U, 0x42180000U, 0x7E967699U},
        {0x41200000U, 0x421C0000U, 0x7F800000U},
        {0xBF800000U, 0x7F800000U, 0x3F800000U},
        {0x40200000U, 0xC0400000U, 0x3D83126FU},
        {0x3F8CCCCDU, 0x42C90000U, 0x4661D50AU},
    }};
    for (const auto& row : atan2_table) {
        CAPTURE(row.a, row.b);
        check_golden(stdlib::math::atan2(from_bits(row.a), from_bits(row.b)), row.expected);
    }
    for (const auto& row : pow_table) {
        CAPTURE(row.a, row.b);
        check_golden(stdlib::math::pow(from_bits(row.a), from_bits(row.b)), row.expected);
    }
}
TEST_CASE("math: floor, ceil and round convert every float to a defined int", "[runtime][stdlib][math][numeric-semantics]") {
    constexpr int top    = std::numeric_limits<int>::max();
    constexpr int bottom = std::numeric_limits<int>::min();
    const float nan      = std::numeric_limits<float>::quiet_NaN();
    const float inf      = std::numeric_limits<float>::infinity();
    for (const auto convert : {stdlib::math::floor, stdlib::math::ceil, stdlib::math::round}) {
        CHECK(convert(nan) == 0);
        CHECK(convert(-nan) == 0);
        CHECK(convert(inf) == top);
        CHECK(convert(-inf) == bottom);
        CHECK(convert(1.0e20F) == top);
        CHECK(convert(-1.0e20F) == bottom);
        CHECK(convert(2147483648.0F) == top);
        CHECK(convert(-2147483648.0F) == bottom);
    }
    CHECK(stdlib::math::floor(-2.5F) == -3);
    CHECK(stdlib::math::ceil(-2.5F) == -2);
    CHECK(stdlib::math::round(-2.5F) == -3);
    CHECK(stdlib::math::round(2.5F) == 3);
    CHECK(stdlib::math::floor(2147483520.0F) == 2147483520);
}

TEST_CASE("math: min and max return NaN when either argument is NaN", "[runtime][stdlib][math][numeric-semantics]") {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(std::isnan(stdlib::math::min(nan, 1.0F)));
    CHECK(std::isnan(stdlib::math::min(1.0F, nan)));
    CHECK(std::isnan(stdlib::math::max(nan, 1.0F)));
    CHECK(std::isnan(stdlib::math::max(1.0F, nan)));
    CHECK(stdlib::math::min(2.0F, -1.0F) == -1.0F);
    CHECK(stdlib::math::max(2.0F, -1.0F) == 2.0F);
}

TEST_CASE("math: min and max order signed zeros the same both ways", "[runtime][stdlib][math][numeric-semantics]") {
    for (const auto [a, b] : {std::pair{-0.0F, 0.0F}, std::pair{0.0F, -0.0F}}) {
        CHECK(stdlib::math::max(a, b) == 0.0F);
        CHECK_FALSE(std::signbit(stdlib::math::max(a, b)));
        CHECK(stdlib::math::min(a, b) == 0.0F);
        CHECK(std::signbit(stdlib::math::min(a, b)));
    }
    CHECK(std::signbit(stdlib::math::max(-0.0F, -0.0F)));
    CHECK_FALSE(std::signbit(stdlib::math::min(0.0F, 0.0F)));
}

namespace {

using Deltas = AccumulatedDeltas<std::uint32_t>;

}  // namespace

TEST_CASE("accumulated deltas: a flush adds every delta exactly, in any order", "[runtime][numeric-semantics][write-kinds]") {
    float total = 1.0e8F;
    Deltas deltas;
    deltas.add(1U, total, 1.0F);
    deltas.subtract(1U, total, 1.0e8F);
    CHECK(total == 1.0e8F);
    deltas.flush();
    CHECK(total == 1.0F);

    float other = 1.0e8F;
    deltas.subtract(2U, other, 1.0e8F);
    deltas.add(2U, other, 1.0F);
    deltas.flush();
    CHECK(other == 1.0F);
}

TEST_CASE("clamped fields: projection moves values and NaN into the bounds", "[runtime][clamped-fields]") {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(clamp_field(5, 0, 3, true) == 3);
    CHECK(clamp_field(-5, 0, 3, true) == 0);
    CHECK(clamp_field(nan, 0.0F, 1.0F, true) == 0.0F);
    CHECK(clamp_field(nan, clamp_lowest<float>(), 1.0F, false) == 1.0F);
    CHECK(clamp_field(cactus::Duration{-1}, cactus::Duration{}, clamp_highest<cactus::Duration>(), true) ==
          cactus::Duration{});
    CHECK(clamp_bounds_cross(nan, 1.0F));
    CHECK_FALSE(clamp_bounds_cross(1, 1));
    CHECK(outside_clamp(nan, 0.0F, 1.0F));
    CHECK_FALSE(outside_clamp(cactus::Duration{2}, cactus::Duration{1}, cactus::Duration{3}));
}

TEST_CASE("clamped fields: sums past the 64-bit range don't wrap", "[runtime][clamped-fields]") {
    constexpr auto kMax = std::numeric_limits<std::int64_t>::max();
    constexpr auto kMin = std::numeric_limits<std::int64_t>::min();
    WideSum up(kMax);
    up.add(1);
    CHECK(up.clamp(0, 10) == 10);
    up.subtract(1);
    CHECK(up.clamp(0, kMax) == kMax);
    WideSum down(kMin);
    down.subtract(1);
    CHECK(down.clamp(-5, 5) == -5);
    down.subtract(kMin);
    CHECK(down.clamp(-5, 5) == -1);
    CHECK(clamped_add(std::numeric_limits<int>::max(), 1, 0, clamp_highest<int>(), true) ==
          std::numeric_limits<int>::max());
    CHECK(clamped_add(0, std::numeric_limits<int>::min(), clamp_lowest<int>(), 10, false, true) == 10);
    CHECK(clamped_add(cactus::Duration{10}, cactus::Duration{20}, cactus::Duration{}, cactus::Duration{100}, true, true) ==
          cactus::Duration{});
}

TEST_CASE("clamped fields: pending sums project once and start again after forget", "[runtime][clamped-fields]") {
    ClampedSums<std::uint32_t, float> sums;
    float hp = 100.0F;
    sums.add(1U, hp, 50.0F, 0.0F, 100.0F, true);
    CHECK(hp == 100.0F);
    sums.subtract(1U, hp, 50.0F, 0.0F, 100.0F, true);
    CHECK(hp == 100.0F);
    hp = 100.0F;
    sums.forget(1U);
    sums.subtract(1U, hp, 50.0F, 0.0F, 100.0F, true);
    CHECK(hp == 50.0F);
    CHECK(sums.take_merges() == 3);
    CHECK(sums.take_merges() == 0);
    CHECK(sums.settle() == 1);
    CHECK(sums.settle() == 0);
    sums.forget(1U);

    ClampedSums<std::uint32_t, int> many;
    std::vector<int> values(100, 10);
    for (std::uint32_t entity = 0; entity < values.size(); ++entity) {
        many.add(entity, values[entity], 5, 0, 12, true);
    }
    for (std::uint32_t entity = 0; entity < values.size(); ++entity) {
        many.subtract(entity, values[entity], 5, 0, 12, true);
    }
    CHECK(std::ranges::all_of(values, [](int value) { return value == 10; }));
    CHECK(many.settle() == values.size());
}

TEST_CASE("accumulated deltas: a flush empties the table", "[runtime][numeric-semantics][write-kinds]") {
    float value = 2.0F;
    Deltas deltas;
    deltas.add(1U, value, 0.5F);
    deltas.flush();
    deltas.flush();
    CHECK(value == 2.5F);
}

TEST_CASE("accumulated deltas: vector deltas touch only their components", "[runtime][numeric-semantics][write-kinds]") {
    Vector2 offset{.x = 1.0e8F, .y = -0.0F};
    Vector3 position{.x = 0.0F, .y = 0.0F, .z = 3.0F};
    Deltas deltas;
    deltas.add(1U, offset.x, 1.0F);
    deltas.subtract(1U, offset.x, 1.0e8F);
    deltas.add(2U, position, Vector3{.x = 0.25F, .y = 0.5F, .z = 0.0F});
    deltas.subtract(2U, position, Vector3{.x = 0.0F, .y = 0.5F, .z = 1.0F});
    deltas.add(1U, offset, Vector2{.x = 0.0F, .y = 0.0F});
    deltas.subtract(1U, offset, Vector2{.x = 0.0F, .y = 0.0F});
    deltas.flush();
    CHECK(offset.x == 1.0F);
    CHECK(offset.y == 0.0F);
    CHECK_FALSE(std::signbit(offset.y));
    CHECK(position.x == 0.25F);
    CHECK(position.y == 0.0F);
    CHECK(position.z == 2.0F);
}

TEST_CASE("accumulated deltas: a lone delta equals a plain add", "[runtime][numeric-semantics][write-kinds]") {
    float value = 0.0F;
    Deltas deltas;
    deltas.add(1U, value, 0.1F);
    deltas.flush();
    CHECK(value == 0.0F + 0.1F);

    float negative_zero = -0.0F;
    deltas.add(1U, negative_zero, -0.0F);
    deltas.flush();
    CHECK(std::signbit(negative_zero));
}

TEST_CASE("accumulated deltas: settling one cell leaves the others pending", "[runtime][numeric-semantics][write-kinds]") {
    float first  = 1.0e8F;
    float second = 1.0e8F;
    Deltas deltas;
    deltas.add(1U, first, 1.0F);
    deltas.add(2U, second, 1.0F);
    CHECK(deltas.settle(first) == 1.0e8F);
    CHECK(second == 1.0e8F);
    deltas.subtract(1U, first, 1.0e8F);
    deltas.subtract(2U, second, 1.0e8F);
    deltas.flush();
    CHECK(first == 0.0F);
    CHECK(second == 1.0F);
}

TEST_CASE("accumulated deltas: settling a cell twice applies its deltas once", "[runtime][numeric-semantics][write-kinds]") {
    float value = 1.0F;
    float other = 0.0F;
    Deltas deltas;
    deltas.add(1U, value, 0.5F);
    deltas.add(2U, other, 0.25F);
    CHECK(deltas.settle(value) == 1.5F);
    CHECK(deltas.settle(value) == 1.5F);
    deltas.add(1U, value, 0.5F);
    CHECK(deltas.settle(value) == 2.0F);
    deltas.flush();
    CHECK(value == 2.0F);
    CHECK(other == 0.25F);
}

TEST_CASE("accumulated deltas: settling an empty table changes nothing", "[runtime][numeric-semantics][write-kinds]") {
    float value = -0.0F;
    Deltas deltas;
    CHECK(&deltas.settle(value) == &value);
    CHECK(std::signbit(value));
    deltas.add(1U, value, 1.0F);
    deltas.flush();
    float untouched = 3.0F;
    CHECK(deltas.settle(untouched) == 3.0F);
}

TEST_CASE("accumulated deltas: settling a vector settles each component", "[runtime][numeric-semantics][write-kinds]") {
    Vector3 position{.x = 1.0e8F, .y = 1.0e8F, .z = 0.0F};
    Vector2 offset{.x = 1.0e8F, .y = 0.0F};
    Deltas deltas;
    deltas.add(1U, position, Vector3{.x = 1.0F, .y = 1.0F, .z = 1.0F});
    deltas.add(1U, offset.x, 1.0F);
    deltas.add(1U, offset.y, 1.0F, 1U);
    CHECK(deltas.settle(position).z == 1.0F);
    CHECK(position.x == 1.0e8F);
    CHECK(deltas.settle(offset).y == 1.0F);
    deltas.subtract(1U, position, Vector3{.x = 1.0e8F, .y = 0.0F, .z = 0.0F});
    deltas.subtract(1U, offset.x, 1.0e8F);
    deltas.flush();
    CHECK(position.x == 0.0F);
    CHECK(offset.x == 0.0F);
}

TEST_CASE("accumulated deltas: cells settle in any order", "[runtime][numeric-semantics][write-kinds]") {
    std::array<float, 6> cells{};
    Deltas deltas;
    const auto fill = [&] {
        for (std::size_t index = 0; index < cells.size(); ++index) {
            cells[index] = 0.0F;
            deltas.add(static_cast<std::uint32_t>(index), cells[index], 1.0F);
            deltas.add(static_cast<std::uint32_t>(index), cells[index], static_cast<float>(index));
        }
    };
    const auto expect_settled = [&] {
        for (std::size_t index = 0; index < cells.size(); ++index) {
            CHECK(cells[index] == 1.0F + static_cast<float>(index));
        }
    };
    fill();
    for (auto& cell : cells) {
        deltas.settle(cell);
    }
    expect_settled();
    deltas.flush();
    expect_settled();

    fill();
    for (auto cell = cells.rbegin(); cell != cells.rend(); ++cell) {
        deltas.settle(*cell);
    }
    expect_settled();
    deltas.flush();

    fill();
    for (const std::size_t index : {3U, 0U, 5U, 1U, 4U, 2U}) {
        deltas.settle(cells[index]);
    }
    expect_settled();
    deltas.flush();
    expect_settled();
}

TEST_CASE("accumulated deltas: a rebase follows each entity to its new cell", "[runtime][numeric-semantics][write-kinds]") {
    std::array<Vector2, 2> before{Vector2{.x = 1.0e8F, .y = 1.0e8F}, Vector2{.x = 1.0e8F, .y = 1.0e8F}};
    std::array<Vector2, 2> after = before;
    Deltas deltas;
    deltas.add(7U, before[0].y, 1.0F, 1U);
    deltas.add(9U, before[1], Vector2{.x = 1.0F, .y = 0.0F});
    deltas.rebase([&](std::uint32_t entity, std::uint8_t component) -> float* {
        auto& moved = entity == 7U ? after[1] : after[0];
        return component == 0U ? &moved.x : &moved.y;
    });
    deltas.subtract(7U, after[1].y, 1.0e8F, 1U);
    deltas.subtract(9U, after[0].x, 1.0e8F);
    deltas.flush();
    CHECK(after[1].y == 1.0F);
    CHECK(after[0].x == 1.0F);
    CHECK(before[0].y == 1.0e8F);
    CHECK(before[1].x == 1.0e8F);
}

TEST_CASE("accumulated deltas: a rebase drops the deltas of an entity without the trait", "[runtime][numeric-semantics][write-kinds]") {
    float gone = 1.0F;
    float kept = 1.0F;
    Deltas deltas;
    deltas.add(1U, gone, 1.0F);
    deltas.add(2U, kept, 1.0F);
    CHECK(deltas.settle(kept) == 2.0F);
    deltas.add(2U, kept, 1.0F);
    deltas.rebase([&](std::uint32_t entity, std::uint8_t) -> float* { return entity == 2U ? &kept : nullptr; });
    deltas.flush();
    CHECK(gone == 1.0F);
    CHECK(kept == 3.0F);
}

TEST_CASE("math: a multiply-add rounds the product before adding", "[runtime][stdlib][math][numeric-semantics]") {
    // (1 + 2^-23)^2 = 1 + 2^-22 + 2^-46 rounds to 1 + 2^-22, so the sum is exactly 0; a fused
    // multiply-add would keep the 2^-46.
    volatile float near_one = 1.0F + 0x1p-23F;
    volatile float offset   = -(1.0F + 0x1p-22F);
    const float a           = near_one;
    const float c           = offset;
    CHECK((a * a) + c == 0.0F);
    CHECK(stdlib::math::vec2::dot(Vector2{.x = a, .y = c}, Vector2{.x = a, .y = 1.0F}) == 0.0F);
}

namespace {

float exact_sum(std::initializer_list<float> values) {
    reduce::Sum<float> sum;
    for (const float value : values) {
        sum.add(value);
    }
    return sum.value();
}

}  // namespace

TEST_CASE("reduce: a float sum is exact and independent of order", "[runtime][rule-reduce][numeric-semantics]") {
    std::array<float, 3> values{1.0e8F, 1.0F, -1.0e8F};
    std::ranges::sort(values);
    do {
        CAPTURE(values);
        reduce::Sum<float> sum;
        for (const float value : values) {
            sum.add(value);
        }
        CHECK(sum.value() == 1.0F);
    } while (std::ranges::next_permutation(values).found);

    // Ten binary32 0.1 values sum to 1.00000001490116..., which rounds to 1.0; a left fold gives 1.0000001.
    reduce::Sum<float> tenths;
    for (int i = 0; i < 10; ++i) {
        tenths.add(0.1F);
    }
    CHECK(tenths.value() == 1.0F);
    CHECK(exact_sum({1.0F, 0x1p-24F}) == 1.0F);
    CHECK(exact_sum({1.0F, 0x1p-24F, 0x1p-60F}) == 1.0F + 0x1p-23F);
    CHECK(exact_sum({1.0F + 0x1p-23F, 0x1p-24F}) == 1.0F + 0x1p-22F);
    CHECK(exact_sum({-1.5F, 0.25F}) == -1.25F);
}

TEST_CASE("reduce: a float sum handles non-finite inputs, overflow and signed zero",
          "[runtime][rule-reduce][numeric-semantics]") {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float top = std::numeric_limits<float>::max();
    CHECK(std::isnan(exact_sum({1.0F, nan, 2.0F})));
    CHECK(exact_sum({1.0F, inf, inf}) == inf);
    CHECK(exact_sum({-inf, 1.0F}) == -inf);
    CHECK(std::isnan(exact_sum({inf, -inf})));
    CHECK(exact_sum({top, top}) == inf);
    CHECK(exact_sum({-top, -top}) == -inf);
    CHECK(exact_sum({top, top, -top}) == top);
    CHECK(std::signbit(exact_sum({-0.0F, -0.0F})));
    CHECK(exact_sum({-0.0F, -0.0F}) == 0.0F);
    CHECK_FALSE(std::signbit(exact_sum({-0.0F, 0.0F})));
    CHECK_FALSE(std::signbit(exact_sum({1.0F, -1.0F})));
    CHECK_FALSE(std::signbit(exact_sum({})));
}

TEST_CASE("reduce: a float sum is exact for subnormal inputs", "[runtime][rule-reduce][numeric-semantics]") {
    const float tiny = std::numeric_limits<float>::denorm_min();
    CHECK(exact_sum({tiny, tiny, tiny}) == 3.0F * tiny);
    CHECK(exact_sum({tiny, 1.0F, -1.0F}) == tiny);
    CHECK(exact_sum({std::numeric_limits<float>::min(), -tiny}) == std::numeric_limits<float>::min() - tiny);
}

TEST_CASE("reduce: merging partial float sums equals one fold", "[runtime][rule-reduce][numeric-semantics]") {
    const std::array<float, 8> values{1.0e8F, 0.1F, -3.5F, 1.0e-30F, -1.0e8F, 7.25F, 0x1p-24F, 0.1F};
    reduce::Sum<float> whole;
    for (const float value : values) {
        whole.add(value);
    }
    for (std::size_t split = 0; split <= values.size(); ++split) {
        reduce::Sum<float> left;
        reduce::Sum<float> right;
        for (std::size_t i = 0; i < values.size(); ++i) {
            (i < split ? left : right).add(values[i]);
        }
        right.merge(left);
        CAPTURE(split);
        CHECK(std::bit_cast<std::uint32_t>(right.value()) == std::bit_cast<std::uint32_t>(whole.value()));
    }
}

TEST_CASE("reduce: vector sums are exact per component", "[runtime][rule-reduce][numeric-semantics]") {
    reduce::Sum<Vector3> push;
    push.add(Vector3{.x = 1.0e8F, .y = 1.0F, .z = 0.0F});
    push.add(Vector3{.x = 1.0F, .y = 2.0F, .z = -1.0F});
    push.add(Vector3{.x = -1.0e8F, .y = 0.0F, .z = 0.0F});
    const Vector3 total = push.value();
    CHECK(total.x == 1.0F);
    CHECK(total.y == 3.0F);
    CHECK(total.z == -1.0F);
    reduce::Sum<Vector2> flat;
    flat.add(Vector2{.x = 0.5F, .y = -1.0F});
    flat.add(Vector2{.x = 0.25F, .y = 3.0F});
    CHECK(flat.value().x == 0.75F);
    CHECK(flat.value().y == 2.0F);
}

TEST_CASE("reduce: a color sum is exact per channel with no clamp", "[runtime][rule-reduce][color-sum]") {
    reduce::Sum<CactusColor> flash;
    CHECK(flash.value().r == 0.0F);
    flash.add(CactusColor{.r = 1.0e8F, .g = 0.5F, .b = -0.25F, .a = 0.75F});
    flash.add(CactusColor{.r = 1.0F, .g = 0.5F, .b = 0.0F, .a = 0.75F});
    flash.add(CactusColor{.r = -1.0e8F, .g = 0.5F, .b = 0.0F, .a = 0.0F});
    const auto total = flash.value();
    CHECK(total.r == 1.0F);
    CHECK(total.g == 1.5F);
    CHECK(total.b == -0.25F);
    CHECK(total.a == 1.5F);
    reduce::Sum<CactusColor> half;
    half.add(CactusColor{.r = 0.5F, .g = 0.0F, .b = 0.0F, .a = 0.0F});
    half.merge(flash);
    CHECK(half.value().r == 1.5F);
}

TEST_CASE("reduce: a product starts at the neutral value", "[runtime][rule-reduce][product]") {
    const reduce::Product<int> ints;
    const reduce::Product<float> floats;
    const reduce::Product<CactusColor> colors;
    CHECK(ints.value() == 1);
    CHECK(floats.value() == 1.0F);
    CHECK(colors.value().r == 1.0F);
    CHECK(colors.value().a == 1.0F);
}

TEST_CASE("reduce: a product folds in the order rows arrive", "[runtime][rule-reduce][product]") {
    reduce::Product<int> ints;
    ints.add(65536);
    ints.add(65537);
    CHECK(ints.value() == 65536);

    const auto fold = [](std::initializer_list<float> gains) {
        reduce::Product<float> product;
        for (const float gain : gains) {
            product.add(gain);
        }
        return product.value();
    };
    CHECK(fold({1.1F, 1.3F, 0.3F}) != fold({0.3F, 1.3F, 1.1F}));

    reduce::Product<CactusColor> tint;
    tint.add(CactusColor{.r = 1.0F, .g = 1.0F, .b = 1.0F, .a = 0.5F});
    tint.add(CactusColor{.r = 2.0F, .g = 0.5F, .b = 0.5F, .a = 1.0F});
    CHECK(tint.value().r == 2.0F);
    CHECK(tint.value().g == 0.5F);
    CHECK(tint.value().a == 0.5F);
}

TEST_CASE("reduce: an int sum wraps", "[runtime][rule-reduce][numeric-semantics]") {
    reduce::Sum<int> sum;
    sum.add(std::numeric_limits<int>::max());
    sum.add(1);
    CHECK(sum.value() == std::numeric_limits<int>::min());
    sum.add(-1);
    CHECK(sum.value() == std::numeric_limits<int>::max());
}

TEST_CASE("num: sort keys use a total order with NaN last", "[runtime][rule-order-by][numeric-semantics]") {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (const bool descending : {false, true}) {
        CAPTURE(descending);
        CHECK(cactus::num::key_order(1.0F, nan, descending) == -1);
        CHECK(cactus::num::key_order(nan, -1.0F, descending) == 1);
        CHECK(cactus::num::key_order(nan, -nan, descending) == 0);
        CHECK(cactus::num::key_order(-0.0F, 0.0F, descending) == 0);
    }
    CHECK(cactus::num::key_order(1.0F, 2.0F, false) == -1);
    CHECK(cactus::num::key_order(1.0F, 2.0F, true) == 1);
    STATIC_CHECK(cactus::num::key_order(3, 3, false) == 0);
    STATIC_CHECK(cactus::num::key_order(false, true, false) == -1);
    STATIC_CHECK(cactus::num::key_order(false, true, true) == 1);
}

TEST_CASE("num: helpers keep each operand type's own operator except for int pairs", "[runtime][numeric-semantics]") {
    STATIC_CHECK(cactus::num::div(-7, 2) == -4);
    STATIC_CHECK(cactus::num::div(-7.0F, 2.0F) == -3.5F);
    STATIC_CHECK(cactus::num::add(1, 0.5F) == 1.5F);
    STATIC_CHECK(cactus::num::sub(1.0F, 3) == -2.0F);
    STATIC_CHECK(cactus::num::mul(0.5F, 3.0F) == 1.5F);
    STATIC_CHECK(cactus::num::neg(2.5F) == -2.5F);
    STATIC_CHECK(cactus::num::mod(7, -2) == -1);
    const Vector2 sum = cactus::num::add(Vector2{.x = 1.0F, .y = 2.0F}, Vector2{.x = 0.5F, .y = 0.5F});
    CHECK(sum.x == 1.5F);
    CHECK(sum.y == 2.5F);
    const Vector3 scaled = cactus::num::mul(2.0F, Vector3{.x = 1.0F, .y = -1.0F, .z = 0.5F});
    CHECK(scaled.y == -2.0F);
}

TEST_CASE("duration(x) rounds float seconds to the nearest unit", "[runtime][dsl-duration]") {
    CHECK(cactus::duration_from_seconds(0.25F).units == 176'400'000);
    CHECK(cactus::duration_from_seconds(1.0F).units == cactus::kDurationUnitsPerSecond);
    CHECK(cactus::duration_from_seconds(1.0F / 60.0F).units == 11'760'001);
    CHECK(cactus::duration_from_seconds(-0.25F).units == -176'400'000);
}

TEST_CASE("duration(x) rounds halves away from zero", "[runtime][dsl-duration]") {
    // 2^-10 s is exactly 689062.5 units.
    CHECK(cactus::duration_from_seconds(0.0009765625F).units == 689'063);
    CHECK(cactus::duration_from_seconds(-0.0009765625F).units == -689'063);
}

TEST_CASE("duration(x) is total", "[runtime][dsl-duration]") {
    constexpr auto max = std::numeric_limits<std::int64_t>::max();
    constexpr auto min = std::numeric_limits<std::int64_t>::min();
    CHECK(cactus::duration_from_seconds(std::numeric_limits<float>::quiet_NaN()).units == 0);
    CHECK(cactus::duration_from_seconds(std::numeric_limits<float>::infinity()).units == max);
    CHECK(cactus::duration_from_seconds(-std::numeric_limits<float>::infinity()).units == min);
    CHECK(cactus::duration_from_seconds(1.0e30F).units == max);
    CHECK(cactus::duration_from_seconds(-1.0e30F).units == min);
}

TEST_CASE("seconds(d) rounds once to binary32", "[runtime][dsl-duration]") {
    CHECK(cactus::seconds(cactus::Duration{705'600'000}) == 1.0F);
    CHECK(std::bit_cast<std::uint32_t>(cactus::seconds(cactus::Duration{11'760'000})) ==
          std::bit_cast<std::uint32_t>(static_cast<float>(1.0 / 60.0)));
    CHECK(cactus::seconds(cactus::Duration{-352'800'000}) == -0.5F);
}

TEST_CASE("the ratio of two durations", "[runtime][dsl-duration]") {
    CHECK(cactus::Duration{352'800'000} / cactus::Duration{1'411'200'000} == 0.25F);
    CHECK(cactus::Duration{5} / cactus::Duration{0} == 0.0F);
}

TEST_CASE("duration arithmetic wraps and divides by int with floor", "[runtime][dsl-duration]") {
    constexpr auto max = std::numeric_limits<std::int64_t>::max();
    constexpr auto min = std::numeric_limits<std::int64_t>::min();
    CHECK((cactus::Duration{-7} / 2).units == -4);
    CHECK((cactus::Duration{7} / 2).units == 3);
    CHECK((cactus::Duration{7} / -2).units == -4);
    CHECK((cactus::Duration{7} / 0).units == 0);
    CHECK((cactus::Duration{min} / -1).units == min);
    CHECK((cactus::Duration{705'600'000} / 60).units == 11'760'000);
    CHECK((cactus::Duration{max} + cactus::Duration{1}).units == min);
    CHECK((-cactus::Duration{min}).units == min);
    CHECK((cactus::Duration{3} * 4).units == 12);
    CHECK((4 * cactus::Duration{3}).units == 12);
    auto timer = cactus::Duration{100};
    timer -= cactus::Duration{30};
    timer += cactus::Duration{5};
    CHECK(timer.units == 75);
    CHECK(cactus::Duration{1} < cactus::Duration{2});
    CHECK(stdlib::math::max(cactus::Duration{1}, cactus::Duration{2}).units == 2);
    CHECK(stdlib::math::min(cactus::Duration{1}, cactus::Duration{2}).units == 1);
}

// NOLINTEND(cppcoreguidelines-avoid-do-while,bugprone-chained-comparison,readability-function-cognitive-complexity,bugprone-unchecked-optional-access)

TEST_CASE("Runtime stdlib: a periodic phase runs the due intervals up to max and keeps the remainder",
          "[runtime][cadence]") {
    constexpr double interval = 1.0 / 60.0;
    double accumulator        = 0.0;
    double alpha              = 0.0;

    const auto one = cactus::runtime::begin_cadence(accumulator, 1.0F / 60.0F, 1.0, interval, 8);
    CHECK(one.due == 1);
    CHECK(one.repetitions == 1);
    cactus::runtime::end_cadence(accumulator, alpha, one.due, interval);
    CHECK(alpha == accumulator / interval);
    CHECK(accumulator < interval);

    const auto slow = cactus::runtime::begin_cadence(accumulator, 0.5F, 1.0, interval, 8);
    CHECK(slow.due == 30);
    CHECK(slow.repetitions == 8);
    cactus::runtime::end_cadence(accumulator, alpha, slow.due, interval);
    CHECK(accumulator < interval);

    const auto paused = cactus::runtime::begin_cadence(accumulator, 1.0F, 0.0, interval, 8);
    CHECK(paused.due == 0);
    CHECK(paused.repetitions == 0);
}

TEST_CASE("Runtime stdlib: a backlog past one interval folds into the next interval", "[runtime][cadence]") {
    constexpr double interval = 1.0;
    double accumulator        = 0.0;
    double alpha              = 0.0;
    const auto step           = cactus::runtime::begin_cadence(accumulator, 2.5F, 1.0, interval, 1);
    CHECK(step.repetitions == 1);
    cactus::runtime::end_cadence(accumulator, alpha, 1, interval);
    CHECK(accumulator == 0.5);
    CHECK(alpha == 0.5);
}
