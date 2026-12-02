#include "ipc/Commands.hpp"

#include "core/Commands.hpp"
#include "globals.hpp"
#include "hypr/HyprlandUtils.hpp"
#include "ipc/Events.hpp"
#include "ipc/Queries.hpp"
#include "manager/VirtualDesktopManager.hpp"

#include <nlohmann/json.hpp>
#include <sstream>
using json = nlohmann::json;

// #include "core/JsonUtils.hpp"
#include "log/LoggerFacade.hpp"

#include <array>
#include <charconv>
#include <format>
#include <hyprutils/string/VarList.hpp>
#include <string>

using namespace Hyprutils::String;

namespace VDM::Commands {

std::string handleDbgPluginInfo(OutputFormat format, const std::string &args) {
    (void)args;
    if (format == OutputFormat::FORMAT_JSON) {
        nlohmann::json j;
        j["status"] = "ok";
        j["plugin"] = PLUGIN_NAME;
        j["version"] = PLUGIN_VERSION;
        j["author"] = PLUGIN_AUTHOR;
        return j.dump(4);
    }
    std::stringstream ss;
    ss << PLUGIN_NAME << " v" << PLUGIN_VERSION << " by " << PLUGIN_AUTHOR << "\n";
    return ss.str();
}

std::string handleVirtualDesktopList(OutputFormat format, const std::string &args) {
    (void)args;

    auto &mgr = VDM::CVirtualDesktopManager::getInstance();

    if (format == OutputFormat::FORMAT_JSON) {
        nlohmann::json j;
        j["status"] = "ok";
        j["vdeskCount"] = mgr.getVirtualDesktopCount();
        j["layout"] = nlohmann::json::parse(mgr.getLayout().toStringDetailed(true));
        return j.dump(4);
    }

    return mgr.toString(true) + "\n";
}

std::string handleVirtualDesktopInfo(OutputFormat format, const std::string &args) {
    auto &mgr = VDM::CVirtualDesktopManager::getInstance();
    const int vdeskCount = mgr.getVirtualDesktopCount();

    CVarList vars(args, 0, 's');
    int vId = -1;
    if (vars.size() > 1) {
        try {
            vId = std::stoi(vars[1]);
        } catch (const std::exception &) {
            // Not a number, vId remains -1
        }
    }

    if (vId < 1 || vId > vdeskCount) {
        if (format == OutputFormat::FORMAT_JSON) {
            nlohmann::json j;
            j["status"] = "error";
            std::stringstream ss;
            ss << "Invalid or missing virtual desktop id: " << vId;
            j["message"] = ss.str();
            return j.dump(4);
        }
        std::stringstream ss;
        ss << "Error: Invalid or missing virtual desktop id: " << vId << "\n";
        return ss.str();
    }

    const auto *vd = mgr.getLayout().getVirtualDesktopById(vId);
    if (!vd) {
        if (format == OutputFormat::FORMAT_JSON) {
            nlohmann::json j;
            j["status"] = "error";
            j["message"] = "Virtual desktop not found";
            return j.dump(4);
        }
        return std::string("Error: Virtual desktop not found\n");
    }

    const std::string state = vd->toStringDetailed(format == OutputFormat::FORMAT_JSON, true);
    if (format == OutputFormat::FORMAT_JSON) {
        nlohmann::json j;
        j["status"] = "ok";
        j["vdeskId"] = vId;
        j["desktop"] = nlohmann::json::parse(state);
        return j.dump(4);
    }

    return state + "\n";
}

std::string handleVirtualDesktopLayout(OutputFormat format, const std::string &args) {
    auto &mgr = VDM::CVirtualDesktopManager::getInstance();
    const bool wantJson = format == OutputFormat::FORMAT_JSON;

    CVarList vars(args, 0, 's');
    bool all = false;
    for (const auto &v : vars) {
        if (v == "a" || v == "all") {
            all = true;
        }
    }

    const std::string layout =
        all ? mgr.getLayout().toStringDetailed(wantJson) : mgr.getLayout().toString(wantJson);

    if (format == OutputFormat::FORMAT_JSON) {
        nlohmann::json j;
        j["status"] = "ok";
        j["detailed"] = all;
        j["layout"] = nlohmann::json::parse(layout);
        return j.dump(4);
    }

    return layout + "\n";
}

std::string handleMonitorInfo(OutputFormat format, const std::string &args) {
    CVarList vars(args, 0, 's');
    std::string monitorId = "0";
    if (vars.size() > 1)
        monitorId = std::string(vars[1]);

    auto &hypr = CHyprlandUtils::get();
    if (!hypr.isInitialized()) {
        if (format == OutputFormat::FORMAT_JSON) {
            nlohmann::json j;
            j["status"] = "error";
            j["message"] = "Hyprland utils not initialized";
            return j.dump(4);
        }
        return "Error: Hyprland utils not initialized\n";
    }

    auto monitorOpt = hypr.getMonitorInfo(monitorId);
    if (!monitorOpt) {
        if (format == OutputFormat::FORMAT_JSON) {
            nlohmann::json j;
            j["status"] = "error";
            std::stringstream ss;
            ss << "Monitor " << monitorId << " not found";
            j["message"] = ss.str();
            return j.dump(4);
        }
        std::stringstream ss;
        ss << "Monitor " << monitorId << " not found\n";
        return ss.str();
    }

    auto monitor = *monitorOpt;
    if (format == OutputFormat::FORMAT_JSON) {
        nlohmann::json j;
        j["status"] = "ok";
        j["id"] = monitor.id;
        j["name"] = monitor.name;
        j["description"] = monitor.description;
        j["width"] = monitor.width;
        j["height"] = monitor.height;
        j["refreshRate"] = monitor.refreshRate;
        j["x"] = monitor.x;
        j["y"] = monitor.y;
        j["activeWorkspaceID"] = monitor.activeWorkspaceID;
        j["activeWorkspaceName"] = monitor.activeWorkspaceName;
        j["workspaces"] = monitor.workspaces;
        return j.dump(4);
    } else {
        std::stringstream ss;
        ss << "Monitor ID: " << monitor.id << "\n";
        ss << "Name: " << monitor.name << "\n";
        ss << "Description: " << monitor.description << "\n";
        ss << "Resolution: " << monitor.width << "x" << monitor.height << "\n";
        ss << "Refresh Rate: " << monitor.refreshRate << " Hz\n";
        ss << "Position: (" << monitor.x << ", " << monitor.y << ")\n";
        ss << "Active Workspace ID: " << monitor.activeWorkspaceID << "\n";
        ss << "Active Workspace Name: " << monitor.activeWorkspaceName << "\n";
        ss << "Workspaces: ";
        for (size_t i = 0; i < monitor.workspaces.size(); ++i) {
            ss << monitor.workspaces[i];
            if (i < monitor.workspaces.size() - 1)
                ss << ", ";
        }
        ss << "\n";
        return ss.str();
    }
}

namespace {

/** @brief Argument after the command name, if any ("vdwindows 2" → "2"). */
std::optional<std::string> firstArgument(const std::string &args) {
    CVarList vars(args, 0, 's');
    if (vars.size() < 2 || vars[1].empty())
        return std::nullopt;
    return std::string(vars[1]);
}

} // namespace

std::string handleVdstatus(OutputFormat format, const std::string &args) {
    (void)args;
    const auto status = Queries::status();
    return format == OutputFormat::FORMAT_JSON ? status.dump() : Queries::statusText(status);
}

std::string handleVdwindows(OutputFormat format, const std::string &args) {
    const bool json = format == OutputFormat::FORMAT_JSON;
    std::optional<int> desktop;
    if (const auto arg = firstArgument(args)) {
        int value = 0;
        const auto [end, ec] = std::from_chars(arg->data(), arg->data() + arg->size(), value);
        if (ec != std::errc() || end != arg->data() + arg->size())
            return formatError(
                json, {eErrorCode::BadArgument, std::format("'{}' is not a desktop number", *arg)});
        desktop = value;
    }
    const auto result = Queries::windows(desktop);
    if (!result)
        return formatError(json, result.error());
    return json ? result->dump() : Queries::windowsText(*result);
}

std::string handleVdprofile(OutputFormat format, const std::string &args) {
    const auto arg = firstArgument(args);
    if (arg && *arg == "identify") {
        const auto lines = Queries::identify();
        if (format != OutputFormat::FORMAT_JSON)
            return lines;
        auto list = nlohmann::json::array();
        std::istringstream in(lines);
        for (std::string line; std::getline(in, line);)
            list.push_back(line);
        return nlohmann::json{{"lines", list}}.dump();
    }
    if (arg)
        return formatError(
            format == OutputFormat::FORMAT_JSON,
            {eErrorCode::BadArgument, std::format("unknown argument '{}' (identify?)", *arg)});
    const auto profile = Queries::profile();
    return format == OutputFormat::FORMAT_JSON ? profile.dump() : Queries::profileText(profile);
}

std::string handleVdrules(OutputFormat format, const std::string &args) {
    (void)args;
    const auto rules = Queries::rules();
    return format == OutputFormat::FORMAT_JSON ? rules.dump() : Queries::rulesText(rules);
}

std::string handleVdctl(OutputFormat format, const std::string &args) {
    const bool json = format == OutputFormat::FORMAT_JSON;
    std::string_view rest = args;
    if (rest.starts_with(CMD_VDCTL))
        rest.remove_prefix(std::string_view(CMD_VDCTL).size());

    const auto command = parseVdctl(rest);
    if (!command)
        return formatError(json, command.error());
    const auto queued = CVirtualDesktopManager::getInstance().submit(*command);
    if (!queued)
        return formatError(json, queued.error());
    return formatOk(json, Events::currentSeq(), *queued);
}

namespace {

/** @brief Text answers of the old commands end with a pointer to their replacement. */
std::string deprecated(OutputFormat format, std::string answer, std::string_view replacement) {
    if (format != OutputFormat::FORMAT_JSON)
        answer += std::format("(deprecated: this command will be removed after v0.1, use {})\n",
                              replacement);
    return answer;
}

std::string deprecatedPluginInfo(OutputFormat f, const std::string &a) {
    return deprecated(f, handleDbgPluginInfo(f, a), "hyprctl plugin list");
}
std::string deprecatedList(OutputFormat f, const std::string &a) {
    return deprecated(f, handleVirtualDesktopList(f, a), "vdstatus");
}
std::string deprecatedLayout(OutputFormat f, const std::string &a) {
    return deprecated(f, handleVirtualDesktopLayout(f, a), "vdstatus");
}
std::string deprecatedInfo(OutputFormat f, const std::string &a) {
    return deprecated(f, handleVirtualDesktopInfo(f, a), "vdwindows");
}
std::string deprecatedMonitorInfo(OutputFormat f, const std::string &a) {
    return deprecated(f, handleMonitorInfo(f, a), "vdstatus or hyprctl monitors");
}

using Handler = std::string (*)(OutputFormat, const std::string &);

struct SCommandDef {
    const char *name;
    IPC::Socket1::eCommandMatch match;
    Handler handler;
};

constexpr std::array<SCommandDef, 10> COMMAND_DEFS = {{
    {CMD_VDRULES, IPC::Socket1::COMMAND_MATCH_EXACT, &handleVdrules},
    {CMD_VDPROFILE, IPC::Socket1::COMMAND_MATCH_PREFIX, &handleVdprofile},
    {CMD_VDCTL, IPC::Socket1::COMMAND_MATCH_PREFIX, &handleVdctl},
    {CMD_VDSTATUS, IPC::Socket1::COMMAND_MATCH_EXACT, &handleVdstatus},
    {CMD_VDWINDOWS, IPC::Socket1::COMMAND_MATCH_PREFIX, &handleVdwindows},
    {CMD_VDMINFO, IPC::Socket1::COMMAND_MATCH_EXACT, &deprecatedPluginInfo},
    {CMD_VDLIST, IPC::Socket1::COMMAND_MATCH_EXACT, &deprecatedList},
    {CMD_VDLAYOUT, IPC::Socket1::COMMAND_MATCH_PREFIX, &deprecatedLayout},
    {CMD_VDINFO, IPC::Socket1::COMMAND_MATCH_PREFIX, &deprecatedInfo},
    {CMD_PRINTMONITORINFO, IPC::Socket1::COMMAND_MATCH_PREFIX, &deprecatedMonitorInfo},
}};

// Handles returned by Hyprland, required to unregister the commands on unload.
std::vector<SP<IPC::Socket1::SCommand>> g_registeredCommands;

// Handlers run inside the compositor process: an escaping exception would take
// Hyprland down, so every handler is fenced here.
IPC::Socket1::SResponse safeInvoke(Handler handler, const IPC::Socket1::SRequest &request) {
    try {
        return IPC::Socket1::SResponse{handler(request.format, request.command)};
    } catch (const std::exception &e) {
        AppLog::logError(std::format("hyprctl handler threw: {}", e.what()));
        return IPC::Socket1::SResponse{
            formatError(request.format == OutputFormat::FORMAT_JSON,
                        {eErrorCode::Internal, std::format("internal error: {}", e.what())})};
    } catch (...) {
        AppLog::logError("hyprctl handler threw an unknown exception");
        return IPC::Socket1::SResponse{formatError(request.format == OutputFormat::FORMAT_JSON,
                                                   {eErrorCode::Internal, "internal error"})};
    }
}

} // namespace

void registerAll(HANDLE handle) {
    for (const auto &def : COMMAND_DEFS) {
        IPC::Socket1::SCommand cmd{
            .name = def.name,
            .match = def.match,
            .handler =
                [h = def.handler](const IPC::Socket1::SRequest &r) { return safeInvoke(h, r); },
        };

        auto ptr = HyprlandAPI::registerHyprCtlCommand(handle, std::move(cmd));
        if (!ptr) {
            CHyprlandUtils::get().notify(
                CHyprlandUtils::NotificationLevel::Error,
                std::format("Failed to register hyprctl command: {}", def.name), 5000);
            continue;
        }
        g_registeredCommands.push_back(std::move(ptr));
    }
}

void unregisterAll(HANDLE handle) {
    for (auto &cmd : g_registeredCommands)
        HyprlandAPI::unregisterHyprCtlCommand(handle, cmd);
    g_registeredCommands.clear();
}

} // namespace VDM::Commands