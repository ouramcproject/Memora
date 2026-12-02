#include <iostream>
#include <string>

struct Student {
    int id;
    char grade;
    double marks;
};

// A3: bit-field layout test
struct BitFlags {
    unsigned int ready : 1;
    unsigned int mode : 3;
    char marker;
};

class Engine {
public:
    int power;

    void start() {
        std::cout << "Engine started\n";
    }
};

int globalCount = 10;

int calculate(int* value) {
    int localValue = *value;
    return localValue * 2;
}

int main() {
    Student student;
    Engine engine;

    int number = 25;
    int* pointer = &number;

    engine.start();

    std::cout << calculate(pointer) << '\n';
    return 0;
}

// A2: namespace and inheritance test cases
namespace demo {

class Base {
public:
    virtual void execute() {}
};

class Derived : public Base {
};

class MultipleBase {
};

class Combined : public Base, public MultipleBase {
};

namespace inner {
    struct Item {
        int value;
    };
}

}

// A2 Stage 2: constructors, destructors and templates
namespace demo {

class Widget {
public:
    Widget();
    explicit Widget(int value);
    virtual ~Widget();
    virtual void render() = 0;
};

inline Widget::Widget() = default;

inline Widget::Widget(int value) {
    (void)value;
}

inline Widget::~Widget() = default;

template<typename T, int Size>
class Buffer {
public:
    T values[Size];
};

template<typename T>
T identity(T value) {
    return value;
}

}
