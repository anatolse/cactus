#define CACTUS_GENERATED_NO_MAIN
#define CACTUS_LINEARIZATION_HARNESS
#include "effects.generated.cpp"

// The probe uses the generated event types.
#include "order_probe.hpp"

int main(int argc, char** argv) {
    using namespace cactus_gen::effects;
    using cactus_gen::stdlib::camera::viewport::Viewport;
    const OrderProbe probe(argc, argv);
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    const auto scene = registry.view<Log>().front();
    if (!registry.valid(scene) || !registry.all_of<Viewport>(scene) || !registry.get<Viewport>(scene).active ||
        registry.get<Log>(scene).was_active) {
        std::cerr << "Unexpected initial viewport\n";
        return 1;
    }
    const cactus::runtime::entt_backend::LinearizationPair pair{"effects.Enter/on effects.Inspect",
                                                                "effects.Sample/on effects.Inspect"};
    if (!probe.dispatch(registry, pair, InspectEvent{}) || !registry.all_of<Viewport, Log>(scene) ||
        registry.get<Viewport>(scene).active) {
        std::cerr << "Unexpected ordering or active scene viewport\n";
        return 1;
    }
    const bool seen = registry.get<Log>(scene).was_active;
    std::cout << (probe.ordered      ? "Explicit order"
                  : probe.reversed() ? "Sample first"
                                     : "Enter first")
              << ", was_active = " << std::boolalpha << seen << '\n';
    return seen == probe.reversed() ? 0 : 1;
}
