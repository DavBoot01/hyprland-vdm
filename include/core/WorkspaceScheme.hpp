#pragma once

/**
 * @file WorkspaceScheme.hpp
 * @brief Arithmetic of managed workspace ids: id = lane × stride + desktop.
 *
 * No Hyprland headers here: this is unit-tested on its own. CDesktopModel builds on it.
 */

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace VDM::Scheme {

using WorkspaceId = int64_t;

/** @brief Desktop count used when none is configured. */
inline constexpr int DEFAULT_DESKTOP_COUNT = 5;

/** @brief Stride used when none is configured. */
inline constexpr int DEFAULT_STRIDE = 100;

/** @brief Workspace id of @p desktop (1-based) on lane @p lane (0-based). */
constexpr WorkspaceId workspaceIdFor(int desktop, size_t lane, int stride) {
    return static_cast<WorkspaceId>(desktop) +
           static_cast<WorkspaceId>(lane) * static_cast<WorkspaceId>(stride);
}

/**
 * @brief The id of a workspace selector that names exactly one numbered workspace ("3").
 *
 * Selectors such as "r[1-10]", "name:mail" or "m[DP-1]", and anything not a plain positive
 * number, give nullopt.
 */
inline std::optional<WorkspaceId> singleWorkspaceId(std::string_view selector) {
    WorkspaceId id = 0;
    const auto [end, ec] = std::from_chars(selector.data(), selector.data() + selector.size(), id);
    if (ec != std::errc() || end != selector.data() + selector.size() || id < 1)
        return std::nullopt;
    return id;
}

} // namespace VDM::Scheme
