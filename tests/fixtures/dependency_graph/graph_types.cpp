#include "graph_types.hpp"

namespace memora_test {

Component* Derived::get_component() {
    return component_pointer;
}

void Derived::set_component(Component& item) {
    component_reference = item;
}

}
