#pragma once

/**
 * @file WorkspaceScheme.hpp
 * @brief Pure mapping between (desktop, monitor slot) and Hyprland workspace ids.
 *
 * No Hyprland headers here: this is unit-tested on its own.
 */

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace VDM::Scheme {

using WorkspaceId = int64_t;

/** @brief Desktop count used when none is configured. */
inline constexpr int DEFAULT_DESKTOP_COUNT = 5;

/** @brief Stride used when none is configured. */
inline constexpr int DEFAULT_STRIDE = 100;

/**
 * @brief Smallest stride that keeps ids of adjacent slots apart.
 *
 * With a stride not larger than the desktop count, ids of adjacent slots overlap:
 * e.g. stride 1 with 2 slots maps slot 0/desktop 2 and slot 1/desktop 1 both to 2.
 */
constexpr int minStride(int desktopCount) {
    return std::max(0, desktopCount) + 1;
}

/**
 * @brief Stride actually used for a requested value.
 *
 * Values that are not positive, or too small for @p desktopCount, are raised to
 * minStride(desktopCount).
 */
constexpr int effectiveStride(int desktopCount, int requested) {
    return std::max(minStride(desktopCount), std::max(1, requested));
}

/** @brief Desktop count actually used: non-positive values select the default. */
constexpr int effectiveDesktopCount(int requested) {
    return requested > 0 ? requested : DEFAULT_DESKTOP_COUNT;
}

/** @brief Workspace id of @p desktop (1-based) on slot @p slot (0-based). */
constexpr WorkspaceId workspaceIdFor(int desktop, size_t slot, int stride) {
    return static_cast<WorkspaceId>(desktop) +
           static_cast<WorkspaceId>(slot) * static_cast<WorkspaceId>(stride);
}

/**
 * @brief Desktop shown by @p workspace on slot @p slot.
 * @return The 1-based desktop, or nullopt if the workspace is not managed for that slot.
 */
constexpr std::optional<int> desktopForWorkspace(WorkspaceId workspace, size_t slot, int stride,
                                                 int desktopCount) {
    const WorkspaceId desktop = workspace - static_cast<WorkspaceId>(slot) * stride;
    if (desktop < 1 || desktop > desktopCount)
        return std::nullopt;
    return static_cast<int>(desktop);
}

/**
 * @brief Orders monitors into slots: slot i is the i-th element after sorting.
 *
 * The fallback order is by connector name. @p T needs a `name` member.
 */
template <typename T>
void sortIntoSlots(std::vector<T> &monitors) {
    std::sort(monitors.begin(), monitors.end(),
              [](const T &a, const T &b) { return a.name < b.name; });
}

} // namespace VDM::Scheme
