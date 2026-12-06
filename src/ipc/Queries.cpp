#include "ipc/Queries.hpp"

#include "core/Identity.hpp"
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
    const bool sticky = CVirtualDesktopManager::getInstance().stickyWindows().contains(w.address);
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
                {"sticky", sticky},
                {"group", w.group.empty() ? json(nullptr) : json(w.group)},
                {"focus", w.focus},
                {"home", nullptr}};
}

/** @brief vdstatus.session: the file, when it was written, how many places wait; or null. */
json sessionSummary(const CVirtualDesktopManager &manager) {
    const auto full = manager.sessionStatus();
    if (full.is_null())
        return nullptr;
    return json{{"file", full.at("file")},
                {"saved_at", full.at("saved_at")},
                {"pending", full.at("pending").size()}};
}

} // namespace

json status() {
    auto &manager = CVirtualDesktopManager::getInstance();
    auto &hypr = CHyprlandUtils::get();
    const auto &model = manager.getModel();
    json j = header();
    const auto &config = model.config();
    j["min"] = config.minDesktops();
    j["max"] = config.maxDesktops();
    j["dynamic"] = config.dynamic ? json{{"spare", config.dynamic->spare},
                                         {"shrink_delay_ms", config.dynamic->shrinkDelayMs}}
                                  : json(nullptr);
    j["scratchpads"] = json::array();
    for (const auto &spec : manager.getScratchpads())
        j["scratchpads"].push_back(
            {{"name", spec.name}, {"exec", spec.exec ? json(*spec.exec) : json(nullptr)}});
    j["sticky"] = json::array();
    for (const auto &address : manager.stickyWindows())
        if (const auto window = hypr.getWindow(address))
            j["sticky"].push_back({{"address", address}, {"connector", window->monitor}});

    if (!manager.isReady()) {
        // Before the first setup: an empty state.
        j.update(json{{"count", 0},
                      {"stride", model.config().stride},
                      {"max_slots", model.config().maxSlots},
                      {"profile", nullptr},
                      {"desktops", json::array()},
                      {"groups", json::array()},
                      {"slots", json::array()},
                      {"reserved", json::array()},
                      {"lid", nullptr},
                      {"session", sessionSummary(manager)}});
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

    const auto inScratchpads = manager.scratchpadWindows();
    const auto openScratchpads = manager.openScratchpads();
    j["desktops"] = json::array();
    for (int d = 1; d <= model.count(); ++d) {
        json scratchpads = json::array();
        for (const auto &[ref, windows] : inScratchpads)
            if (ref.desktop == d)
                scratchpads.push_back({{"name", ref.name}, {"windows", windows.size()}});
        const auto runtime = model.runtimeProperties().find(d);
        json runtimeFields = json::array();
        if (runtime != model.runtimeProperties().end())
            runtimeFields = runtime->second.properties.setFields();
        j["desktops"].push_back({{"index", d},
                                 {"name", model.desktopName(d)},
                                 {"properties", json::parse(propertiesJson(model.properties(d)))},
                                 {"runtime", runtimeFields},
                                 {"scratchpads", scratchpads}});
    }

    j["groups"] = json::array();
    for (const auto &group : model.groups()) {
        json slots = json::array();
        for (const auto *slot : model.slotsOfGroup(group))
            slots.push_back(slot->index);
        j["groups"].push_back(
            {{"name", group},
             {"active", model.activeDesktop(group)},
             {"previous", model.previousDesktop(group) ? json(*model.previousDesktop(group))
                                                       : json(nullptr)},
             {"slots", slots}});
    }

    const auto monitors = hypr.getAllMonitors();
    j["slots"] = json::array();
    for (const auto *slot : model.managedSlots()) {
        const auto *monitor = findMonitor(monitors, slot->connector);
        const int desktop = slot->isStatic ? 1 : model.activeDesktop(slot->group);
        const auto wallpaper = model.wallpaperOf(*slot).wallpaper;
        json geometry =
            json{{"x", 0}, {"y", 0}, {"w", 0}, {"h", 0}, {"scale", 1.0}, {"transform", 0}};
        if (monitor)
            geometry = json{{"x", monitor->x},         {"y", monitor->y},
                            {"w", monitor->width},     {"h", monitor->height},
                            {"scale", monitor->scale}, {"transform", monitor->transform}};
        const auto open = openScratchpads.find(slot->connector);
        const json scratchpad =
            open == openScratchpads.end()
                ? json(nullptr)
                : json{{"desktop", open->second.desktop}, {"name", open->second.name}};
        j["slots"].push_back({{"slot", slot->index},
                              {"connector", slot->connector},
                              {"scratchpad", scratchpad},
                              {"output", declarationOf(manager, slot->connector)},
                              {"group", groupOf(*slot)},
                              {"static", slot->isStatic},
                              {"binding", slot->binding == eBinding::Output ? "output" : "slot"},
                              {"lane", slot->lane},
                              {"workspace", model.workspaceId(desktop, *slot)},
                              {"geometry", geometry},
                              {"wallpaper", wallpaper ? json(*wallpaper) : json(nullptr)}});
    }

    j["reserved"] = json::array();
    for (const auto &range : model.reservedRanges())
        j["reserved"].push_back({{"lane", range.lane}, {"from", range.from}, {"to", range.to}});
    if (const auto lid = manager.getLid())
        j["lid"] = {{"output", lid->output}, {"closed", lid->closed}, {"source", lid->source}};
    else
        j["lid"] = nullptr;
    j["session"] = sessionSummary(manager);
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
    const auto inScratchpads = manager.scratchpadWindows();
    const auto openScratchpads = manager.openScratchpads();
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
                {
                    auto entry = windowJson(*window, *monitor);
                    if (const auto *home = manager.getHomes().find(window->address))
                        entry["home"] = home->identity;
                    windowList.push_back(std::move(entry));
                }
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
        json scratchpads = json::array();
        for (const auto &[ref, addresses] : inScratchpads) {
            if (ref.desktop != d)
                continue;
            json windowList = json::array();
            for (const auto &address : addresses) {
                const auto window = hypr.getWindow(address);
                const auto *monitor = window ? findMonitor(monitors, window->monitor) : nullptr;
                if (window && monitor)
                    windowList.push_back(windowJson(*window, *monitor));
            }
            json open = nullptr;
            for (const auto &[connector, r] : openScratchpads)
                if (r == ref)
                    open = connector;
            scratchpads.push_back({{"name", ref.name}, {"open", open}, {"windows", windowList}});
        }
        j["desktops"].push_back({{"index", d},
                                 {"name", model.desktopName(d)},
                                 {"slots", slots},
                                 {"scratchpads", scratchpads}});
    }
    return j;
}

