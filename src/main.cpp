#include "config/LuaApi.hpp"
#include "globals.hpp"
#include "hypr/HyprlandUtils.hpp"
#include "ipc/Commands.hpp"
#include "log/LoggerFacade.hpp"
#include "manager/VirtualDesktopManager.hpp"

#include <hyprland/src/plugins/PluginAPI.hpp>

#include <stdexcept>
#include <string>

// Plugin initialization

APICALL EXPORT std::string PLUGIN_API_VERSION() {
    return HYPRLAND_API_VERSION;
}

APICALL EXPORT PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE handle) {
    PHANDLE = handle;

    // The plugin links against Hyprland's internal C++ ABI: running against a
    // different build than the headers it was compiled with is undefined behavior.
    // Throwing here makes Hyprland refuse the load cleanly.
    const std::string serverHash = __hyprland_api_get_hash();
    const std::string clientHash = __hyprland_api_get_client_hash();
    if (serverHash != clientHash) {
        HyprlandAPI::addNotification(handle,
                                     "[VDM] Built for a different Hyprland version than the one "
                                     "running. Rebuild the plugin.",
                                     CHyprColor(0.8, 0.2, 0.2, 1.0), 10000);
        throw std::runtime_error("[VDM] Hyprland version mismatch");
    }

    // Initialize Hyprland façade (generic utilities + notifications)
    auto &hypr = VDM::CHyprlandUtils::get();
    hypr.initialize(handle);
    hypr.setNotificationPrefix("[VDM]");
    hypr.setNotificationColors(CHyprColor(0.2, 0.8, 0.2, 1.0), CHyprColor(0.8, 0.5, 0.2, 1.0),
                               CHyprColor(0.8, 0.2, 0.2, 1.0));

    AppLog::initLogging(false,                   // toStdout
                        false,                   // colored
                        "/tmp/hyprland-vdm.log", // filePath
                        "VDM"                    // tag
    );
    AppLog::setMinLevel(AppLog::LogLevel::Trace);

    VDM::Commands::registerAll(handle);
    VDM::Lua::registerFunctions();

    // Initialize the plugin orchestrator (layout + actions)
    VDM::CVirtualDesktopManager::getInstance().initialize();
    hypr.notify(VDM::CHyprlandUtils::NotificationLevel::Info, "Plugin loaded");
    return {VDM::PLUGIN_NAME, VDM::PLUGIN_DESCRIPTION, VDM::PLUGIN_AUTHOR, VDM::PLUGIN_VERSION};
}

APICALL EXPORT void PLUGIN_EXIT() {
    VDM::Commands::unregisterAll(PHANDLE);

    VDM::CVirtualDesktopManager::getInstance().shutdown();

    auto &hypr = VDM::CHyprlandUtils::get();
    hypr.notify(VDM::CHyprlandUtils::NotificationLevel::Error, "Plugin unloaded");
    hypr.initialize(nullptr);
    PHANDLE = nullptr;
}
