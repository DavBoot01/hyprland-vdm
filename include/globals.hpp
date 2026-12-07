#pragma once

#include <hyprland/src/plugins/PluginAPI.hpp>

#include <format>

// Plugin metadata
inline HANDLE PHANDLE = nullptr;

namespace VDM {
constexpr const char *PLUGIN_NAME = "hyprland-vdm";
constexpr const char *PLUGIN_DESCRIPTION = "Virtual Desktop Manager for Hyprland";
constexpr const char *PLUGIN_AUTHOR = "Davide Cardillo";
constexpr const char *PLUGIN_VERSION = "0.11.1";
} // namespace VDM
