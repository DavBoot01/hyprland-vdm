#pragma once

/**
 * @file Session.hpp
 * @brief The plugin's runtime state kept across restarts (docs/design.md, Sessions). Pure.
 *
 * The session is written to `$XDG_STATE_HOME/hyprland-vdm/session.json` and read back when the
 * plugin loads. This file holds the model, its JSON form, the file's location and atomic write,
 * and the rule that decides whether an instance may use a file written by another one.
 */

#include "core/DesktopProperties.hpp"
#include "core/Geometry.hpp"
#include "core/Homes.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace VDM {

/** @brief Where a window was at the last write, taken once by a window that opens after a
 *         restart. */
struct SPlace {
    std::string appClass;           ///< Initial class.
    std::string initialTitle;       ///< Initial title.
    int desktop = 1;                ///< Desktop it was on (1 for a static slot).
    std::string identity;           ///< Display it was on (see displayIdentity).
    bool isStatic = false;          ///< Its slot was static.
    std::optional<SRect> floating;  ///< Floating windows: position relative to the output, size.
    int fullscreen = 0;             ///< 0 none, 1 maximized, 2 fullscreen.
    int focus = 0;                  ///< Position in the focus history (0 = most recent).
    std::optional<std::string> scratchpad; ///< Its scratchpad on the desktop (v0.10), if in one.
    bool sticky = false;            ///< On every desktop of its display (v0.11).

    bool operator==(const SPlace &) const = default;
};

/** @brief A group's desktops. */
struct SSessionGroup {
    std::string name;
    int active = 1;
    std::optional<int> previous;

    bool operator==(const SSessionGroup &) const = default;
};

/** @brief Everything a session holds. */
struct SSession {
    std::string instance;                       ///< Hyprland instance signature that wrote it.
    std::int64_t savedAt = 0;                   ///< Unix time of the write, milliseconds.
    std::string plugin;                         ///< Plugin version that wrote it.
    int count = 0;                              ///< Number of desktops (0: unknown).
    std::map<int, std::string> names;           ///< Runtime names by desktop ("" = its number).
    std::map<int, SRuntimeProperties> properties; ///< Runtime properties by desktop (v0.9).
    std::vector<SSessionGroup> groups;
    std::optional<std::string> forcedProfile;
    std::optional<bool> lidClosed;              ///< Lid override: closed or open; none = auto.
    std::map<std::string, SHome> homes;         ///< By window address.
    std::vector<std::string> sticky;            ///< Sticky window addresses (v0.11).
    std::vector<SPlace> places;                 ///< Windows open at the write.
    std::vector<SPlace> pending;                ///< Places of earlier sessions not taken yet.

    bool operator==(const SSession &) const = default;
};

namespace Session {

/** @brief The desktops a session gives back (see planDesktops). */
struct SDesktopsRestore {
    int count = 0;
    std::map<int, std::string> names;
    std::map<int, SRuntimeProperties> properties;
    std::vector<SSessionGroup> groups;

    bool operator==(const SDesktopsRestore &) const = default;
};

/** @brief Format version written; files with a higher one are not read. */
inline constexpr int FORMAT = 1;

/**
 * @brief What the desktops become, adjusted to the configuration: a variable number keeps
 *        the larger of @p starting (desktops with windows at load) and the saved one, within
 *        the bounds; a fixed number is the configuration's. Names of desktops that exist;
 *        groups that exist (@p groups) and whose active desktop exists, their previous desktop
 *        if it exists and differs from the active one.
 */
SDesktopsRestore planDesktops(const SSession &session, int starting, int minCount, int maxCount,
                              bool variable, const std::vector<std::string> &groups);

/** @brief The session as JSON text. */
std::string toJson(const SSession &session);

/**
 * @brief Reads a session. Missing fields take their defaults; unknown fields are ignored.
 *        Errors: not JSON, not an object, a newer format, a field of the wrong type.
 */
std::expected<SSession, std::string> fromJson(std::string_view text);

/**
 * @brief The session file: `$XDG_STATE_HOME/hyprland-vdm/session.json`, else
 *        `$HOME/.local/state/hyprland-vdm/session.json`; empty when neither is set.
 */
std::filesystem::path defaultPath(const char *xdgStateHome, const char *home);

/** @brief Writes @p content to a temporary file next to @p path and renames it over @p path,
 *         creating the directory. */
std::expected<void, std::string> writeAtomic(const std::filesystem::path &path,
                                             std::string_view content);

/** @brief The whole file, or an error (nullopt when it does not exist). */
std::expected<std::optional<std::string>, std::string> read(const std::filesystem::path &path);

/** @brief Renames a file that cannot be used to `<path>.bad`. */
void setAside(const std::filesystem::path &path);

/** @brief The process id on the first line of a `hyprland.lock`. */
std::optional<long> lockPid(std::string_view lock);

/**
 * @brief Whether the Hyprland instance @p signature is running: its lock under
 *        `<runtimeDir>/hypr/<signature>/` names a process whose command is @p command.
 *        Directories of instances that are gone stay behind, hence the process check.
 */
bool instanceRunning(const std::filesystem::path &runtimeDir, std::string_view signature,
                     std::string_view command = "Hyprland");

/** @brief Whether an instance may use a session file. */
enum class eOwnership {
    Restart, ///< Written by an instance that is gone: restore as after a restart.
    Reload,  ///< Written by this instance: the plugin was loaded again.
    Other,   ///< Written by another instance that is still running: leave it alone.
};

/**
 * @param fileInstance The signature in the file.
 * @param instance This instance's signature.
 * @param running Whether the instance with a given signature is still running.
 */
eOwnership ownership(std::string_view fileInstance, std::string_view instance,
                     const std::function<bool(std::string_view)> &running);

} // namespace Session

} // namespace VDM
