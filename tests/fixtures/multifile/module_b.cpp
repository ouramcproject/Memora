#include "shared.hpp"

int second_unit() {
    shared::SharedService service;
    service.ping();
    return 0;
}
