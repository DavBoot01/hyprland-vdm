#pragma once

#include <hyprland/src/plugins/PluginAPI.hpp>

#include <string>
#include <vector>

namespace VDM::Commands {

using OutputFormat = IPC::Socket1::eOutputFormat;

inline constexpr const char *CMD_VDCTL = "vdctl";
inline constexpr const char *CMD_VDSTATUS = "vdstatus";
inline constexpr const char *CMD_VDWINDOWS = "vdwindows";
inline constexpr const char *CMD_VDPROFILE = "vdprofile";
inline constexpr const char *CMD_VDRULES = "vdrules";
inline constexpr const char *CMD_VDINFO = "vdinfo";
inline constexpr const char *CMD_VDMINFO = "vdminfo";
inline constexpr const char *CMD_VDLIST = "vdlist";
inline constexpr const char *CMD_VDLAYOUT = "vdlayout";
inline constexpr const char *CMD_PRINTMONITORINFO = "printmonitorinfo";

std::string handleDbgPluginInfo(OutputFormat format, const std::string &args);
std::string handleVirtualDesktopList(OutputFormat format, const std::string &args);
std::string handleVirtualDesktopLayout(OutputFormat format, const std::string &args);
std::string handleVirtualDesktopInfo(OutputFormat format, const std::string &args);
std::string handleMonitorInfo(OutputFormat format, const std::string &args);
std::string handleVdctl(OutputFormat format, const std::string &args);
std::string handleVdstatus(OutputFormat format, const std::string &args);
std::string handleVdwindows(OutputFormat format, const std::string &args);
std::string handleVdprofile(OutputFormat format, const std::string &args);
std::string handleVdrules(OutputFormat format, const std::string &args);

/**
 * Register all hyprctl commands for the VDM plugin
 * @param handle Plugin handle from PLUGIN_INIT
 */
void registerAll(HANDLE handle);

/**
 * Unregister all hyprctl commands for the VDM plugin
 * @param handle Plugin handle from PLUGIN_INIT
 */
void unregisterAll(HANDLE handle);

} // namespace VDM::Commands
