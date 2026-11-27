#include <iostream>

#include "memora/engine.hpp"

int main() {
    std::cout << "Memora Engine\n";
    std::cout << "Name: " << memora::get_engine_name() << '\n';
    std::cout << "Version: " << memora::get_engine_version() << '\n';

    return 0;
}
