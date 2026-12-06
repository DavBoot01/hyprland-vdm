#include "core/Session.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <fstream>
#include <sstream>
#include <system_error>
#include <unistd.h>

namespace VDM::Session {

using json = nlohmann::json;

namespace {

json rectJson(const std::optional<SRect> &r) {
    if (!r)
        return nullptr;
    return {{"x", r->x}, {"y", r->y}, {"w", r->w}, {"h", r->h}};
}

std::optional<SRect> rectFrom(const json &j) {
    if (j.is_null())
        return std::nullopt;
    return SRect{j.at("x").get<double>(), j.at("y").get<double>(), j.at("w").get<double>(),
                 j.at("h").get<double>()};
}

template <typename T> T value(const json &j, const char *key, T fallback) {
    const auto it = j.find(key);
    if (it == j.end() || it->is_null())
        return fallback;
    return it->get<T>();
}

template <typename T> std::optional<T> optional(const json &j, const char *key) {
    const auto it = j.find(key);
    if (it == j.end() || it->is_null())
        return std::nullopt;
    return it->get<T>();
}

} // namespace

std::string toJson(const SSession &s) {
    json names = json::object();
    for (const auto &[desktop, name] : s.names)
        names[std::to_string(desktop)] = name;

    json properties = json::object();
    for (const auto &[desktop, runtime] : s.properties)
        properties[std::to_string(desktop)] = {
            {"set", json::parse(propertiesJson(runtime.properties))},
            {"replaces_configured", runtime.replacesConfigured}};

    json groups = json::array();
    for (const auto &g : s.groups) {
        groups.push_back({{"name", g.name},
                          {"active", g.active},
                          {"previous", g.previous ? json(*g.previous) : json(nullptr)}});
    }

    json homes = json::array();
    for (const auto &[address, h] : s.homes) {
        homes.push_back({{"address", address},
                         {"identity", h.identity},
                         {"lane", h.lane},
                         {"floating", rectJson(h.floating)},
                         {"fullscreen", h.fullscreen}});
    }

    const auto placesJson = [](const std::vector<SPlace> &list) {
        json out = json::array();
        for (const auto &p : list) {
            json place = {{"class", p.appClass},
                          {"initial_title", p.initialTitle},
                          {"desktop", p.desktop},
                          {"display", p.identity},
                          {"static", p.isStatic},
                          {"floating", rectJson(p.floating)},
                          {"fullscreen", p.fullscreen},
                          {"focus", p.focus}};
            if (p.scratchpad)
                place["scratchpad"] = *p.scratchpad;
            if (p.sticky)
                place["sticky"] = true;
            out.push_back(std::move(place));
        }
        return out;
    };

    const json lid = s.lidClosed ? json(*s.lidClosed ? "closed" : "open") : json(nullptr);
    const json out = {
        {"format", FORMAT},
        {"instance", s.instance},
        {"saved_at", s.savedAt},
        {"plugin", s.plugin},
        {"desktops", {{"count", s.count}, {"names", names}, {"properties", properties}}},
        {"groups", groups},
        {"forced_profile", s.forcedProfile ? json(*s.forcedProfile) : json(nullptr)},
        {"lid", lid},
        {"homes", homes},
        {"sticky", s.sticky},
        {"places", placesJson(s.places)},
        {"pending", placesJson(s.pending)},
    };
    return out.dump(2) + "\n";
}

std::expected<SSession, std::string> fromJson(std::string_view text) {
    const json j = json::parse(text, nullptr, false);
    if (j.is_discarded())
        return std::unexpected("not JSON");
    if (!j.is_object())
        return std::unexpected("not a JSON object");

    try {
        const int format = value(j, "format", 0);
        if (format < 1)
            return std::unexpected("no format version");
        if (format > FORMAT)
            return std::unexpected("format " + std::to_string(format) + " is newer than " +
                                   std::to_string(FORMAT));

        SSession s;
        s.instance = value<std::string>(j, "instance", "");
        s.savedAt = value<std::int64_t>(j, "saved_at", 0);
        s.plugin = value<std::string>(j, "plugin", "");

        if (const auto it = j.find("desktops"); it != j.end() && it->is_object()) {
            s.count = value(*it, "count", 0);
            if (const auto n = it->find("names"); n != it->end() && n->is_object()) {
                for (const auto &[key, name] : n->items()) {
                    int desktop = 0;
                    const auto *end = key.data() + key.size();
                    if (std::from_chars(key.data(), end, desktop).ptr != end || desktop < 1)
                        return std::unexpected("desktop name key '" + key + "' is not a number");
                    s.names[desktop] = name.get<std::string>();
                }
            }
            if (const auto p = it->find("properties"); p != it->end() && p->is_object()) {
                for (const auto &[key, entry] : p->items()) {
                    int desktop = 0;
                    const auto *end = key.data() + key.size();
                    if (std::from_chars(key.data(), end, desktop).ptr != end || desktop < 1)
                        return std::unexpected("desktop properties key '" + key +
                                               "' is not a number");
                    auto set = propertiesFromJson(entry.at("set").dump());
                    if (!set)
                        return std::unexpected("properties of desktop " + key + ": " + set.error());
                    s.properties[desktop] = {std::move(*set),
                                             value(entry, "replaces_configured", false)};
                }
            }
        }

        for (const auto &g : value(j, "groups", json::array())) {
            s.groups.push_back({g.at("name").get<std::string>(), value(g, "active", 1),
                                optional<int>(g, "previous")});
        }

        s.forcedProfile = optional<std::string>(j, "forced_profile");
        if (const auto lid = optional<std::string>(j, "lid")) {
            if (*lid != "closed" && *lid != "open")
                return std::unexpected("lid is '" + *lid + "'");
            s.lidClosed = *lid == "closed";
        }

        for (const auto &a : value(j, "sticky", json::array()))
            s.sticky.push_back(a.get<std::string>());
        for (const auto &h : value(j, "homes", json::array())) {
            s.homes[h.at("address").get<std::string>()] =
                SHome{h.at("identity").get<std::string>(), value(h, "lane", 0),
                      rectFrom(value(h, "floating", json(nullptr))), value(h, "fullscreen", 0)};
        }

        const auto readPlaces = [&](const char *key, std::vector<SPlace> &into) {
            for (const auto &p : value(j, key, json::array())) {
                into.push_back({p.at("class").get<std::string>(),
                                value<std::string>(p, "initial_title", ""), value(p, "desktop", 1),
                                value<std::string>(p, "display", ""), value(p, "static", false),
                                rectFrom(value(p, "floating", json(nullptr))),
                                value(p, "fullscreen", 0), value(p, "focus", 0)});
                if (const auto it = p.find("scratchpad"); it != p.end() && it->is_string())
                    into.back().scratchpad = it->get<std::string>();
                into.back().sticky = value(p, "sticky", false);
            }
        };
        readPlaces("places", s.places);
        readPlaces("pending", s.pending);
        return s;
    } catch (const json::exception &e) {
        return std::unexpected(std::string("a field has the wrong type: ") + e.what());
    }
}

SDesktopsRestore planDesktops(const SSession &session, int starting, int minCount, int maxCount,
                              bool variable, const std::vector<std::string> &groups) {
    SDesktopsRestore out;
    out.count = variable ? std::clamp(std::max(starting, session.count), minCount, maxCount)
                         : minCount;
    for (const auto &[desktop, name] : session.names)
        if (desktop >= 1 && desktop <= out.count)
            out.names.emplace(desktop, name);
    for (const auto &[desktop, runtime] : session.properties)
        if (desktop >= 1 && desktop <= out.count)
            out.properties.emplace(desktop, runtime);
    for (const auto &g : session.groups) {
        if (std::ranges::find(groups, g.name) == groups.end() || g.active < 1 ||
            g.active > out.count)
            continue;
        auto group = g;
        if (group.previous &&
            (*group.previous < 1 || *group.previous > out.count || *group.previous == g.active))
            group.previous.reset();
        out.groups.push_back(std::move(group));
    }
    return out;
}

std::filesystem::path defaultPath(const char *xdgStateHome, const char *home) {
    std::filesystem::path base;
    if (xdgStateHome && *xdgStateHome == '/')
        base = xdgStateHome;
    else if (home && *home)
        base = std::filesystem::path(home) / ".local" / "state";
    else
        return {};
    return base / "hyprland-vdm" / "session.json";
}

std::expected<void, std::string> writeAtomic(const std::filesystem::path &path,
                                             std::string_view content) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec)
        return std::unexpected("cannot create " + path.parent_path().string() + ": " +
                               ec.message());

    auto temporary = path;
    temporary += ".tmp." + std::to_string(::getpid());
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out)
            return std::unexpected("cannot write " + temporary.string());
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
        if (!out) {
            std::filesystem::remove(temporary, ec);
            return std::unexpected("cannot write " + temporary.string());
        }
    }
    std::filesystem::rename(temporary, path, ec);
    if (ec) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        return std::unexpected("cannot replace " + path.string() + ": " + ec.message());
    }
    return {};
}

