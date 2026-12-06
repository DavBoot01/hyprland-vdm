#include "core/Scratchpads.hpp"

#include "core/DesktopModel.hpp"

#include <charconv>
#include <format>

namespace VDM {

std::optional<std::string> checkScratchpadName(std::string_view name) {
    if (name.empty())
        return "a scratchpad name is empty";
    if (name.size() > MAX_SCRATCHPAD_NAME)
        return std::format("scratchpad name '{}' is longer than {} characters", name,
                           MAX_SCRATCHPAD_NAME);
    for (const char c : name) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return std::format("scratchpad name '{}' has '{}': only a-z, 0-9, '_' and '-'", name,
                               c);
    }
    return std::nullopt;
}

std::string scratchpadWorkspace(const SScratchpadRef &ref) {
    return std::format("special:{}{}-{}", SCRATCHPAD_PREFIX, ref.desktop, ref.name);
}

std::optional<SScratchpadRef> parseScratchpadWorkspace(std::string_view workspace) {
    if (workspace.starts_with("special:"))
        workspace.remove_prefix(8);
    if (!workspace.starts_with(SCRATCHPAD_PREFIX))
        return std::nullopt;
    workspace.remove_prefix(SCRATCHPAD_PREFIX.size());
    const auto dash = workspace.find('-');
    if (dash == std::string_view::npos || dash == 0)
        return std::nullopt;
    int desktop = 0;
    const auto digits = workspace.substr(0, dash);
    const auto [end, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), desktop);
    if (ec != std::errc{} || end != digits.data() + digits.size() || desktop < 1 ||
        digits.front() == '0')
        return std::nullopt;
    const auto name = workspace.substr(dash + 1);
    if (checkScratchpadName(name))
        return std::nullopt;
    return SScratchpadRef{desktop, std::string(name)};
}

eScratchpadToggle planToggle(const std::optional<std::string> &openOn, std::string_view focused,
                             bool hasWindows, bool hasExec) {
    if (openOn)
        return *openOn == focused ? eScratchpadToggle::Close : eScratchpadToggle::MoveHere;
    return !hasWindows && hasExec ? eScratchpadToggle::OpenAndExec : eScratchpadToggle::Open;
}

std::vector<std::string> closedBySwitch(const std::map<std::string, SScratchpadRef> &open,
                                        const std::set<std::string> &groupConnectors, int left) {
    std::vector<std::string> closed;
    for (const auto &[connector, ref] : open) {
        if (ref.desktop == left && groupConnectors.contains(connector))
            closed.push_back(connector);
    }
    return closed;
}

std::vector<SScratchpadMove> renumberScratchpads(const std::set<SScratchpadRef> &withWindows,
                                                 int destroyed, int count) {
    std::set<std::string> names;
    for (const auto &ref : withWindows)
        names.insert(ref.name);
    std::vector<SScratchpadMove> moves;
    for (const auto &name : names) {
        for (int d = std::max(destroyed, 2); d <= count; ++d) {
            const SScratchpadRef from{d, name};
            if (withWindows.contains(from))
                moves.push_back({from, {CDesktopModel::renumbered(d, destroyed), name}});
        }
    }
    return moves;
}

std::map<std::string, SScratchpadRef>
renumberOpenScratchpads(const std::map<std::string, SScratchpadRef> &open, int destroyed) {
    // A special workspace is open on one output at most: where two merge, the one that kept its
    // number stays open, the other closes.
    std::map<std::string, SScratchpadRef> after;
    std::set<SScratchpadRef> taken;
    for (const bool kept : {true, false}) {
        for (const auto &[connector, ref] : open) {
            const SScratchpadRef next{CDesktopModel::renumbered(ref.desktop, destroyed), ref.name};
            if ((next.desktop == ref.desktop) != kept || taken.contains(next))
                continue;
            after[connector] = next;
            taken.insert(next);
        }
    }
    return after;
}

} // namespace VDM
