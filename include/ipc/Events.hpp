#pragma once

/**
 * @file Events.hpp
 * @brief The plugin's socket2 events: one line "vdm.<topic>>>{json}" each.
 *
 * Every payload carries "v" (API version) and "seq", which starts at 1 when the plugin is
 * loaded and grows by one per event; queries report the seq of the last event posted.
 */

#include <cstdint>
#include <nlohmann/json.hpp>
#include <string_view>

namespace VDM::Events {

/** @brief seq of the last event posted since the plugin was loaded (0: none yet). */
uint64_t currentSeq();

/** @brief Starts counting from zero again: called on load. */
void reset();

/** @brief Posts vdm.<topic> with @p payload plus "v" and the next "seq". */
void post(std::string_view topic, nlohmann::json payload = nlohmann::json::object());

} // namespace VDM::Events
