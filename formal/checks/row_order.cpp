#define CACTUS_GENERATED_NO_MAIN
#define CACTUS_LINEARIZATION_HARNESS
#include "row_order.generated.cpp"
#include "relation_probe.hpp"

int main(int argc, char** argv) {
    using namespace cactus_gen::row_order;
    const OrderProbe probe(argc, argv);
    return check_relation<Log, Node, Link>(probe,
        {"row_order.First/on row_order.Inspect", "row_order.Second/on row_order.Inspect"},
        InspectEvent{}, 2, 2, probe.reversed() ? 2 : 1);
}
