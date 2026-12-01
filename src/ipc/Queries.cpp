#include "ipc/Queries.hpp"

#include "hypr/HyprlandUtils.hpp"
#include "ipc/Events.hpp"
#include "manager/VirtualDesktopManager.hpp"

#include <format>
#include <sstream>

namespace VDM::Queries {

namespace {

using json = nlohmann::json;

json header() {
    return json{{"api", API_VERSION}, {"seq", Events::currentSeq()}};
}

const CHyprlandUtils::MonitorInfo *
findMonitor(const std::vector<CHyprlandUtils::MonitorInfo> &monitors, const std::string &name) {
    const auto it = std::ranges::find(monitors, name, &CHyprlandUtils::MonitorInfo::name);
    return it == monitors.end() ? nullptr : &*it;
}

/** @brief vdm.output name of the display on @p connector, or null. */
json declarationOf(const CVirtualDesktopManager &manager, const std::string &connector) {
    if (const auto &selection = manager.getSelection()) {
        const auto plan = std::ranges::find(selection->outputs, connector, &SOutputPlan::connector);
        if (plan != selection->outputs.end() && plan->declaration)
            return *plan->declaration;
    }
    return nullptr;
}

json groupOf(const SSlot &slot) {
    return slot.group.empty() ? json(nullptr) : json(slot.group);
}

std::string_view fullscreenName(int mode) {
    switch (mode) {
    case 1:
        return "maximized";
    case 2:
        return "fullscreen";
    default:
        return "none";
    }
}

json windowJson(const CHyprlandUtils::WindowInfo &w, const CHyprlandUtils::MonitorInfo &output) {
    return json{{"address", w.address},
                {"class", w.appClass},
                {"title", w.title},
                {"x", w.x - output.x},
                {"y", w.y - output.y},
                {"w", w.w},
                {"h", w.h},
                {"floating", w.floating},
                {"fullscreen", fullscreenName(w.fullscreen)},
                {"pinned", w.pinned},
                {"group", w.group.empty() ? json(nullptr) : json(w.group)},
                {"focus", w.focus}};
}

} // namespace

json status() {
    auto &manager = CVirtualDesktopManager::getInstance();
    auto &hypr = CHyprlandUtils::get();
    const auto &model = manager.getModel();
    json j = header();

    if (!manager.isReady()) {
        // Before the first setup: an empty state.
        j.update(json{{"count", 0},
                      {"stride", model.config().stride},
                      {"max_slots", model.config().maxSlots},
                      {"profile", nullptr},
                      {"desktops", json::array()},
                      {"groups", json::array()},
                      {"slots", json::array()},
                      {"reserved", json::array()}});
        return j;
    }

    j["count"] = model.count();
    j["stride"] = model.config().stride;
    j["max_slots"] = model.config().maxSlots;
    if (const auto &selection = manager.getSelection())
        j["profile"] = json{{"name", selection->profile.value_or("")},
                            {"kind", matchKindName(selection->kind)},
                            {"forced", selection->forced}};
    else
        j["profile"] = json{{"name", ""}, {"kind", "fallback"}, {"forced", false}};

    j["desktops"] = json::array();
    for (int d = 1; d <= model.count(); ++d)
        j["desktops"].push_back({{"index", d}, {"name", model.desktopName(d)}});

    j["groups"] = json::array();
    for (const auto &group : model.groups()) {
        json slots = json::array();
        for (const auto *slot : model.slotsOfGroup(group))
            slots.push_back(slot->index);
        j["groups"].push_back(
            {{"name", group}, {"active", model.activeDesktop(group)}, {"slots", slots}});
    }

    const auto monitors = hypr.getAllMonitors();
    j["slots"] = json::array();
    for (const auto *slot : model.managedSlots()) {
        const auto *monitor = findMonitor(monitors, slot->connector);
        const int desktop = slot->isStatic ? 1 : model.activeDesktop(slot->group);
        json geometry =
            json{{"x", 0}, {"y", 0}, {"w", 0}, {"h", 0}, {"scale", 1.0}, {"transform", 0}};
        if (monitor)
            geometry = json{{"x", monitor->x},         {"y", monitor->y},
                            {"w", monitor->width},     {"h", monitor->height},
                            {"scale", monitor->scale}, {"transform", monitor->transform}};
        j["slots"].push_back({{"slot", slot->index},
                              {"connector", slot->connector},
                              {"output", declarationOf(manager, slot->connector)},
                              {"group", groupOf(*slot)},
                              {"static", slot->isStatic},
                              {"binding", slot->binding == eBinding::Output ? "output" : "slot"},
                              {"lane", slot->lane},
                              {"workspace", model.workspaceId(desktop, *slot)},
                              {"geometry", geometry}});
    }

    j["reserved"] = json::array();
    for (const auto &range : model.reservedRanges())
        j["reserved"].push_back({{"lane", range.lane}, {"from", range.from}, {"to", range.to}});
    return j;
}

Result<json> windows(std::optional<int> desktop) {
    auto &manager = CVirtualDesktopManager::getInstance();
    auto &hypr = CHyprlandUtils::get();
    const auto &model = manager.getModel();
    json j = header();
    j["desktops"] = json::array();
    if (!manager.isReady())
        return j;
    if (desktop && (*desktop < 1 || *desktop > model.count()))
        return fail(eErrorCode::NotFound,
                    std::format("no desktop {} (there are {})", *desktop, model.count()));

    const auto monitors = hypr.getAllMonitors();
    for (int d = desktop.value_or(1); d <= desktop.value_or(model.count()); ++d) {
        json slots = json::array();
        for (const auto *slot : model.managedSlots()) {
            if (slot->isStatic && d != 1)
                continue; // static slots are listed under desktop 1 only
            const auto *monitor = findMonitor(monitors, slot->connector);
            if (!monitor)
                continue;
            const auto id = model.workspaceId(d, *slot);
            json windowList = json::array();
            for (const auto &address : hypr.getWindowsOnWorkspace(id))
                if (const auto window = hypr.getWindow(address))
                    windowList.push_back(windowJson(*window, *monitor));
            slots.push_back({{"slot", slot->index},
                             {"connector", slot->connector},
                             {"group", groupOf(*slot)},
                             {"static", slot->isStatic},
                             {"workspace", id},
                             {"active", monitor->activeWorkspaceID == id},
                             {"output",
                              {{"w", monitor->width},
                               {"h", monitor->height},
                               {"scale", monitor->scale},
                               {"reserved",
                                {{"top", monitor->reservedTop},
                                 {"right", monitor->reservedRight},
                                 {"bottom", monitor->reservedBottom},
                                 {"left", monitor->reservedLeft}}}}},
                             {"windows", windowList}});
        }
        j["desktops"].push_back({{"index", d}, {"name", model.desktopName(d)}, {"slots", slots}});
    }
    return j;
}

std::string statusText(const json &s) {
    std::ostringstream out;
    out << std::format("desktops: {} (stride {}, max_slots {})\n", s.at("count").get<int>(),
                       s.at("stride").get<int>(), s.at("max_slots").get<int>());
    for (const auto &d : s.at("desktops"))
        out << std::format("  {} {}\n", d.at("index").get<int>(), d.at("name").get<std::string>());
    for (const auto &g : s.at("groups"))
        out << std::format("group {}: desktop {}\n", g.at("name").get<std::string>(),
                           g.at("active").get<int>());
    for (const auto &sl : s.at("slots")) {
        const auto &geo = sl.at("geometry");
        out << std::format("slot {} {}: lane {}, workspace {}, {}x{} at {},{} scale {}\n",
                           sl.at("slot").get<int>(), sl.at("connector").get<std::string>(),
                           sl.at("lane").get<int>(), sl.at("workspace").get<int64_t>(),
                           geo.at("w").get<int>(), geo.at("h").get<int>(), geo.at("x").get<int>(),
                           geo.at("y").get<int>(), geo.at("scale").get<double>());
    }
    for (const auto &r : s.at("reserved"))
        out << std::format("reserved: lane {} workspaces {}-{}\n", r.at("lane").get<int>(),
                           r.at("from").get<int64_t>(), r.at("to").get<int64_t>());
    return out.str();
}

std::string windowsText(const json &w) {
    std::ostringstream out;
    for (const auto &d : w.at("desktops")) {
        out << std::format("desktop {} {}\n", d.at("index").get<int>(),
                           d.at("name").get<std::string>());
        for (const auto &sl : d.at("slots")) {
            out << std::format("  slot {} {} workspace {}{}\n", sl.at("slot").get<int>(),
                               sl.at("connector").get<std::string>(),
                               sl.at("workspace").get<int64_t>(),
                               sl.at("active").get<bool>() ? " (shown)" : "");
            for (const auto &win : sl.at("windows"))
                out << std::format(
                    "    {} {} \"{}\" {}x{} at {},{}{}\n", win.at("address").get<std::string>(),
                    win.at("class").get<std::string>(), win.at("title").get<std::string>(),
                    win.at("w").get<double>(), win.at("h").get<double>(), win.at("x").get<double>(),
                    win.at("y").get<double>(), win.at("floating").get<bool>() ? " floating" : "");
        }
    }
    return out.str();
}

} // namespace VDM::Queries
