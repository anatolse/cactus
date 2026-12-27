#define CACTUS_GENERATED_NO_MAIN
#define CACTUS_LINEARIZATION_HARNESS
#include "repeated_spawn.generated.cpp"
#include "order_probe.hpp"

int main(int argc, char** argv) {
    using namespace cactus_gen::repeated_spawn;
    const OrderProbe probe(argc, argv);
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    if (!probe.dispatch(registry,
                        {"repeated_spawn.First/on repeated_spawn.Inspect", "repeated_spawn.Second/on repeated_spawn.Inspect"},
                        InspectEvent{}) ||
        registry.view<Coin>().size() != 2) {
        return 1;
    }
    cactus_headless_test::drive_frame(registry);
    const auto first = registry.get<Log>(registry.view<Log>().front()).first;
    std::cout << probe.label("First, Second", "Second, First")
              << ", oldest = " << first << '\n';
    return first == (probe.reversed() ? 2 : 1) ? 0 : 1;
}
