#pragma once

namespace memora_test {

// Deliberate mutual dependency for circular-dependency regression testing.
struct CycleB;

struct CycleA {
    CycleB* peer;
};

struct CycleB {
    CycleA* peer;
};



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
