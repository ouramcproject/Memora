#pragma once

namespace shared {

struct SharedPacket {
    int id;
    double value;
};

class SharedService {
public:
    void ping();
};

}
