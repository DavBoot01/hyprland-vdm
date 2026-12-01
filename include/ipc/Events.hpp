#pragma once

/**
 * @file Events.hpp
 * @brief Sequence numbers of the events posted on socket2 (vdm.* lines).
 */

#include <cstdint>

namespace VDM::Events {

/** @brief seq of the last event posted since the plugin was loaded (0: none yet). */
uint64_t currentSeq();

/** @brief Starts counting from zero again: called on load. */
void reset();

} // namespace VDM::Events
