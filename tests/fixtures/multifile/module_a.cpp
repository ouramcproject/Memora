#include "shared.hpp"

void shared::SharedService::ping() {}

int first_unit() {
    shared::SharedPacket packet{};
    return packet.id;
}
