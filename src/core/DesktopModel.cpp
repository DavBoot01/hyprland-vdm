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
    m_runtimeProperties.clear();
    setCount(m_count == 0 ? m_config.minDesktops() : m_count);

    if (m_fromProfile) {
        setSlots(m_specs);
        return;
    }
    std::vector<std::string> connectors;
    for (const auto &slot : m_slots)
        connectors.push_back(slot.connector);
    setOutputs(std::move(connectors));
}

void CDesktopModel::setCount(int count) {
    m_count = std::clamp(count, m_config.minDesktops(), std::max(m_config.maxDesktops(), 1));
    std::erase_if(m_runtimeNames, [&](const auto &entry) { return entry.first > m_count; });
    std::erase_if(m_runtimeProperties, [&](const auto &entry) { return entry.first > m_count; });
    // A group whose desktop no longer exists moves to the last one.
    for (auto &[group, desktop] : m_active)
        desktop = std::clamp(desktop, 1, m_count);
    // A previous desktop removed (spare, a lower max) is forgotten.
    std::erase_if(m_previous, [&](const auto &entry) {
        return entry.second > m_count || entry.second == activeDesktop(entry.first);
    });
}

int CDesktopModel::startingCount(const std::vector<Scheme::WorkspaceId> &inUse) const {
    int highest = m_config.minDesktops();
    for (const auto id : inUse)
        if (const auto location = locateReserved(id))
            highest = std::max(highest, location->desktop);
    return std::min(highest, m_config.maxDesktops());
}

Result<std::string> CDesktopModel::checkCreate(const std::optional<std::string> &name) const {
    if (m_count >= m_config.maxDesktops())
        return fail(eErrorCode::NotApplicable,
                    std::format("there are already {} desktops, the most allowed", m_count));
    const auto taken = [&](const std::string &candidate) {
        for (int d = 1; d <= m_count; ++d)
            if (desktopName(d) == candidate)
                return d;
        return 0;
    };
    const int next = m_count + 1;
    if (name) {
        if (name->empty())
            return fail(eErrorCode::BadArgument, "the name must not be empty");
        if (const int other = taken(*name))
            return fail(eErrorCode::BadArgument,
                        std::format("desktop {} is already called '{}'", other, *name));
        return *name;
    }
    if (static_cast<size_t>(next) <= m_config.names.size()) {
        const auto &configured = m_config.names[static_cast<size_t>(next - 1)];
        if (!taken(configured))
            return configured;
    }
    return std::to_string(next);
}

void CDesktopModel::create(const std::optional<std::string> &name) {
    const auto chosen = checkCreate(name);
    if (!chosen)
        return;
    const int next = m_count + 1;
    m_count = next;
    const bool configured = !name && static_cast<size_t>(next) <= m_config.names.size() &&
                            m_config.names[static_cast<size_t>(next - 1)] == *chosen;
    if (configured)
        m_runtimeNames.erase(next);
    else if (!name && *chosen == std::to_string(next))
        m_runtimeNames[next] = "";
    else
        m_runtimeNames[next] = *chosen;
}

Result<SDestroyPlan> CDesktopModel::planDestroy(int desktop) const {
    if (desktop < 1 || desktop > m_count)
        return fail(eErrorCode::NotFound,
                    std::format("no desktop {} (there are {})", desktop, m_count));
    if (m_count <= m_config.minDesktops())
        return fail(eErrorCode::NotApplicable,
                    std::format("there are only {} desktops, the fewest allowed", m_count));
    SDestroyPlan plan;
    plan.desktop = desktop;
    for (const auto *slot : managedSlots()) {
        if (slot->isStatic)
            continue;
        if (desktop > 1)
            plan.moves.push_back({workspaceId(desktop, *slot), workspaceId(desktop - 1, *slot)});
        for (int d = desktop + 1; d <= m_count; ++d)
            plan.moves.push_back({workspaceId(d, *slot), workspaceId(d - 1, *slot)});
        plan.released.push_back(workspaceId(m_count, *slot));
    }
    for (const auto &[group, active] : m_active) {
        const int after = renumbered(active, desktop);
        if (after != active)
            plan.groups.push_back({group, active, after});
    }
    return plan;
}