json profile() {
    auto &manager = CVirtualDesktopManager::getInstance();
    const auto &selection = manager.getSelection();
    json j = header();
    j["profile"] = selection ? json{{"name", selection->profile.value_or("")},
                                    {"kind", matchKindName(selection->kind)},
                                    {"forced", selection->forced}}
                             : json(nullptr);
    j["editing"] = manager.editingLayout();
    j["outputs"] = json::array();
    for (const auto &o : CHyprlandUtils::get().getConnectedOutputs()) {
        json entry = {{"connector", o.connector}, {"make", o.make},       {"model", o.model},
                      {"serial", o.serial},       {"enabled", o.enabled}, {"declaration", nullptr}};
        if (selection) {
            const auto plan =
                std::ranges::find(selection->outputs, o.connector, &SOutputPlan::connector);
            if (plan != selection->outputs.end()) {
                entry["declaration"] = plan->declaration ? json(*plan->declaration) : json(nullptr);
                entry["extra"] = plan->extra;
                entry["mode"] = plan->mode;
                entry["scale"] = plan->scale > 0 ? json(plan->scale) : json("auto");
                entry["position"] = {{"x", plan->position.x}, {"y", plan->position.y}};
                entry["mirror_of"] = plan->mirrorOf ? json(*plan->mirrorOf) : json(nullptr);
                if (selection->lidOff == o.connector)
                    entry["lid_closed"] = true;
            }
        }
        if (const auto *slot = manager.getModel().slotForConnector(o.connector);
            slot && slot->managed) {
            entry["slot"] = slot->index;
            entry["group"] = slot->group.empty() ? json(nullptr) : json(slot->group);
            entry["static"] = slot->isStatic;
        }
        j["outputs"].push_back(entry);
    }
    j["profiles"] = json::array();
    for (const auto &[name, applicable] : manager.getProfileChoices())
        j["profiles"].push_back({{"name", name}, {"applicable", applicable}});
    j["warnings"] = selection ? json(selection->warnings) : json::array();
    return j;
}

std::string identify() {
    const auto &selection = CVirtualDesktopManager::getInstance().getSelection();
    std::string out;
    for (const auto &o : CHyprlandUtils::get().getConnectedOutputs()) {
        std::optional<std::string> name;
        if (selection) {
            const auto plan =
                std::ranges::find(selection->outputs, o.connector, &SOutputPlan::connector);
            if (plan != selection->outputs.end())
                name = plan->declaration;
        }
        out += identifyLine({o.connector, o.make, o.model, o.serial, 0, 0}, name) + "\n";
    }
    return out;
}