std::expected<std::optional<std::string>, std::string> read(const std::filesystem::path &path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec))
        return std::optional<std::string>{};
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return std::unexpected("cannot read " + path.string());
    std::ostringstream text;
    text << in.rdbuf();
    return std::optional<std::string>{text.str()};
}

void setAside(const std::filesystem::path &path) {
    auto bad = path;
    bad += ".bad";
    std::error_code ec;
    std::filesystem::rename(path, bad, ec);
}

std::optional<long> lockPid(std::string_view lock) {
    const auto end = lock.find('\n');
    const auto line = lock.substr(0, end);
    long pid = 0;
    const auto *last = line.data() + line.size();
    const auto [ptr, err] = std::from_chars(line.data(), last, pid);
    if (err != std::errc{} || ptr != last || pid <= 0)
        return std::nullopt;
    return pid;
}

bool instanceRunning(const std::filesystem::path &runtimeDir, std::string_view signature,
                     std::string_view command) {
    if (runtimeDir.empty() || signature.empty() || signature.find('/') != std::string_view::npos)
        return false;
    const auto lock = read(runtimeDir / "hypr" / std::string(signature) / "hyprland.lock");
    if (!lock || !*lock)
        return false;
    const auto pid = lockPid(**lock);
    if (!pid)
        return false;
    const auto comm = read(std::filesystem::path("/proc") / std::to_string(*pid) / "comm");
    if (!comm || !*comm)
        return false;
    std::string_view name = **comm;
    if (!name.empty() && name.back() == '\n')
        name.remove_suffix(1);
    return name == command;
}

eOwnership ownership(std::string_view fileInstance, std::string_view instance,
                     const std::function<bool(std::string_view)> &running) {
    if (!fileInstance.empty() && fileInstance == instance)
        return eOwnership::Reload;
    if (!fileInstance.empty() && running && running(fileInstance))
        return eOwnership::Other;
    return eOwnership::Restart;
}

} // namespace VDM::Session
