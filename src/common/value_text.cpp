#include "common/value_text.hpp"

#include <bit>
#include <cmath>
#include <cstdint>
#include <format>

namespace cactus::value_text {

std::string exact_float(float value) {
    if (std::isnan(value)) {
        return std::format("nan:{:08x}", std::bit_cast<std::uint32_t>(value));
    }
    auto text = std::format("{:a}", static_cast<double>(value));
    if (std::isinf(value)) {
        return text;
    }
    const auto digits = text.starts_with('-') ? std::size_t{1} : std::size_t{0};
    text.insert(digits, "0x");
    return text;
}

std::string floats(std::string_view constructor, std::initializer_list<float> parts) {
    std::string text{constructor};
    text += '(';
    for (const float part : parts) {
        text += (text.back() == '(' ? "" : ", ") + exact_float(part);
    }
    return text + ")";
}

std::string quoted(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out + "\"";
}

std::string duration(Duration value) {
    return std::to_string(value.units) + "u";
}

std::string identity(std::uint64_t rank, bool live) {
    if (rank == 0) {
        return "none";
    }
    return "#" + std::to_string(rank) + (live ? "" : " stale");
}

std::string asset(std::string_view canonical) {
    return canonical.empty() ? "none" : "asset " + std::string(canonical);
}

}  // namespace cactus::value_text
