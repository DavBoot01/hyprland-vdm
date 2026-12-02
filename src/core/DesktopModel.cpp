#include "core/DesktopModel.hpp"

#include <algorithm>
#include <cctype>
#include <format>

namespace VDM {

namespace {

bool isDigit(char c) {
    return std::isdigit(static_cast<unsigned char>(c)) != 0;
}

void replaceAll(std::string &text, std::string_view from, std::string_view to) {
    for (size_t pos = text.find(from); pos != std::string::npos;
         pos = text.find(from, pos + to.size()))
        text.replace(pos, from.size(), to);
}

} // namespace

bool naturalLess(std::string_view a, std::string_view b) {
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (isDigit(a[i]) && isDigit(b[j])) {
            // Compare the digit runs by value: skip leading zeros, then length, then digits.
            size_t ei = i, ej = j;
            while (ei < a.size() && isDigit(a[ei]))
                ++ei;
            while (ej < b.size() && isDigit(b[ej]))
                ++ej;
            auto na = a.substr(i, ei - i), nb = b.substr(j, ej - j);
            na.remove_prefix(std::min(na.find_first_not_of('0'), na.size()));
            nb.remove_prefix(std::min(nb.find_first_not_of('0'), nb.size()));
            if (na.size() != nb.size())
                return na.size() < nb.size();
            if (na != nb)
                return na < nb;
            i = ei;
            j = ej;
            continue;
        }
        if (a[i] != b[j])
            return a[i] < b[j];
        ++i;
        ++j;
    }
    return a.size() - i < b.size() - j;
}

void CDesktopModel::configure(const SDesktopsConfig &config) {
    m_config = config;
    m_runtimeNames.clear();
    // A group whose desktop no longer exists moves to the last one.
    for (auto &[group, desktop] : m_active)
        desktop = std::clamp(desktop, 1, m_config.count);

    if (m_fromProfile) {
        setSlots(m_specs);
        return;
    }
    std::vector<std::string> connectors;
    for (const auto &slot : m_slots)
        connectors.push_back(slot.connector);
    setOutputs(std::move(connectors));
}

void CDesktopModel::setOutputs(std::vector<std::string> connectors) {
    m_fromProfile = false;
    m_specs.clear();
    std::ranges::sort(connectors, naturalLess);
    m_slots.clear();
    for (size_t i = 0; i < connectors.size(); ++i) {
        SSlot slot;
        slot.index = i;
        slot.connector = std::move(connectors[i]);
        slot.managed = i < static_cast<size_t>(m_config.maxSlots);
        if (slot.managed) {
            slot.lane = static_cast<int>(i);
            slot.group = std::string(MAIN_GROUP);
        }
        slot.target = std::to_string(i);
        m_slots.push_back(std::move(slot));
    }
}

void CDesktopModel::setSlots(const std::vector<SSlotSpec> &specs) {
    m_fromProfile = true;
    m_specs = specs;
    m_slots.clear();
    int slotLanes = 0;
    for (size_t i = 0; i < specs.size(); ++i) {
        const auto &spec = specs[i];
        SSlot slot;
        slot.index = i;
        slot.connector = spec.connector;
        slot.isStatic = spec.isStatic;
        if (spec.outputLane) {
            slot.binding = eBinding::Output;
            slot.lane = *spec.outputLane;
            slot.managed = true;
            slot.target = spec.declaration.value_or(spec.connector);
        } else {
            slot.lane = slotLanes++;
            slot.managed = slot.lane < m_config.maxSlots;
            slot.target = std::to_string(slot.lane);
        }
        if (slot.managed && !slot.isStatic)
            slot.group = spec.group;
        m_slots.push_back(std::move(slot));
    }
}

std::string CDesktopModel::desktopName(int desktop) const {
    if (const auto it = m_runtimeNames.find(desktop); it != m_runtimeNames.end())
        return it->second;
    if (desktop >= 1 && static_cast<size_t>(desktop) <= m_config.names.size())
        return m_config.names[static_cast<size_t>(desktop - 1)];
    return std::to_string(desktop);
}

Result<void> CDesktopModel::rename(int desktop, std::string name) {
    if (desktop < 1 || desktop > m_config.count)
        return fail(eErrorCode::NotFound,
                    std::format("no desktop {} (there are {})", desktop, m_config.count));
    if (name.empty())
        return fail(eErrorCode::BadArgument, "the name must not be empty");
    for (int other = 1; other <= m_config.count; ++other)
        if (other != desktop && desktopName(other) == name)
            return fail(eErrorCode::BadArgument,
                        std::format("desktop {} is already called '{}'", other, name));
    m_runtimeNames[desktop] = std::move(name);
    return {};
}

std::vector<const SSlot *> CDesktopModel::managedSlots() const {
    std::vector<const SSlot *> out;
    for (const auto &slot : m_slots)
        if (slot.managed)
            out.push_back(&slot);
    return out;
}

const SSlot *CDesktopModel::slotForLane(int lane) const {
    const auto it = std::ranges::find_if(
        m_slots, [&](const SSlot &slot) { return slot.managed && slot.lane == lane; });
    return it == m_slots.end() ? nullptr : &*it;
}