std::string profileText(const json &p) {
    std::ostringstream out;
    if (p.at("profile").is_null())
        out << "no outputs or profiles declared: Hyprland's monitor configuration applies\n";
    else
        out << std::format("profile: {} ({}{})\n",
                           p["profile"]["name"].get<std::string>().empty()
                               ? std::string("none")
                               : p["profile"]["name"].get<std::string>(),
                           p["profile"]["kind"].get<std::string>(),
                           p["profile"]["forced"].get<bool>() ? ", forced" : "");
    if (p.value("editing", false))
        out << "layout: arranged by hand (vdctl layout edit): capture, then reload or cancel\n";
    for (const auto &o : p.at("outputs")) {
        out << std::format("{}: {} {} {}", o["connector"].get<std::string>(),
                           o["make"].get<std::string>(), o["model"].get<std::string>(),
                           o["serial"].get<std::string>());
        if (o.contains("declaration"))
            out << std::format(" → {}", o["declaration"].is_null()
                                            ? std::string("unknown")
                                            : o["declaration"].get<std::string>());
        if (o.value("extra", false))
            out << " (extra)";
        if (!o["enabled"].get<bool>())
            out << ", off";
        if (o.value("lid_closed", false))
            out << " (lid closed)";
        if (o.contains("slot"))
            out << std::format(", slot {}", o["slot"].get<int>());
        out << "\n";
    }
    if (!p.at("profiles").empty()) {
        out << "profiles:";
        for (const auto &pr : p.at("profiles"))
            out << " " << pr["name"].get<std::string>()
                << (pr["applicable"].get<bool>() ? "" : " (not connected)");
        out << "\n";
    }
    for (const auto &w : p.at("warnings"))
        out << "warning: " << w.get<std::string>() << "\n";
    return out.str();
}

json rules() {
    json j = header();
    j["rules"] = json::array();
    for (const auto &r : CVirtualDesktopManager::getInstance().getAppRules()) {
        json match = json::object();
        for (const auto &[key, value] : r.rule.match)
            match[key] = value;
        json target = {{"kind", "focused"}, {"value", nullptr}};
        switch (r.rule.target.kind) {
        case SAppTarget::eKind::Slot:
            target = {{"kind", "slot"}, {"value", r.rule.target.slot}};
            break;
        case SAppTarget::eKind::Output:
            target = {{"kind", "output"}, {"value", r.rule.target.name}};
            break;
        case SAppTarget::eKind::Group:
            target = {{"kind", "group"}, {"value", r.rule.target.name}};
            break;
        case SAppTarget::eKind::Focused:
            break;
        }
        j["rules"].push_back({
            {"name", r.rule.name},
            {"match", match},
            {"desktop", r.rule.sticky ? json(nullptr) : json(r.rule.desktop)},
            {"target", target},
            {"follow", r.rule.follow},
            {"sticky", r.rule.sticky},
            {"workspace", r.placement ? json(r.placement->workspace) : json(nullptr)},
            {"output", r.placement ? json(r.placement->connector) : json(nullptr)},
            {"fallback", r.placement && r.placement->fallback},
            {"desktop_fallback", r.placement && r.placement->desktopFallback},
            {"error", r.error.empty() ? json(nullptr) : json(r.error)},
        });
    }
    return j;
}

json session() {
    json j = header();
    j["session"] = CVirtualDesktopManager::getInstance().sessionStatus();
    return j;
}

std::string sessionText(const json &j) {
    const auto &s = j.at("session");
    if (s.is_null())
        return "session: off (persist = false)\n";
    std::ostringstream out;
    out << std::format("session: {}{}\n", s.at("file").get<std::string>(),
                       s.at("writable").get<bool>() ? "" : " (not written: another instance)");
    if (s.at("saved_at").is_number())
        out << std::format("saved at: {} ms\n", s.at("saved_at").get<int64_t>());
    if (s.at("restored").is_string())
        out << std::format("restored after a {}\n", s.at("restored").get<std::string>());
    for (const auto &p : s.at("pending"))
        out << std::format("waiting: {} \"{}\" desktop {} on {} → {}\n",
                           p.at("class").get<std::string>(), p.at("title").get<std::string>(),
                           p.at("desktop").get<int>(), p.at("display").get<std::string>(),
                           p.at("workspace").is_number()
                               ? std::format("workspace {}{}", p.at("workspace").get<int64_t>(),
                                             p.at("away").get<bool>() ? " (display away)" : "")
                               : std::string("nowhere yet"));
    return out.str();
}

