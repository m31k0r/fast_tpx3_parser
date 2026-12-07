#pragma once

namespace fasttpx3{

template<typename T>
class NoopQueue {
public:
    bool terminated = false;
    bool try_push(EndOfStream){terminated = true;
        return true;};
    bool try_push(auto){return true;}
};

}
