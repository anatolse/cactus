#pragma once

#include "common/error_reporter.hpp"

#include <algorithm>
#include <optional>
#include <ranges>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace cactus_test::reference_diff {

// The first line where the native and interpreter dumps of one step differ.
struct Difference {
    std::string step;
    std::string native_line;
    std::string interpreter_line;

    friend bool operator==(const Difference&, const Difference&) = default;
};

// One entry of the known-differences list: a difference that a recorded finding explains.
struct KnownDifference {
    std::string target;
    Difference difference;
    std::string finding;
};

inline std::vector<std::string> lines_of(std::string_view text) {
    std::vector<std::string> lines;
    std::istringstream in{std::string(text)};
    for (std::string line; std::getline(in, line);) {
        lines.push_back(line);
    }
    return lines;
}

inline std::optional<Difference> first_difference(const std::string& step,
                                                  std::string_view native,
                                                  std::string_view interpreter) {
    const auto left  = lines_of(native);
    const auto right = lines_of(interpreter);
    for (std::size_t index = 0; index < std::max(left.size(), right.size()); ++index) {
        const auto native_line      = index < left.size() ? left[index] : std::string("<end>");
        const auto interpreter_line = index < right.size() ? right[index] : std::string("<end>");
        if (native_line != interpreter_line) {
            return Difference{.step = step, .native_line = native_line, .interpreter_line = interpreter_line};
        }
    }
    return std::nullopt;
}

// Tab-separated: target, step, native line, interpreter line, finding. `#` starts a comment line.
inline std::vector<KnownDifference> parse_known(std::string_view text) {
    std::vector<KnownDifference> entries;
    for (const auto& line : lines_of(text)) {
        if (line.empty() || line.starts_with('#')) {
            continue;
        }
        std::vector<std::string> parts;
        for (const auto part : std::views::split(line, '\t')) {
            parts.emplace_back(part.begin(), part.end());
        }
        if (parts.size() != 5) {
            continue;
        }
        entries.push_back(KnownDifference{
            .target     = parts[0],
            .difference = Difference{.step = parts[1], .native_line = parts[2], .interpreter_line = parts[3]},
            .finding    = parts[4]});
    }
    return entries;
}

struct Verdict {
    bool passes = true;
    std::string message;
};

inline std::string describe(const Difference& difference) {
    return "after " + difference.step + "\n  native:      " + difference.native_line +
           "\n  interpreter: " + difference.interpreter_line;
}

// A listed difference passes only as listed; a listed one that is gone or moved, or an unlisted one, fails.
inline Verdict judge(const std::string& target,
                     const std::optional<Difference>& found,
                     const std::vector<KnownDifference>& known) {
    const auto entry = std::ranges::find(known, target, &KnownDifference::target);
    if (!found.has_value() && entry == known.end()) {
        return {};
    }
    if (!found.has_value()) {
        return {.passes  = false,
                .message = target + ": the listed difference (" + entry->finding +
                           ") no longer occurs; remove its entry from the known-differences list"};
    }
    if (entry == known.end()) {
        return {.passes = false, .message = target + ": the native build and the interpreter differ " + describe(*found)};
    }
    if (entry->difference != *found) {
        return {.passes  = false,
                .message = target + ": the difference moved; update the entry for " + entry->finding + ". Now " +
                           describe(*found)};
    }
    return {.passes = true, .message = target + ": known difference, " + entry->finding};
}

// The dump without the entity facts of `traits`, by canonical id.
inline std::string without_traits(const std::string& dump, const std::set<std::string>& traits) {
    std::string kept;
    for (const auto& line : lines_of(dump)) {
        const auto fact  = line.starts_with('#') ? line.find(' ') : std::string::npos;
        const auto place = fact == std::string::npos ? "" : line.substr(fact + 1, line.find(" = ") - fact - 1);
        if (!traits.contains(place) && !traits.contains(place.substr(0, place.rfind('.')))) {
            kept += line + "\n";
        }
    }
    return kept;
}

// Why a comparison is skipped: every rejected construct once, one per line, in source order.
inline std::string skip_message(std::vector<cactus::Diagnostic> diagnostics) {
    const auto place = [](const cactus::Diagnostic& diagnostic) {
        const auto& at = diagnostic.location;
        return std::tie(at.filename, at.line, at.column);
    };
    std::ranges::stable_sort(diagnostics, [&](const auto& a, const auto& b) { return place(a) < place(b); });
    std::vector<std::string> lines;
    for (const auto& diagnostic : diagnostics) {
        auto line = diagnostic.location.filename + ":" + std::to_string(diagnostic.location.line) + ": " + diagnostic.message;
        if (!std::ranges::contains(lines, line)) {
            lines.push_back(std::move(line));
        }
    }
    return lines | std::views::join_with('\n') | std::ranges::to<std::string>();
}

}  // namespace cactus_test::reference_diff
