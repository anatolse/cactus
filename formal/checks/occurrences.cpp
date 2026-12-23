#define CACTUS_GENERATED_NO_MAIN
#define CACTUS_LINEARIZATION_HARNESS
#include "occurrences.generated.cpp"

// The probe uses the generated event types.
#include "order_probe.hpp"

int main(int argc, char** argv) {
    using namespace cactus_gen::occurrences;
    const OrderProbe probe(argc, argv);
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    const auto target = registry.view<Log>().front();
    if (!registry.valid(target) || registry.get<Log>(target).last != 0 || registry.any_of<Mark, Blue>(target)) {
        std::cerr << "Unexpected initial state\n";
        return 1;
    }
    const cactus::runtime::entt_backend::LinearizationPair pair{"occurrences.Loop/on occurrences.Pulse",
                                                                "occurrences.Paint/on occurrences.Pulse"};
    if (!probe.dispatch(registry, pair, StartEvent{}) || !registry.all_of<Mark, Blue, Log>(target)) {
        std::cerr << "Unexpected ordering or missing traits\n";
        return 1;
    }
    const auto last = registry.get<Log>(target).last;
    std::cout << (probe.ordered      ? "Explicit order"
                  : probe.reversed() ? "Paint first"
                                     : "Loop first")
              << ", last = " << last << '\n';
    return last == (probe.reversed() ? 1 : 2) ? 0 : 1;
}
