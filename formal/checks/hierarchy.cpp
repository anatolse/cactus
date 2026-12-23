#define CACTUS_GENERATED_NO_MAIN
#define CACTUS_LINEARIZATION_HARNESS
#include "hierarchy.generated.cpp"

// The probe uses the generated event types.
#include "order_probe.hpp"

int main(int argc, char** argv) {
    namespace rt = cactus::runtime::entt_backend;
    using namespace cactus_gen::hierarchy;
    const OrderProbe probe(argc, argv);
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    const auto root  = registry.view<Root>().front();
    const auto child = registry.view<Child>().front();
    using Parent     = cactus_gen::stdlib::core::Parent;
    if (!registry.valid(root) || !registry.valid(child) || !registry.all_of<Parent>(child) ||
        registry.get<Parent>(child).parent != root) {
        std::cerr << "Invalid initial hierarchy\n";
        return 1;
    }
    const rt::LinearizationPair pair{"hierarchy.Detach/on hierarchy.Sweep", "hierarchy.DeleteRoot/on hierarchy.Sweep"};
    if (!probe.dispatch(registry, pair, SweepEvent{}) || registry.valid(root)) {
        std::cerr << "Unexpected ordering or surviving root\n";
        return 1;
    }
    const bool alive    = registry.valid(child);
    const bool expected = !probe.reversed();
    std::cout << (probe.ordered      ? "Explicit order"
                  : probe.reversed() ? "Destroy first"
                                     : "Detach first")
              << ", child alive = " << std::boolalpha << alive << '\n';
    return alive == expected && (!alive || !registry.all_of<Parent>(child)) ? 0 : 1;
}
