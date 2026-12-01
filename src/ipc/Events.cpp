#include "ipc/Events.hpp"

namespace VDM::Events {

namespace {
uint64_t g_seq = 0;
} // namespace

uint64_t currentSeq() {
    return g_seq;
}

void reset() {
    g_seq = 0;
}

} // namespace VDM::Events