std::string rulesText(const json &r) {
    std::ostringstream out;
    for (const auto &rule : r.at("rules")) {
        std::string match;
        for (const auto &[key, value] : rule.at("match").items())
            match += std::format("{}{}={}", match.empty() ? "" : " ", key,
                                 value.get<std::string>());
        if (rule.value("sticky", false)) {
            out << std::format("{}: {} -> sticky\n", rule.at("name").get<std::string>(), match);
            if (!rule.at("error").is_null())
                out << std::format("  refused: {}\n", rule.at("error").get<std::string>());
            continue;
        }
        const auto &target = rule.at("target");
        std::string where = target.at("kind").get<std::string>();
        if (!target.at("value").is_null())
            where += " " + (target.at("value").is_string() ? target.at("value").get<std::string>()
                                                           : target.at("value").dump());
        out << std::format("{}: {} -> desktop {} on {}{}\n", rule.at("name").get<std::string>(),
                           match, rule.at("desktop").get<int>(), where,
                           rule.at("follow").get<bool>() ? " (follow)" : "");
        if (!rule.at("error").is_null())
            out << std::format("  refused: {}\n", rule.at("error").get<std::string>());
        else if (rule.at("workspace").is_null())
            out << "  suspended: the focused output is not managed\n";
        else
            out << std::format("  now: workspace {} on {}{}\n", rule.at("workspace").get<int64_t>(),
                               rule.at("output").get<std::string>(),
                               rule.at("fallback").get<bool>() ? " (target missing: fallback)"
                                                               : "");
    }
    if (r.at("rules").empty())
        out << "no application rules\n";
    return out.str();
}

std::string statusText(const json &s) {
    std::ostringstream out;
    out << std::format("desktops: {} (stride {}, max_slots {})\n", s.at("count").get<int>(),
                       s.at("stride").get<int>(), s.at("max_slots").get<int>());
    for (const auto &d : s.at("desktops")) {
        out << std::format("  {} {}", d.at("index").get<int>(), d.at("name").get<std::string>());
        // The properties as field=value, gaps and options compact; runtime fields marked *.
        const auto runtime = d.value("runtime", json::array());
        for (const auto &[field, value] : d.value("properties", json::object()).items()) {
            std::string text = value.is_string() ? value.get<std::string>() : value.dump();
            if (value.is_array()) {
                text.clear();
                for (const auto &n : value)
                    text += (text.empty() ? "" : ",") + n.dump();
            }
            const bool set = std::ranges::find(runtime, json(field)) != runtime.end();
            out << std::format(" {}{}={}", field, set ? "*" : "", text);
        }
        for (const auto &sp : d.value("scratchpads", json::array()))
            out << std::format(" [{}: {} window(s)]", sp.at("name").get<std::string>(),
                               sp.at("windows").get<int>());
        out << "\n";
    }
    for (const auto &g : s.at("groups"))
        out << std::format("group {}: desktop {}{}\n", g.at("name").get<std::string>(),
                           g.at("active").get<int>(),
                           g.value("previous", json()).is_number()
                               ? std::format(" (previous {})", g.at("previous").get<int>())
                               : "");
    for (const auto &sl : s.at("slots")) {
        const auto &geo = sl.at("geometry");
        out << std::format("slot {} {}: lane {}, workspace {}, {}x{} at {},{} scale {}\n",
                           sl.at("slot").get<int>(), sl.at("connector").get<std::string>(),
                           sl.at("lane").get<int>(), sl.at("workspace").get<int64_t>(),
                           geo.at("w").get<int>(), geo.at("h").get<int>(), geo.at("x").get<int>(),
                           geo.at("y").get<int>(), geo.at("scale").get<double>());
        if (const auto &w = sl.value("wallpaper", json()); w.is_string())
            out << std::format("  wallpaper {}\n", w.get<std::string>());
        if (const auto &sp = sl.value("scratchpad", json()); sp.is_object())
            out << std::format("  scratchpad {} of desktop {} open\n",
                               sp.at("name").get<std::string>(), sp.at("desktop").get<int>());
    }
    if (const auto sticky = s.value("sticky", json::array()); !sticky.empty())
        out << std::format("sticky: {} window(s)\n", sticky.size());
    for (const auto &r : s.at("reserved"))
        out << std::format("reserved: lane {} workspaces {}-{}\n", r.at("lane").get<int>(),
                           r.at("from").get<int64_t>(), r.at("to").get<int64_t>());
    if (const auto &lid = s.value("lid", json()); lid.is_object())
        out << std::format("lid: {} {} ({})\n", lid.at("output").get<std::string>(),
                           lid.at("closed").get<bool>() ? "closed" : "open",
                           lid.at("source").get<std::string>());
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
                    win.at("y").get<double>(),
                    std::string(win.at("floating").get<bool>() ? " floating" : "") +
                        (win.value("sticky", false) ? " sticky" : ""));
        }
    }
    return out.str();
}

} // namespace VDM::Queries
