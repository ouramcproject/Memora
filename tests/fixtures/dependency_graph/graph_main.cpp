#include "graph_types.hpp"

int main() {
    memora_test::Component component{};
    memora_test::Derived derived(component);
    derived.component_pointer = &component;
    derived.set_component(component);
    return 0;
}
