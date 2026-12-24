#define CACTUS_GENERATED_NO_MAIN
#define CACTUS_LINEARIZATION_HARNESS
#include "range_loss.generated.cpp"
#include "order_probe.hpp"

int main(int argc, char** argv) {
    using namespace cactus_gen::range_loss;
    const OrderProbe probe(argc, argv);
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    if (registry.view<Board>().size() != 1 || registry.view<Piece>().size() != 1) {
        return 1;
    }
    const auto board = registry.view<Board>().front();
    const auto token = registry.view<Piece>().front();
    if (registry.all_of<Spot>(token) ||
        !probe.dispatch(registry, {"range_loss.First/on range_loss.Inspect", "range_loss.Second/on range_loss.Inspect"},
                        InspectEvent{}) || registry.valid(board) || !registry.valid(token)) {
        return 1;
    }
    const auto* spot = registry.try_get<Spot>(token);
    std::cout << (probe.ordered ? "Explicit order" : probe.reversed() ? "Destroy first" : "Add first")
              << ", has spot = " << std::boolalpha << (spot != nullptr) << '\n';
    if (probe.reversed()) {
        return spot == nullptr ? 0 : 1;
    }
    return spot != nullptr && spot->board == board && spot->x == 3 ? 0 : 1;
}
