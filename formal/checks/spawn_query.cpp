#define CACTUS_GENERATED_NO_MAIN
#define CACTUS_LINEARIZATION_HARNESS
#include "spawn_query.generated.cpp"

// The probe uses the generated event types.
#include "order_probe.hpp"

int main(int argc, char** argv) {
    namespace rt = cactus::runtime::entt_backend;
    using namespace cactus_gen::spawn_query;
    const OrderProbe probe(argc, argv);
    const rt::LinearizationPair pair{"spawn_query.SpawnCoins/on std.core.load",
                                     "spawn_query.SpawnGems/on std.core.load"};
    rt::set_linearization_swap(pair, probe.swap);
    entt::registry registry;
    cactus_headless_test::drive_one_frame(registry, 1.0F / 60.0F);
    const auto winners = registry.view<Winner>();
    if (std::ranges::contains(rt::linearization_pairs(), pair) == probe.ordered ||
        registry.view<Pickup>().size() != 2 || winners.size() != 1) {
        std::cerr << "Unexpected spawn order constraints or entity count\n";
        return 1;
    }
    const auto& winner = registry.get<Winner>(winners.front());
    std::cout << (probe.ordered      ? "Explicit order"
                  : probe.reversed() ? "Gem first"
                                     : "Coin first")
              << ", first = " << winner.kind << ", last = " << winner.last_kind << '\n';
    const bool correct = winner.kind == (probe.reversed() ? 2 : 1) && winner.last_kind == (probe.reversed() ? 1 : 2);
    return correct ? 0 : 1;
}