void CDesktopModel::destroy(const SDestroyPlan &plan) {
    // Names follow their windows: explicit names (runtime or configured) shift down,
    // desktops named by their number keep being named by their (new) number.
    std::vector<std::optional<std::string>> explicitNames;
    for (int d = 1; d <= m_count; ++d) {
        if (const auto it = m_runtimeNames.find(d); it != m_runtimeNames.end())
            explicitNames.push_back(it->second.empty() ? std::nullopt
                                                       : std::optional<std::string>(it->second));
        else if (static_cast<size_t>(d) <= m_config.names.size())
            explicitNames.push_back(m_config.names[static_cast<size_t>(d - 1)]);
        else
            explicitNames.push_back(std::nullopt);
    }
    explicitNames.erase(explicitNames.begin() + (plan.desktop - 1));
    // Properties follow their windows too: what desktop d + 1 had of its own (configured and
    // runtime, not the defaults) becomes desktop d's, hiding what is configured for d.
    std::vector<SDesktopProperties> explicitProperties;
    for (int d = 1; d <= m_count; ++d) {
        const auto *runtime = m_runtimeProperties.contains(d) ? &m_runtimeProperties.at(d) : nullptr;
        const auto configured = m_config.desktops.find(d);
        explicitProperties.push_back(resolveProperties(
            {}, configured != m_config.desktops.end() ? &configured->second : nullptr, runtime));
    }
    explicitProperties.erase(explicitProperties.begin() + (plan.desktop - 1));
    --m_count;
    for (int d = plan.desktop; d <= m_count; ++d)
        m_runtimeNames[d] = explicitNames[static_cast<size_t>(d - 1)].value_or("");
    std::erase_if(m_runtimeNames, [&](const auto &entry) { return entry.first > m_count; });
    for (int d = plan.desktop; d <= m_count; ++d)
        m_runtimeProperties[d] = {explicitProperties[static_cast<size_t>(d - 1)], true};
    std::erase_if(m_runtimeProperties, [&](const auto &entry) { return entry.first > m_count; });
    for (auto &[group, active] : m_active)
        active = renumbered(active, plan.desktop);
    // The previous desktop follows its windows; one that became the active desktop is gone.
    for (auto &[group, previous] : m_previous)
        previous = renumbered(previous, plan.desktop);
    std::erase_if(m_previous, [&](const auto &entry) {
        return entry.second > m_count || entry.second == activeDesktop(entry.first);
    });
}

namespace {

/** @brief Empty desktops at the end. */
int trailingEmpty(const std::vector<bool> &empty) {
    int e = 0;
    for (auto it = empty.rbegin(); it != empty.rend() && *it; ++it)
        ++e;
    return e;
}

} // namespace

SSpareDecision CDesktopModel::evaluateSpare(const std::vector<bool> &empty,
                                            const std::set<int> &shown) const {
    if (!m_config.dynamic || static_cast<int>(empty.size()) != m_count)
        return {};
    const int spare = m_config.dynamic->spare;
    const int e = trailingEmpty(empty);
    if (e < spare)
        return {.add = std::max(0, std::min(spare - e, m_config.maxDesktops() - m_count))};
    int remove = 0;
    for (int d = m_count; e - remove > spare && d > m_config.minDesktops(); --d) {
        if (shown.contains(d))
            break;
        ++remove;
    }
    return {.remove = remove};
}

bool CDesktopModel::spareWouldUndo(int desktop, const std::vector<bool> &empty) const {
    if (!m_config.dynamic || static_cast<int>(empty.size()) != m_count)
        return false;
    const int e = trailingEmpty(empty);
    return desktop > m_count - e && e <= m_config.dynamic->spare;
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
        return it->second.empty() ? std::to_string(desktop) : it->second;
    if (desktop >= 1 && static_cast<size_t>(desktop) <= m_config.names.size())
        return m_config.names[static_cast<size_t>(desktop - 1)];
    return std::to_string(desktop);
}

Result<void> CDesktopModel::rename(int desktop, std::string name) {
    if (desktop < 1 || desktop > m_count)
        return fail(eErrorCode::NotFound,
                    std::format("no desktop {} (there are {})", desktop, m_count));
    if (name.empty())
        return fail(eErrorCode::BadArgument, "the name must not be empty");
    for (int other = 1; other <= m_count; ++other)
        if (other != desktop && desktopName(other) == name)
            return fail(eErrorCode::BadArgument,
                        std::format("desktop {} is already called '{}'", other, name));
    m_runtimeNames[desktop] = std::move(name);
    return {};
}

SDesktopProperties CDesktopModel::properties(int desktop) const {
    if (desktop < 1 || desktop > m_count)
        return m_config.properties;
    const auto configured = m_config.desktops.find(desktop);
    const auto runtime = m_runtimeProperties.find(desktop);
    return resolveProperties(m_config.properties,
                             configured != m_config.desktops.end() ? &configured->second : nullptr,
                             runtime != m_runtimeProperties.end() ? &runtime->second : nullptr);
}

Result<void> CDesktopModel::setProperties(int desktop, const SDesktopProperties &properties) {
    if (desktop < 1 || desktop > m_count)
        return fail(eErrorCode::NotFound,
                    std::format("no desktop {} (there are {})", desktop, m_count));
    if (const auto errors = validate(properties); !errors.empty())
        return fail(eErrorCode::BadArgument, errors.front());
    m_runtimeProperties[desktop].properties.overlay(properties);
    return {};
}

