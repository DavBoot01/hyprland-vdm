#include "ipc/Events.hpp"

#include "hypr/HyprlandUtils.hpp"
#include "ipc/Queries.hpp"
#include "log/LoggerFacade.hpp"

#include <format>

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

void post(std::string_view topic, nlohmann::json payload) {
    payload["v"] = Queries::API_VERSION;
    payload["seq"] = ++g_seq;
    // dump() without indentation keeps the event on one line; strings are escaped.
    const auto data = payload.dump();
    if (data.size() > 4096)
        AppLog::logWarn(
            std::format("event vdm.{} larger than 4 KiB ({} bytes)", topic, data.size()));
    CHyprlandUtils::get().postSocket2(std::format("vdm.{}", topic), data);
}

} // namespace VDM::Events
