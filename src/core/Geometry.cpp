#include "core/Geometry.hpp"

#include <algorithm>
#include <cctype>

namespace VDM {

SRect carryToOutput(const SRect &window, const SRect &from, const SRect &to) {
    if (from.w <= 0 || from.h <= 0)
        return placeOnOutput(window, to, window.x - from.x, window.y - from.y);
    const double sx = to.w / from.w, sy = to.h / from.h;
    return {to.x + (window.x - from.x) * sx, to.y + (window.y - from.y) * sy, window.w * sx,
            window.h * sy};
}

SRect placeOnOutput(const SRect &window, const SRect &output, double x, double y) {
    // Keep the window inside; a window larger than the output sticks to its top-left corner.
    x = std::clamp(x, 0.0, std::max(0.0, output.w - window.w));
    y = std::clamp(y, 0.0, std::max(0.0, output.h - window.h));
    return {output.x + x, output.y + y, window.w, window.h};
}

std::optional<std::string> normalizeAddress(std::string_view address) {
    if (address.starts_with("0x") || address.starts_with("0X"))
        address.remove_prefix(2);
    while (address.size() > 1 && address.front() == '0')
        address.remove_prefix(1);
    if (address.empty() || address.size() > 16)
        return std::nullopt;
    std::string out = "0x";
    for (char c : address) {
        if (!std::isxdigit(static_cast<unsigned char>(c)))
            return std::nullopt;
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

} // namespace VDM
