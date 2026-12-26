// What audio can be sent through, whether it is ours or a component in a worker.
#pragma once
#include "protocol.h"

#include <vector>

namespace lv::bridge {

struct ProcessResult { double latency = 0; std::vector<Chunk> chunks; };

// What audio can be sent through.
class Processor {
public:
    virtual ~Processor() = default;
    virtual ProcessResult process(const std::vector<Chunk>& in, uint32_t flags = 0) = 0;
    virtual void reset() = 0; // forgets audio it is holding
    // Audio of the rate "from" would have to be converted to "to" after this. True if it does that itself from now on,
    // so that it happens once. Zeros: forget about that. From any thread.
    virtual bool redirect(uint32_t /*from*/, uint32_t /*to*/) { return false; }
};

} // namespace lv::bridge
