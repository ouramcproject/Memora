#pragma once

namespace memora_test {

struct Base {
    int identifier;
    virtual ~Base() = default;
};

struct Component {
    double value;
};

struct Derived : public Base {
    Component component;
    Component* component_pointer;
    Component& component_reference;

    explicit Derived(Component& item)
        : component_pointer(nullptr), component_reference(item) {}

    Component* get_component();
    void set_component(Component& item);
};

}
