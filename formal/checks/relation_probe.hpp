#pragma once

#include "order_probe.hpp"

template <class Log, class Node, class Link, class Event>
int check_relation(const OrderProbe& probe, const cactus::runtime::entt_backend::LinearizationPair& pair,
                   Event event, std::size_t initial_nodes, std::size_t expected_rows, int expected_result) {
    namespace rt = cactus::runtime::entt_backend;
    entt::registry registry;
    cactus_headless_test::init_and_load(registry);
    const auto logs = registry.view<Log>();
    if (logs.size() != 1 || registry.view<Node>().size() != initial_nodes ||
        rt::relation_store<Link>(registry).size() != 0) {
        return 1;
    }
    const auto entity = logs.front();
    if (registry.get<Log>(entity).first != 0 || !probe.dispatch(registry, pair, event) ||
        registry.view<Node>().size() != 2 || rt::relation_store<Link>(registry).size() != expected_rows) {
        return 1;
    }
    cactus_headless_test::drive_frame(registry);
    const auto result = registry.get<Log>(entity).first;
    std::cout << (probe.ordered ? "Explicit order" : probe.reversed() ? "Second, First" : "First, Second")
              << ", rows = " << expected_rows << ", observed = " << result << '\n';
    return result == expected_result ? 0 : 1;
}