const SSlot *CDesktopModel::slotForConnector(std::string_view connector) const {
    const auto it = std::ranges::find(m_slots, connector, &SSlot::connector);
    return it == m_slots.end() ? nullptr : &*it;
}

Scheme::WorkspaceId CDesktopModel::workspaceId(int desktop, const SSlot &slot) const {
    return Scheme::workspaceIdFor(slot.isStatic ? 1 : desktop, static_cast<size_t>(slot.lane),
                                  m_config.stride);
}

std::string CDesktopModel::workspaceName(int desktop, const SSlot &slot) const {
    std::string name = m_config.nameTemplate;
    replaceAll(name, "{name}", desktopName(desktop));
    replaceAll(name, "{index}", std::to_string(desktop));
    replaceAll(name, "{target}", slot.target);
    return name;
}

std::vector<Scheme::WorkspaceId> CDesktopModel::workspacesOf(const SSlot &slot) const {
    if (!slot.managed)
        return {};
    std::vector<Scheme::WorkspaceId> ids;
    const int last = slot.isStatic ? 1 : m_config.count;
    for (int desktop = 1; desktop <= last; ++desktop)
        ids.push_back(workspaceId(desktop, slot));
    return ids;
}

std::vector<SLaneRange> CDesktopModel::reservedRanges() const {
    std::vector<int> lanes;
    for (int lane = 0; lane < m_config.maxSlots; ++lane)
        lanes.push_back(lane);
    for (const int lane : m_outputLanes)
        if (std::ranges::find(lanes, lane) == lanes.end())
            lanes.push_back(lane);
    std::vector<SLaneRange> ranges;
    for (const int lane : lanes)
        ranges.push_back(
            {lane, Scheme::workspaceIdFor(1, static_cast<size_t>(lane), m_config.stride),
             Scheme::workspaceIdFor(m_config.count, static_cast<size_t>(lane), m_config.stride)});
    return ranges;
}

std::optional<SWorkspaceLocation> CDesktopModel::locate(Scheme::WorkspaceId workspace) const {
    if (workspace < 1)
        return std::nullopt;
    const auto lane = workspace / m_config.stride;
    const auto desktop = workspace % m_config.stride;
    const bool reserved =
        lane < m_config.maxSlots ||
        std::ranges::find(m_outputLanes, static_cast<int>(lane)) != m_outputLanes.end();
    if (!reserved || desktop < 1 || desktop > m_config.count)
        return std::nullopt;
    return SWorkspaceLocation{static_cast<int>(desktop), static_cast<int>(lane)};
}

std::vector<std::string> CDesktopModel::groups() const {
    std::vector<std::string> out;
    for (const auto &slot : m_slots)
        if (!slot.group.empty() && std::ranges::find(out, slot.group) == out.end())
            out.push_back(slot.group);
    return out;
}

int CDesktopModel::activeDesktop(std::string_view group) const {
    const auto it = m_active.find(group);
    return it == m_active.end() ? 1 : it->second;
}

void CDesktopModel::setActiveDesktop(std::string_view group, int desktop) {
    if (desktop < 1 || desktop > m_config.count)
        return;
    m_active.insert_or_assign(std::string(group), desktop);
}

} // namespace VDM

namespace VDM {

Result<std::string>
CDesktopModel::targetGroup(const std::optional<std::string> &group,
                           const std::optional<std::string> &output,
                           const std::optional<std::string> &focusedOutput) const {
    if (group) {
        const auto known = groups();
        if (std::ranges::find(known, *group) == known.end())
            return fail(eErrorCode::NotFound, std::format("no group named '{}'", *group));
        return *group;
    }
    if (output) {
        const auto *slot = slotForConnector(*output);
        if (!slot)
            return fail(eErrorCode::NotFound, std::format("no output named '{}'", *output));
        if (!slot->managed || slot->group.empty())
            return fail(eErrorCode::NotApplicable,
                        std::format("output '{}' does not switch desktops", *output));
        return slot->group;
    }
    if (focusedOutput) {
        if (const auto *slot = slotForConnector(*focusedOutput);
            slot && slot->managed && !slot->group.empty())
            return slot->group;
    }
    return std::string(MAIN_GROUP);
}

Result<int> CDesktopModel::targetDesktop(std::string_view group,
                                         const SDesktopTarget &target) const {
    const int count = m_config.count;
    const int active = activeDesktop(group);
    switch (target.kind) {
    case SDesktopTarget::eKind::Number:
        if (target.number < 1 || target.number > count)
            return fail(eErrorCode::NotFound,
                        std::format("no desktop {} (there are {})", target.number, count));
        return target.number;
    case SDesktopTarget::eKind::Next:
        if (active < count)
            return active + 1;
        return m_config.wrap ? 1 : count;
    case SDesktopTarget::eKind::Prev:
        if (active > 1)
            return active - 1;
        return m_config.wrap ? count : 1;
    }
    return active;
}

std::vector<const SSlot *> CDesktopModel::slotsOfGroup(std::string_view group) const {
    std::vector<const SSlot *> out;
    for (const auto &slot : m_slots)
        if (slot.managed && slot.group == group)
            out.push_back(&slot);
    return out;
}

} // namespace VDM
