#pragma once

#include "frontend/semantic_analyzer.hpp"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace cactus {

// The C++ type of `trait`.
[[nodiscard]] std::string resolved_trait_cpp(const ResolvedTrait& trait, const DecoratedProgram& program);

// The trait a creation site names, when that trait declares a ranged field.
[[nodiscard]] const ResolvedTrait* find_ranged_trait(const DecoratedProgram& program,
                                                     const std::optional<SymbolId>& symbol,
                                                     const std::string& source_name);

// One check function per trait with ranged fields, each returning the first failure of a value.
// Empty when no trait declares a range, so such programs carry no checks.
[[nodiscard]] std::string emit_range_check_functions(const DecoratedProgram& program);

// A bool expression: whether `value` of `trait` passes its check, reporting the fault when not.
// Without `check_links`, its required links are taken as given, as when declared entities load together.
[[nodiscard]] std::string emit_range_check_passes(const ResolvedTrait& trait,
                                                  const std::string& value,
                                                  bool check_links = true);

// The last argument, with its comma, of a runtime call that applies or compares a keep of the named trait:
// a function giving the fault of a value. Empty when no field of the trait has a range or clamped `let` bounds.
[[nodiscard]] std::string emit_keep_range_check(const DecoratedProgram& program,
                                                const std::optional<SymbolId>& symbol,
                                                const std::string& source_name);

// Reports and runs `on_fault` when `value` of `trait` fails its check.
[[nodiscard]] std::string emit_range_check_statement(const ResolvedTrait& trait,
                                                     const std::string& value,
                                                     const std::string& on_fault,
                                                     const std::string& indent);

// The [lo, hi) of each of `ranges`, read through container `block`; `lookups` runs `on_missing` if a trait is absent.
struct ContainerExtents {
    std::string lookups;
    std::vector<std::pair<std::string, std::string>> bounds;
};
[[nodiscard]] ContainerExtents emit_container_extents(const std::vector<const ResolvedFieldRange*>& ranges,
                                                      const std::string& block,
                                                      const std::string& on_missing,
                                                      const std::string& indent,
                                                      const DecoratedProgram& program);

}  // namespace cactus
