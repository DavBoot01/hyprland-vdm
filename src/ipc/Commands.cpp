#include "ipc/Commands.hpp"

#include "core/Commands.hpp"
#include "globals.hpp"
#include "hypr/HyprlandUtils.hpp"
#include "ipc/Events.hpp"
#include "ipc/Queries.hpp"
#include "manager/VirtualDesktopManager.hpp"

#include <nlohmann/json.hpp>
#include <sstream>

#include "log/LoggerFacade.hpp"

#include <array>
#include <charconv>
#include <format>
#include <hyprutils/string/VarList.hpp>
#include <string>

using namespace Hyprutils::String;

namespace VDM::Commands {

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
    if (arg && *arg == "capture") {
        // The profile name is the rest of the line: names may contain spaces.
        const auto at = args.find("capture");
        std::string name = args.substr(at + std::string_view("capture").size());
        const auto first = name.find_first_not_of(" \t");
        name = first == std::string::npos ? "" : name.substr(first, name.find_last_not_of(" \t") - first + 1);
        if (name.empty())
            return formatError(format == OutputFormat::FORMAT_JSON,
                               {eErrorCode::BadArgument, "capture: usage capture <profile name>"});
        const auto captured = CVirtualDesktopManager::getInstance().captureLayout(name);
        if (format != OutputFormat::FORMAT_JSON)
            return captured.text();
        return nlohmann::json{{"lines", captured.lines}, {"warnings", captured.warnings}}.dump();
    }
    if (arg)
        return formatError(format == OutputFormat::FORMAT_JSON,
                           {eErrorCode::BadArgument,
                            std::format("unknown argument '{}' (identify or capture?)", *arg)});
    const auto profile = Queries::profile();
    return format == OutputFormat::FORMAT_JSON ? profile.dump() : Queries::profileText(profile);
}

std::string handleVdrules(OutputFormat format, const std::string &args) {
    (void)args;
    const auto rules = Queries::rules();
    return format == OutputFormat::FORMAT_JSON ? rules.dump() : Queries::rulesText(rules);
}

std::string handleVdsession(OutputFormat format, const std::string &args) {
    (void)args;
    const auto session = Queries::session();
    return format == OutputFormat::FORMAT_JSON ? session.dump() : Queries::sessionText(session);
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
    // create answers with the new desktop's number: the last one.
    const auto created =
        !*queued && std::holds_alternative<SCreateCommand>(*command)
            ? std::optional<int>(CVirtualDesktopManager::getInstance().getVirtualDesktopCount())
            : std::nullopt;
    return formatOk(json, Events::currentSeq(), *queued, created);
}

namespace {

using Handler = std::string (*)(OutputFormat, const std::string &);

struct SCommandDef {
    const char *name;
    IPC::Socket1::eCommandMatch match;
    Handler handler;
};

constexpr std::array<SCommandDef, 6> COMMAND_DEFS = {{
    {CMD_VDRULES, IPC::Socket1::COMMAND_MATCH_EXACT, &handleVdrules},
    {CMD_VDSESSION, IPC::Socket1::COMMAND_MATCH_EXACT, &handleVdsession},
    {CMD_VDPROFILE, IPC::Socket1::COMMAND_MATCH_PREFIX, &handleVdprofile},
    {CMD_VDCTL, IPC::Socket1::COMMAND_MATCH_PREFIX, &handleVdctl},
    {CMD_VDSTATUS, IPC::Socket1::COMMAND_MATCH_EXACT, &handleVdstatus},
    {CMD_VDWINDOWS, IPC::Socket1::COMMAND_MATCH_PREFIX, &handleVdwindows},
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