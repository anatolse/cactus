#define CACTUS_GENERATED_NO_MAIN
#define CACTUS_LINEARIZATION_HARNESS
#include "end_trait.generated.cpp"
#include "relation_probe.hpp"

int main(int argc, char** argv) {
    using namespace cactus_gen::end_trait;
    const OrderProbe probe(argc, argv);
    const int count = probe.reversed() ? 0 : 1;
    return check_relation<Log, Node, Link>(probe,
        {"end_trait.First/on end_trait.Inspect", "end_trait.Second/on end_trait.Inspect"},
        InspectEvent{}, 1, static_cast<std::size_t>(count), count);
}