Result<void> CDesktopModel::resetProperties(int desktop, const std::vector<std::string> &fields) {
    if (desktop < 1 || desktop > m_count)
        return fail(eErrorCode::NotFound,
                    std::format("no desktop {} (there are {})", desktop, m_count));
    for (const auto &field : fields)
        if (!std::ranges::contains(SDesktopProperties::fieldNames(), field))
            return fail(eErrorCode::BadArgument, std::format("no property '{}'", field));
    const auto it = m_runtimeProperties.find(desktop);
    if (it == m_runtimeProperties.end())
        return {};
    if (fields.empty())
        it->second.properties = {};
    else
        it->second.properties.reset(fields);
    // A desktop renumbered keeps hiding what is configured for its new number.
    if (it->second.properties.empty() && !it->second.replacesConfigured)
        m_runtimeProperties.erase(it);
    return {};
}

void CDesktopModel::restoreRuntimeProperties(const std::map<int, SRuntimeProperties> &properties) {
    for (const auto &[desktop, runtime] : properties)
        if (desktop >= 1 && desktop <= m_count && validate(runtime.properties).empty())
            m_runtimeProperties[desktop] = runtime;
}

CDesktopModel::SSlotWallpaper CDesktopModel::wallpaperOf(const SSlot &slot) const {
    if (slot.isStatic)
        return {std::nullopt, m_config.properties.wallpaper};
    const int desktop = activeDesktop(slot.group);
    return {desktop, properties(desktop).wallpaper};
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
    const int last = slot.isStatic ? 1 : m_count;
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
        ranges.push_back({lane,
                          Scheme::workspaceIdFor(1, static_cast<size_t>(lane), m_config.stride),
                          Scheme::workspaceIdFor(m_config.maxDesktops(), static_cast<size_t>(lane),
                                                 m_config.stride)});
    return ranges;
}

std::optional<SWorkspaceLocation> CDesktopModel::locate(Scheme::WorkspaceId workspace) const {
    const auto location = locateReserved(workspace);
    if (!location || location->desktop > m_count)
        return std::nullopt;
    return location;
}

std::optional<SWorkspaceLocation>
CDesktopModel::locateReserved(Scheme::WorkspaceId workspace) const {
    if (workspace < 1)
        return std::nullopt;
    const auto lane = workspace / m_config.stride;
    const auto desktop = workspace % m_config.stride;
    const bool reserved =
        lane < m_config.maxSlots ||
        std::ranges::find(m_outputLanes, static_cast<int>(lane)) != m_outputLanes.end();
    if (!reserved || desktop < 1 || desktop > m_config.maxDesktops())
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
    if (desktop < 1 || desktop > m_count)
        return;
    if (const auto it = m_active.find(group); it != m_active.end()) {
        if (it->second == desktop)
            return;
        m_previous.insert_or_assign(std::string(group), it->second);
        it->second = desktop;
        return;
    }
    m_active.emplace(std::string(group), desktop);
}

void CDesktopModel::restoreRuntimeNames(const std::map<int, std::string> &names) {
    for (const auto &[desktop, name] : names) {
        if (desktop < 1 || desktop > m_count)
            continue;
        if (!name.empty()) {
            bool taken = false;
            for (int other = 1; other <= m_count; ++other)
                if (other != desktop && desktopName(other) == name)
                    taken = true;
            if (taken)
                continue;
        }
        m_runtimeNames[desktop] = name;
    }
}

void CDesktopModel::setPreviousDesktop(std::string_view group, std::optional<int> desktop) {
    if (!desktop || *desktop < 1 || *desktop > m_count || *desktop == activeDesktop(group)) {
        if (const auto it = m_previous.find(group); it != m_previous.end())
            m_previous.erase(it);
        return;
    }
    m_previous.insert_or_assign(std::string(group), *desktop);
}

std::optional<int> CDesktopModel::previousDesktop(std::string_view group) const {
    const auto it = m_previous.find(group);
    if (it == m_previous.end())
        return std::nullopt;
    return it->second;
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

Result<int> CDesktopModel::targetDesktop(std::string_view group, const SDesktopTarget &target,
                                         bool backAndForth) const {
    const int count = m_count;
    const int active = activeDesktop(group);
    switch (target.kind) {
    case SDesktopTarget::eKind::Number:
        if (target.number < 1 || target.number > count)
            return fail(eErrorCode::NotFound,
                        std::format("no desktop {} (there are {})", target.number, count));
        if (backAndForth && m_config.backAndForth && target.number == active)
            return previousDesktop(group).value_or(active);
        return target.number;
    case SDesktopTarget::eKind::Last:
        return previousDesktop(group).value_or(active);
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
