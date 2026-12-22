#pragma once

#include "common/duration.hpp"

#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>

// The text of one value in a canonical world dump. Every implementation of the
// language writes its worlds with these, so two dumps compare as text.
namespace cactus::value_text {

// Reads back to the same bits: a hex float, or `nan:` and the bit pattern.
[[nodiscard]] std::string exact_float(float value);
[[nodiscard]] std::string floats(std::string_view constructor, std::initializer_list<float> parts);
[[nodiscard]] std::string quoted(const std::string& text);
[[nodiscard]] std::string duration(Duration value);
// `#rank`, `#rank stale` for a destroyed entity, `none` for the null handle (rank 0).
[[nodiscard]] std::string identity(std::uint64_t rank, bool live);

// An asset handle by its declaration's canonical name; an empty name is the empty handle.
[[nodiscard]] std::string asset(std::string_view canonical);

}  // namespace cactus::value_text
