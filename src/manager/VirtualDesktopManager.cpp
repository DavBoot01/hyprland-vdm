#include "manager/VirtualDesktopManager.hpp"
#include "manager/ApplyingGuard.hpp"

#include "config/LuaApi.hpp"
#include "core/WorkspaceScheme.hpp"
#include "globals.hpp"
#include "ipc/Events.hpp"
#include "ipc/Notices.hpp"
#include "ipc/Queries.hpp"
#include "log/LoggerFacade.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <utility>

namespace VDM {

CVirtualDesktopManager &CVirtualDesktopManager::getInstance() {
    static CVirtualDesktopManager s_instance;
    return s_instance;
}

void CVirtualDesktopManager::initialize() {
    m_hypr = &CHyprlandUtils::get();
    m_initialized = m_hypr->isInitialized();
    Events::reset();
    Notices::reset();
    // Every change the session holds is announced by an event: write the session after it.
    m_lastWallpapers = nullptr;
    Events::setObserver([this](std::string_view topic) {
        if (topic != "unloading" && topic != "notice" && topic != "ready" &&
            topic != "wallpapers")
            scheduleSessionWrite();
        // Every change of what an output shows is announced by an event: the wallpapers
        // follow it.
        if (topic != "unloading" && topic != "notice" && topic != "wallpapers")
            postWallpapersIfChanged();
    });
    (void)m_hypr->addLuaEvent("vdm.desktop.changed", {true, false});
    (void)m_hypr->addLuaEvent("vdm.profile.applied", {true, true});
    (void)m_hypr->addLuaEvent("vdm.lid.changed", std::vector{CHyprlandUtils::eLuaArg::Bool});
    // The lid: ACPI for the state at load (libinput reports changes only), then the device.
    m_lidDevice = CHyprlandUtils::readLidState();
    m_lidDeviceSource = "acpi";
    m_lidOverride.reset();
    m_lidReported = m_lidDevice.value_or(false);
    m_lidWatcher = m_hypr->onLidSwitch([this](bool closed) {
        m_lidDevice = closed;
        m_lidDeviceSource = "device";
        AppLog::logInfo(std::format("lid switch: {}", closed ? "closed" : "open"));
        onLidChanged();
    });
    m_windowsTimer = m_hypr->makeTimer([this] {
        auto ids = nlohmann::json::array();
        for (const auto id : std::exchange(m_touchedWorkspaces, {}))
            ids.push_back(id);
        Events::post("windows", {{"workspaces", ids}});
        if (!inTransition())
            evaluateSpare();
    });
    m_shrinkTimer = m_hypr->makeTimer([this] {
        if (!inTransition())
            evaluateSpare(/*shrinkNow=*/true);
    });
    m_debounceTimer = m_hypr->makeTimer([this] {
        AppLog::logInfo("outputs settled: selecting a profile");
        applySelection();
        syncFromHyprland();
        showGroups();
        checkOutputOverrides();
        flushQueue();
    });
    m_swipeListeners = m_hypr->onSwipe({
        .begin =
            [this](unsigned fingers) {
                // Eligible: it starts on an output with a non-static managed slot.
                const auto focused = m_hypr->getFocusedMonitorName();
                const auto *slot = focused ? m_model.slotForConnector(*focused) : nullptr;
                const bool eligible = isReady() && slot && slot->managed && !slot->group.empty();
                m_swipeGroup = eligible ? slot->group : std::string();
                return m_swipe.begin(fingers, eligible);
            },
        .update =
            [this](double dx, double dy) {
                const auto answer = m_swipe.update(dx, dy);
                if (answer.giveBack) {
                    std::vector<std::pair<double, double>> held;
                    for (const auto &d : m_swipe.held())
                        held.emplace_back(d.dx, d.dy);
                    m_hypr->replaySwipe(m_swipe.fingers(), held);
                }
                return answer.cancel;
            },
        .end =
            [this](bool cancelled) {
                const auto answer = m_swipe.end(cancelled);
                if (answer.step) {
                    const auto target =
                        *answer.step > 0 ? SDesktopTarget::next() : SDesktopTarget::prev();
                    if (auto result = submit(SSwitchCommand{target, m_swipeGroup, std::nullopt});
                        !result)
                        AppLog::logWarn(std::format("swipe: {}", result.error().message));
                }
                return answer.cancel;
            },
    });

    // Outputs moved by someone else (kanshi re-applying its configuration): check later.
    m_overrideTimer = m_hypr->makeTimer([this] { checkOutputOverrides(); });
    m_layoutListener = m_hypr->onOutputLayoutChanged([this] {
        if (m_selection && !m_hypr->isTimerArmed(m_overrideTimer))
            m_hypr->armTimer(m_overrideTimer, 300);
    });
    m_plugListeners = m_hypr->onOutputsPlugged(
        [this](const std::string &connector) { onOutputConnected(connector); },
        [this](const std::string &) {
            endLayoutEditing(true);
            // Before the first setup, outputs coming and going are Hyprland starting, not a
            // change: a forced profile restored from the session stays.
            if (!m_model.slots().empty())
                m_forcedProfile.reset();
            restartDebounce();
        });
    m_lastOpenScratchpads = openScratchpads();
    m_specialListener = m_hypr->onSpecialWorkspaceChanged(
        [this](const std::string &) { onSpecialWorkspaceChanged(); });
    m_focusListener = m_hypr->onFocusedOutputChanged([this](const std::string &connector) {
        // Rules without a target follow the focused output, where new windows open. Hyprland
        // announces the new output before it records it: use the one given here.
        if (std::ranges::any_of(m_appRules, [](const auto &r) {
                return r.rule.target.kind == SAppTarget::eKind::Focused;
            }))
            refreshAppRules(false, connector);
    });
    m_windowOpenListener =
        m_hypr->onWindowOpened([this](const std::string &address) { onWindowOpened(address); });
    // A window moved elsewhere by anyone but the plugin, or closed, forgets its home.
    m_windowMovedListener = m_hypr->onWindowMoved(
        [this](const std::string &address, std::optional<Scheme::WorkspaceId> to) {
            if (m_applying || m_homes.empty())
                return;
            const auto location = to ? m_model.locate(*to) : std::nullopt;
            m_homes.moved(address, location ? std::optional<int>(location->lane) : std::nullopt);
        });
    m_windowClosedListener = m_hypr->onWindowClosed([this](const std::string &address) {
        m_homes.forget(address);
        forgetSticky(address);
    });
    m_windowListeners = m_hypr->onWindowsChanged(
        [this](std::vector<Scheme::WorkspaceId> ids) { onWindowsChanged(ids); });

    // Hyprland clears every workspace rule on reload: declarations and rules are rebuilt
    // from the new parse.
    m_configPreReloadListener = m_hypr->onConfigPreReload([this] {
        Lua::resetDeclarations();
        m_reportedRuleConflicts.clear();
    });
    m_configReloadListener = m_hypr->onConfigReloaded([this] { applyConfig(); });
    m_monitorListeners = m_hypr->onMonitorsChanged([this] { scheduleSync(); });
    m_workspaceActiveListener =
        m_hypr->onWorkspaceActivated([this](Scheme::WorkspaceId id, const std::string &monitor) {
            onWorkspaceActivated(id, monitor);
        });

    // Hyprland reloads the configuration after loading any plugin (and right away when the
    // plugin comes from hl.plugin.load): the workspaces are set up on that reload.
    AppLog::logInfo("initialize: waiting for the configuration reload");
}

void CVirtualDesktopManager::applyConfig() {
    const auto &declarations = Lua::declarations();
    const bool firstSetup = !m_configApplied;
    const auto desktopsBefore = desktopList();
    m_hypr->refreshLuaEvents();

    if (declarations.hasErrors && m_configApplied) {
        AppLog::logWarn("configuration has errors: keeping the previous desktop settings");
    } else {
        m_defaults = declarations.defaults.value_or(SDefaultsConfig{});
        Notices::configure(m_defaults.notifyVia);
        if (!m_defaults.restore)
            m_homes.clear();
        m_outputDecls = declarations.outputs;
        m_profileDecls = declarations.profiles;
        m_appRuleDecls = declarations.appRules;
        m_scratchpads = declarations.scratchpads;
        const auto next = declarations.desktops.value_or(SDesktopsConfig{});
        if (!m_configApplied || next != m_model.config()) {
            AppLog::logInfo(std::format("desktops: {}..{}, stride {}, max_slots {}",
                                        next.minDesktops(), next.maxDesktops(), next.stride,
                                        next.maxSlots));
            // The number of desktops is kept, within the new bounds.
            const int kept = std::clamp(m_model.count(), next.minDesktops(), next.maxDesktops());
            if (m_configApplied && kept < m_model.count() && next.stride == m_model.config().stride)
                releaseRemovedDesktops(kept);
            std::map<std::string, int> before;
            for (const auto &group : m_model.groups())
                before[group] = m_model.activeDesktop(group);
            m_model.configure(next);
            // A group on a desktop that no longer exists moved to the last one: show it.
            for (const auto &[group, desktop] : before)
                if (m_model.activeDesktop(group) != desktop)
                    m_groupsToShow.push_back(group);
        }
        m_swipe.configure(m_model.config().swipe);
        m_configApplied = true;
    }
    // The session file is looked at with the first configuration without errors, so that a
    // broken configuration at startup cannot overwrite a good session.
    if (!declarations.hasErrors)
        checkSession();
    if (m_loadedSession)
        restoreSessionChoices();

    // Hyprland dropped every window rule before the parse: the sync installs them again.
    m_appRulesStale = true;
    // A reload ends the editing of the layout: the normal way after pasting a capture.
    endLayoutEditing(false);
    applySelection();
    syncFromHyprland();
    checkOutputOverrides();
    showGroups();
    if (!firstSetup && desktopList() != desktopsBefore)
        postDesktops("config", std::nullopt);
    Events::post("ready", {{"version", PLUGIN_VERSION}});
    scheduleSessionWrite();
}

void CVirtualDesktopManager::applySelection() {
    if (m_outputDecls.empty() && m_profileDecls.empty()) {
        // No monitor configuration: Hyprland's own (hl.monitor) stays in effect.
        if (m_selection)
            m_hypr->clearPluginMonitorRules();
        m_selection.reset();
        m_forcedProfile.reset();
        return;
    }
    if (auto selection = installSelection(m_outputDecls, m_profileDecls, m_defaults, true)) {
        // A forced profile that no longer applies (removed, or an output missing) is dropped.
        if (m_forcedProfile && !selection->forced)
            m_forcedProfile.reset();
        const bool changed = !m_selection || m_selection->profile != selection->profile ||
                             m_selection->kind != selection->kind ||
                             m_selection->forced != selection->forced ||
                             m_selection->lidOff != selection->lidOff ||
                             m_selection->slotConnectors() != selection->slotConnectors();
        if (changed) {
            const auto name = selection->profile.value_or("");
            const auto kind = std::string(matchKindName(selection->kind));
            Events::post("profile", {{"name", name},
                                     {"kind", kind},
                                     {"forced", selection->forced},
                                     {"editing", m_editingLayout}});
            m_hypr->emitLuaEvent("vdm.profile.applied", {name, kind});
            if (m_defaults.notify) {
                std::string unknown;
                for (const auto &plan : selection->outputs)
                    if (!plan.declaration)
                        unknown += (unknown.empty() ? "" : ", ") + plan.connector;
                auto message = selection->profile
                                   ? std::format("Profile {} ({})", name, kind)
                                   : std::string("No profile matches: displays extended");
                if (selection->lidOff)
                    message += ", lid closed";
                if (!unknown.empty())
                    message += std::format(". Unknown display {}: run 'hyprctl vdprofile identify'",
                                           unknown);
                Notices::notify(Notices::eLevel::Info, "profile_applied", message);
            }
        }
        AppLog::logInfo(std::format(
            "profile: {} ({}), slots {}", selection->profile.value_or("none"),
            matchKindName(selection->kind), nlohmann::json(selection->slotConnectors()).dump()));
        m_selection = std::move(selection);
    }
}

void CVirtualDesktopManager::checkOutputOverrides() {
    // While the displays are arranged by hand, outputs are elsewhere on purpose.
    if (!m_selection || m_editingLayout)
        return;
    // The plugin cannot read the output-management state (Hyprland does not export it), so it
    // compares where the outputs are with where its rules put them, once they are applied.
    for (const auto &plan : m_selection->outputs) {
        if (!plan.enabled || plan.mirrorOf)
            continue;
        const auto info = m_hypr->getMonitorInfo(plan.connector);
        if (info && (info->x != plan.position.x || info->y != plan.position.y))
            Notices::notify(Notices::eLevel::Warn, "output_management_override",
                            std::format("{} is at {},{} instead of {},{}: an output-management "
                                        "client (kanshi?) overrides the plugin's profile; stop "
                                        "that client",
                                        plan.connector, info->x, info->y, plan.position.x,
                                        plan.position.y));
    }
}

std::vector<CHyprlandUtils::MonitorRuleSpec>
CVirtualDesktopManager::rulesOf(const SSelection &selection) {
    std::vector<CHyprlandUtils::MonitorRuleSpec> rules;
    for (const auto &plan : selection.outputs)
        rules.push_back({.connector = plan.connector,
                         .disabled = !plan.enabled,
                         .mode = plan.mode,
                         .scale = plan.scale,
                         .transform = plan.transform,
                         .vrr = plan.vrr,
                         .x = plan.position.x,
                         .y = plan.position.y,
                         .mirrorOf = plan.mirrorOf});
    return rules;
}

std::vector<SConnectedOutput> CVirtualDesktopManager::connectedOutputs() const {
    std::vector<SConnectedOutput> connected;
    for (const auto &o : m_hypr->getConnectedOutputs())
        connected.push_back(
            {o.connector, o.make, o.model, o.serial, o.preferredWidth, o.preferredHeight});
    return connected;
}

std::vector<std::pair<std::string, bool>> CVirtualDesktopManager::getProfileChoices() const {
    const auto usable =
        applicableProfiles(connectedOutputs(), m_outputDecls, m_profileDecls, lidClosed());
    std::vector<std::pair<std::string, bool>> choices;
    for (const auto &p : m_profileDecls)
        choices.emplace_back(p.name, std::ranges::find(usable, p.name) != usable.end());
    return choices;
}

Result<void> CVirtualDesktopManager::useProfile(const std::string &name) {
    if (m_editingLayout)
        return fail(eErrorCode::NotApplicable,
                    "the displays are being arranged by hand: capture and reload, or run "
                    "'vdctl layout cancel' first");
    if (name == "auto") {
        m_forcedProfile.reset();
    } else {
        if (std::ranges::none_of(m_profileDecls, [&](const auto &p) { return p.name == name; }))
            return fail(eErrorCode::NotFound, std::format("no profile named '{}'", name));
        const auto preview = selectProfile(connectedOutputs(), m_outputDecls, m_profileDecls,
                                           m_defaults, name, lidClosed());
        if (!preview.forced)
            return fail(eErrorCode::NotApplicable,
                        std::format("profile '{}' needs outputs that are not connected", name));
        m_forcedProfile = name;
    }
    applySelection();
    syncFromHyprland();
    checkOutputOverrides();
    scheduleSessionWrite();
    return {};
}

void CVirtualDesktopManager::onOutputConnected(const std::string &connector) {
    endLayoutEditing(true);
    if (!m_model.slots().empty())
        m_forcedProfile.reset(); // a change of the connected displays ends the forcing
    restartDebounce();
    if (!m_configApplied || (m_outputDecls.empty() && m_profileDecls.empty()))
        return;
    // Inside Hyprland's newMon handler, before the output is configured: a rule for it now is
    // used by its first modeset. Only this output changes until the debounce ends.
    std::vector<SConnectedOutput> connected;
    for (const auto &o : m_hypr->getConnectedOutputs())
        connected.push_back(
            {o.connector, o.make, o.model, o.serial, o.preferredWidth, o.preferredHeight});
    const auto preview = selectProfile(connected, m_outputDecls, m_profileDecls, m_defaults,
                                       std::nullopt, lidClosed());
    const auto plan = std::ranges::find(preview.outputs, connector, &SOutputPlan::connector);
    if (plan == preview.outputs.end())
        return;
    auto rules =
        m_selection ? rulesOf(*m_selection) : std::vector<CHyprlandUtils::MonitorRuleSpec>{};
    std::erase_if(rules, [&](const auto &r) { return r.connector == connector; });
    SSelection single;
    single.outputs.push_back(*plan);
    rules.push_back(rulesOf(single).front());
    (void)m_hypr->setPluginMonitorRules(rules);
    AppLog::logInfo(
        std::format("{} connected: provisional rule, profile after the debounce", connector));
}

bool CVirtualDesktopManager::hasLidOutput() const {
    return std::ranges::any_of(m_outputDecls, &SOutputDecl::lid);
}

bool CVirtualDesktopManager::lidClosed() const {
    return m_lidOverride.value_or(m_lidDevice.value_or(false));
}

std::optional<CVirtualDesktopManager::SLidState> CVirtualDesktopManager::getLid() const {
    const auto decl = std::ranges::find_if(m_outputDecls, &SOutputDecl::lid);
    if (decl == m_outputDecls.end())
        return std::nullopt;
    return SLidState{decl->name, lidClosed(), m_lidOverride ? "manual" : m_lidDeviceSource};
}

void CVirtualDesktopManager::onLidChanged() {
    const bool closed = lidClosed();
    if (closed == m_lidReported)
        return;
    m_lidReported = closed;
    const auto lid = getLid();
    if (!lid)
        return; // without a lid output the lid changes nothing
    AppLog::logInfo(std::format("lid {} ({}): selecting a profile after the debounce",
                                closed ? "closed" : "open", lid->source));
    Events::post("lid", {{"closed", closed}, {"source", lid->source}});
    m_hypr->emitLuaEvent("vdm.lid.changed", {closed});
    // Like a change of the connected displays: the forcing ends, selection after the debounce.
    endLayoutEditing(true);
    m_forcedProfile.reset();
    restartDebounce();
}

Result<void> CVirtualDesktopManager::setLid(const std::string &state) {
    if (!hasLidOutput())
        return fail(eErrorCode::NotApplicable, "no output is declared with lid = true");
    if (state == "auto")
        m_lidOverride.reset();
    else if (state == "closed" || state == "open")
        m_lidOverride = state == "closed";
    else
        return fail(eErrorCode::BadArgument,
                    std::format("lid: '{}' is not closed, open or auto", state));
    onLidChanged();
    scheduleSessionWrite();
    return {};
}

Result<void> CVirtualDesktopManager::layoutAction(const std::string &action) {
    if (action == "edit") {
        if (!m_selection)
            return fail(eErrorCode::NotApplicable,
                        "no outputs or profiles declared: Hyprland's monitor configuration "
                        "applies, the plugin has nothing to suspend");
        if (m_editingLayout)
            return {};
        m_editingLayout = true;
        AppLog::logInfo("layout: arranged by hand, selection suspended");
        postProfileEvent();
        if (m_defaults.notify)
            Notices::notify(Notices::eLevel::Info, "layout_editing",
                            "Display layout: editing. Arrange the displays, then run 'hyprctl "
                            "vdprofile capture <name>'");
        return {};
    }
    if (action == "cancel") {
        if (!m_editingLayout)
            return fail(eErrorCode::NotApplicable,
                        "the displays are not being arranged (vdctl layout edit)");
        endLayoutEditing(false);
        applySelection();
        syncFromHyprland();
        showGroups();
        checkOutputOverrides();
        flushQueue();
        return {};
    }
    return fail(eErrorCode::BadArgument,
                std::format("layout: '{}' is not edit or cancel", action));
}

void CVirtualDesktopManager::endLayoutEditing(bool cancelled) {
    if (!m_editingLayout)
        return;
    m_editingLayout = false;
    AppLog::logInfo(std::format("layout: editing {}", cancelled ? "cancelled" : "ended"));
    if (cancelled)
        Notices::notify(Notices::eLevel::Info, "layout_edit_cancelled",
                        "Display layout: editing cancelled, the connected displays changed");
    postProfileEvent();
}

void CVirtualDesktopManager::postProfileEvent() {
    if (!m_selection)
        return;
    Events::post("profile", {{"name", m_selection->profile.value_or("")},
                             {"kind", std::string(matchKindName(m_selection->kind))},
                             {"forced", m_selection->forced},
                             {"editing", m_editingLayout}});
}

SCapture CVirtualDesktopManager::captureLayout(const std::string &name) const {
    SCaptureInput input{name, {}, m_outputDecls, m_profileDecls, lidClosed()};
    for (const auto &o : m_hypr->getConnectedOutputs()) {
        SCapturedOutput c;
        c.identity = {o.connector, o.make, o.model, o.serial, o.preferredWidth, o.preferredHeight};
        c.enabled = o.enabled;
        c.pixelWidth = o.pixelWidth;
        c.pixelHeight = o.pixelHeight;
        c.refresh = o.refresh;
        c.preferredRefresh = o.preferredRefresh;
        c.scale = o.scale;
        c.transform = o.transform;
        c.vrr = o.vrr;
        c.position = {o.x, o.y};
        c.mirrorOf = o.mirrorOf;
        input.outputs.push_back(std::move(c));
    }
    return capture(input);
}

void CVirtualDesktopManager::restartDebounce() {
    if (m_configApplied)
        m_hypr->armTimer(m_debounceTimer, m_defaults.debounceMs);
}

void CVirtualDesktopManager::onMonitorDeclarations() {
    if (!m_hypr)
        return;
    const auto &d = Lua::declarations();
    if (d.hasErrors || (d.outputs.empty() && d.profiles.empty()))
        return;
    (void)installSelection(d.outputs, d.profiles, d.defaults.value_or(SDefaultsConfig{}), false);
}

std::optional<SSelection>
CVirtualDesktopManager::installSelection(const std::vector<SOutputDecl> &outputs,
                                         const std::vector<SProfileDecl> &profiles,
                                         const SDefaultsConfig &defaults, bool report) {
    const auto connected = connectedOutputs();
    if (connected.empty())
        return std::nullopt; // selection waits for the first output

    auto selection =
        selectProfile(connected, outputs, profiles, defaults, m_forcedProfile, lidClosed());
    if (report)
        for (const auto &warning : selection.warnings)
            Notices::notify(Notices::eLevel::Warn, "profile_warning", warning);

    const auto rules = rulesOf(selection);
    const auto errors = m_hypr->setPluginMonitorRules(rules);
    if (report)
        for (const auto &error : errors)
            Notices::notify(Notices::eLevel::Error, "monitor_rule", error);
    return selection;
}

nlohmann::json CVirtualDesktopManager::desktopList() const {
    auto list = nlohmann::json::array();
    for (int d = 1; d <= m_model.count(); ++d)
        list.push_back({{"index", d}, {"name", m_model.desktopName(d)}});
    return list;
}

nlohmann::json CVirtualDesktopManager::wallpaperList() const {
    auto list = nlohmann::json::array();
    for (const auto *slot : m_model.managedSlots()) {
        nlohmann::json output = nullptr;
        if (m_selection) {
            const auto plan =
                std::ranges::find(m_selection->outputs, slot->connector, &SOutputPlan::connector);
            if (plan != m_selection->outputs.end() && plan->declaration)
                output = *plan->declaration;
        }
        const auto wallpaper = m_model.wallpaperOf(*slot);
        list.push_back(
            {{"connector", slot->connector},
             {"output", output},
             {"desktop", wallpaper.desktop ? nlohmann::json(*wallpaper.desktop) : nullptr},
             {"wallpaper", wallpaper.wallpaper ? nlohmann::json(*wallpaper.wallpaper) : nullptr}});
    }
    return list;
}

void CVirtualDesktopManager::postWallpapersIfChanged() {
    if (!m_configApplied || m_model.slots().empty())
        return;
    auto list = wallpaperList();
    if (list == m_lastWallpapers)
        return;
    m_lastWallpapers = list;
    Events::post("wallpapers", {{"outputs", std::move(list)}});
}

void CVirtualDesktopManager::onWindowsChanged(const std::vector<Scheme::WorkspaceId> &workspaces) {
    if (!m_configApplied)
        return;
    // Floating and fullscreen changes decide whether a sticky window is pinned.
    scheduleStickyUpdate();
    bool managed = false;
    for (const auto id : workspaces)
        if (m_model.locate(id)) {
            m_touchedWorkspaces.insert(id);
            managed = true;
        }
    // One event for everything that changes in the next 50 ms.
    if (managed && !m_hypr->isTimerArmed(m_windowsTimer))
        m_hypr->armTimer(m_windowsTimer, 50);
}

void CVirtualDesktopManager::releaseRemovedDesktops(int newCount) {
    std::vector<Scheme::WorkspaceId> released;
    for (const auto *slot : m_model.managedSlots()) {
        if (slot->isStatic)
            continue;
        for (int desktop = newCount + 1; desktop <= m_model.count(); ++desktop) {
            const auto id = m_model.workspaceId(desktop, *slot);
            m_hypr->releaseManagedWorkspaceRule(id);
            released.push_back(id);
        }
    }
    if (released.empty())
        return;
    std::string list;
    for (const auto id : released)
        list += (list.empty() ? "" : ", ") + std::to_string(id);
    const auto message =
        std::format("Desktops {}-{} removed: workspaces {} are no longer kept; their windows "
                    "stay where they are",
                    newCount + 1, m_model.count(), list);
    Notices::notify(Notices::eLevel::Warn, "desktops_removed", message);
}

void CVirtualDesktopManager::scheduleSync() {
    if (m_pendingSync != 0 || !m_hypr || !m_configApplied)
        return;
    m_pendingSync = m_hypr->doLater([this] {
        m_pendingSync = 0;
        AppLog::logInfo("outputs changed: re-applying VDM workspaces");
        syncFromHyprland();
        showGroups();
        flushQueue();
    });
}

void CVirtualDesktopManager::shutdown() {
    // Unloading, or Hyprland exiting: the session is written a last time, as it is now.
    if (m_hypr)
        writeSession();
    Events::setObserver({});
    m_sessionTimer.reset();
    m_sessionChecked = false;
    m_sessionWritable = false;
    m_sessionWritten.clear();
    m_sessionSavedAt = 0;
    m_sessionRestored.reset();
    m_sessionPath.clear();
    m_loadedSession.reset();
    m_places.clear();
    m_placesTaken.clear();
    if (m_hypr)
        m_hypr->cancelDoLater(m_pendingPlaceApply);
    m_pendingPlaceApply = 0;
    if (m_hypr)
        Events::post("unloading");
    m_windowListeners.clear();
    m_windowsTimer.reset();
    m_shrinkTimer.reset();
    m_plugListeners.clear();
    m_debounceTimer.reset();
    m_layoutListener.reset();
    m_swipeListeners.clear();
    m_overrideTimer.reset();
    m_focusListener.reset();
    m_specialListener.reset();
    if (m_hypr)
        m_hypr->cancelDoLater(m_pendingScratchpadPost);
    m_pendingScratchpadPost = 0;
    m_lastOpenScratchpads.clear();
    m_scratchpadCause.clear();
    m_scratchpads.clear();
    clearSticky();
    m_windowOpenListener.reset();
    m_windowMovedListener.reset();
    m_windowClosedListener.reset();
    m_lidWatcher.reset();
    m_lidOverride.reset();
    m_homes.clear();
    m_identities.clear();
    if (m_hypr) {
        refreshAppRules(/*remove=*/true);
        for (const auto &placement : m_execPlacements)
            m_hypr->removeWindowRule(placement.handle);
        m_hypr->cancelDoLater(m_pendingRuleFollow);
    }
    m_pendingRuleFollow = 0;
    m_execPlacements.clear();
    m_appRuleDecls.clear();
    m_appRulesStale = true;
    m_touchedWorkspaces.clear();
    m_lastLayout = nullptr;
    if (m_hypr)
        m_hypr->removeLuaEvents();
    m_configReloadListener.reset();
    m_configPreReloadListener.reset();
    m_monitorListeners.clear();
    m_workspaceActiveListener.reset();
    if (m_hypr) {
        m_hypr->cancelDoLater(m_pendingSync);
        m_hypr->cancelDoLater(m_pendingFollow);
    }
    m_pendingSync = 0;
    m_pendingFollow = 0;
    m_queue.clear();
    m_configApplied = false;
    if (m_hypr) {
        m_hypr->releaseManagedWorkspaceRules();
        m_hypr->clearPluginMonitorRules();
    }
    m_selection.reset();
    m_forcedProfile.reset();

    m_initialized = false;
    m_model = {};
    m_hypr = nullptr;
}

void CVirtualDesktopManager::ensureWorkspace(Scheme::WorkspaceId id, const std::string &connector,
                                             const std::string &name) {
    // The rule is what keeps the workspace persistent and on its output across Hyprland's
    // reconciliation passes (configuration reloads, output changes).
    if (!m_hypr->setManagedWorkspaceRule(id, connector, name, propertiesOf(id)))
        AppLog::logWarn(std::format("sync: failed to install the rule of workspace {}", id));

    if (!m_hypr->workspaceExists(id)) {
        // Created directly on its output and already persistent: Hyprland only keeps weak
        // references, so a hidden non-persistent workspace would be destroyed at once.
        if (m_hypr->createWorkspace(id, name, /*silent=*/true, connector, /*persistent=*/true) ==
            -1)
            AppLog::logWarn(
                std::format("sync: failed to create workspace {} on {}", id, connector));
        return;
    }

    // Existing workspace: adopt it, name it and place it where it belongs.
    (void)m_hypr->setWorkspacePersistent(id, true);
    if (const auto info = m_hypr->getWorkspaceInfo(id); info && info->name != name)
        (void)m_hypr->renameWorkspace(id, name);
    if (!m_hypr->moveWorkspaceToMonitor(id, connector, /*silent=*/true))
        AppLog::logWarn(std::format("sync: failed to place workspace {} on {}", id, connector));
}

SDesktopProperties CVirtualDesktopManager::propertiesOf(Scheme::WorkspaceId id) const {
    const auto at = m_model.locate(id);
    if (!at)
        return {};
    const auto *slot = m_model.slotForLane(at->lane);
    return m_model.properties(slot && slot->isStatic ? 0 : at->desktop);
}

void CVirtualDesktopManager::retireLane(const SSlot &gone) {
    const SSlot *target = nullptr;
    if (!gone.group.empty()) {
        const auto inGroup = m_model.slotsOfGroup(gone.group);
        if (!inGroup.empty())
            target = inGroup.front();
    }
    if (!target && !m_model.managedSlots().empty())
        target = m_model.managedSlots().front();

    // The display the lane was on: what its windows remember (restore).
    const auto known = m_identities.find(gone.connector);
    const auto identity = known != m_identities.end() ? known->second : gone.connector;
    const int last = gone.isStatic ? 1 : m_model.count();
    for (int desktop = 1; desktop <= last; ++desktop) {
        const auto from = m_model.workspaceId(desktop, gone);
        if (target) {
            const int into = gone.isStatic ? 1 : desktop;
            const auto to = m_model.workspaceId(into, *target);
            for (const auto &window : m_hypr->getWindowsOnWorkspace(from)) {
                if (m_defaults.restore)
                    if (const auto info = m_hypr->getWindow(window)) {
                        SHome home{.identity = identity, .lane = target->lane};
                        home.fullscreen = info->fullscreen;
                        // Relative to the output it is on: Hyprland already moved the
                        // workspace when the display went away.
                        if (const auto rect = outputRect(info->monitor); rect && info->floating)
                            home.floating =
                                SRect{info->x - rect->x, info->y - rect->y, info->w, info->h};
                        m_homes.record(info->address, std::move(home));
                    }
                if (!m_hypr->moveWindowToWorkspace(window, to))
                    AppLog::logWarn(
                        std::format("lane {} gone: cannot move {} to {}", gone.lane, window, to));
            }
        }
        m_hypr->releaseManagedWorkspaceRule(from);
    }
    AppLog::logInfo(std::format("lane {} ({}) gone: windows merged into {}", gone.lane,
                                gone.connector, target ? target->connector : "nothing"));
}

void CVirtualDesktopManager::restoreHomes() {
    std::vector<SSlotIdentity> slots;
    for (const auto *slot : m_model.managedSlots())
        if (const auto it = m_identities.find(slot->connector); it != m_identities.end())
            slots.push_back({slot, it->second});
    std::vector<std::pair<std::string, Scheme::WorkspaceId>> windows;
    std::vector<std::string> closed;
    std::map<std::string, CHyprlandUtils::WindowInfo> infos;
    for (const auto &[address, home] : m_homes.entries()) {
        auto info = m_hypr->getWindow(address);
        if (!info) {
            closed.push_back(address);
            continue;
        }
        windows.emplace_back(address, info->special ? -1 : info->workspace);
        infos.emplace(address, std::move(*info));
    }
    for (const auto &address : closed)
        m_homes.forget(address);
    auto plan = planRestore(m_homes, m_model, slots, windows);
    for (const auto &address : plan.dropped)
        m_homes.forget(address);
    if (plan.moves.empty())
        return;

    // Least recently focused first: the layout places the most recent last.
    std::ranges::sort(plan.moves, std::greater{},
                      [&](const SRestoreMove &m) { return infos.at(m.address).focus; });
    CApplyingGuard applying(m_applying);
    std::map<std::string, int> back; // identity → windows
    std::vector<std::pair<std::string, int>> fullscreen;
    for (const auto &move : plan.moves) {
        m_homes.forget(move.address);
        const auto now = m_hypr->getWindow(move.address);
        if (!now)
            continue;
        // A window group moves as one: its other members are already there.
        if (now->workspace != move.workspace) {
            if (now->fullscreen != 0)
                (void)m_hypr->setWindowFullscreen(now->address, 0);
            if (!m_hypr->moveWindowToWorkspace(now->address, move.workspace)) {
                AppLog::logWarn(std::format("restore: cannot move {} to {}", now->address,
                                            move.workspace));
                continue;
            }
        }
        if (move.home.floating && now->floating)
            if (const auto to = outputRect(move.connector)) {
                const auto &f = *move.home.floating;
                const auto placed = placeOnOutput({0, 0, f.w, f.h}, *to, f.x, f.y);
                if (!m_hypr->setWindowGeometry(now->address, placed.x, placed.y, placed.w,
                                               placed.h))
                    AppLog::logWarn(std::format("restore: cannot place {}", now->address));
            }
        if (move.home.fullscreen != 0)
            fullscreen.emplace_back(now->address, move.home.fullscreen);
        ++back[move.home.identity];
    }
    // A workspace has one fullscreen window: the first one back keeps it.
    for (const auto &[address, mode] : fullscreen) {
        const auto window = m_hypr->getWindow(address);
        const auto workspace = window ? m_hypr->getWorkspaceInfo(window->workspace) : std::nullopt;
        if (workspace && (!workspace->hasFullscreen || window->fullscreen != 0))
            (void)m_hypr->setWindowFullscreen(address, mode);
    }
    for (const auto &[identity, n] : back) {
        const auto message =
            std::format("{} window{} back on {}", n, n == 1 ? "" : "s", identity);
        AppLog::logInfo("restore: " + message);
        if (m_defaults.notify)
            Notices::notify(Notices::eLevel::Info, "windows_restored", message);
    }
}

std::string CVirtualDesktopManager::identityOf(const std::string &connector) const {
    // The declarations themselves, not the selection: a display connected during the
    // debounce is not in the selection yet.
    const auto connected = connectedOutputs();
    const auto declaration = resolveIdentities(connected, m_outputDecls).declarationOf(connector);
    for (const auto &o : connected)
        if (o.connector == connector)
            return displayIdentity(o, declaration);
    return declaration.value_or(connector);
}

void CVirtualDesktopManager::reportRuleConflicts() {
    for (const auto &rule : m_hypr->getUserWorkspaceRules()) {
        const auto id = Scheme::singleWorkspaceId(rule.workspace);
        if (!id || !m_model.locate(*id) || !m_reportedRuleConflicts.insert(rule.workspace).second)
            continue;
        const auto message = std::format(
            "Workspace rule '{}' targets a workspace managed by the plugin: the plugin's rule "
            "takes precedence",
            rule.workspace);
        Notices::notify(Notices::eLevel::Warn, "rule_conflict", message);
    }
}

void CVirtualDesktopManager::adoptActiveDesktops() {
    for (const auto &group : m_model.groups()) {
        const auto slots = m_model.slotsOfGroup(group);
        int desktop = 1;
        if (const auto info = m_hypr->getMonitorInfo(slots.front()->connector)) {
            const auto location = m_model.locate(info->activeWorkspaceID);
            if (location && location->lane == slots.front()->lane)
                desktop = location->desktop;
        }
        m_model.setActiveDesktop(group, desktop);
        AppLog::logInfo(std::format("adopt: group {} starts on desktop {}", group, desktop));
    }
}

bool CVirtualDesktopManager::syncFromHyprland() {
    if (!m_hypr)
        return false;

    const auto monitors = m_hypr->getAllMonitors();
    if (monitors.empty()) {
        AppLog::logInfo("sync: no output yet, skipping");
        return false;
    }

    CApplyingGuard applying(m_applying);
    const auto previous = m_model.slots();
    std::vector<int> outputLanes;
    for (const auto &decl : m_outputDecls)
        if (decl.binding.value_or(m_model.config().binding) == eBinding::Output && decl.lane)
            outputLanes.push_back(*decl.lane);
    m_model.setOutputLanes(outputLanes);

    if (m_selection) {
        // Slot order, groups, static slots and lanes come from the selected profile.
        std::vector<SSlotSpec> specs;
        const auto present = [&](const std::string &c) {
            return std::ranges::any_of(monitors, [&](const auto &m) { return m.name == c; });
        };
        for (const auto &plan : m_selection->outputs) {
            if (!plan.enabled || plan.mirrorOf || !present(plan.connector))
                continue;
            SSlotSpec spec{.connector = plan.connector,
                           .group = plan.group,
                           .isStatic = plan.isStatic,
                           .declaration = plan.declaration};
            const auto decl =
                std::ranges::find(m_outputDecls, plan.declaration.value_or(""), &SOutputDecl::name);
            if (decl != m_outputDecls.end() &&
                decl->binding.value_or(m_model.config().binding) == eBinding::Output)
                spec.outputLane = decl->lane;
            specs.push_back(std::move(spec));
        }
        // Outputs not in the selection yet (connected during the debounce) follow at the end.
        for (const auto &monitor : monitors)
            if (std::ranges::none_of(
                    specs, [&](const auto &sp) { return sp.connector == monitor.name; }) &&
                std::ranges::none_of(m_selection->outputs, [&](const auto &p) {
                    return p.connector == monitor.name && (!p.enabled || p.mirrorOf);
                }))
                specs.push_back({.connector = monitor.name});
        m_model.setSlots(specs);
    } else {
        std::vector<std::string> connectors;
        for (const auto &monitor : monitors)
            connectors.push_back(monitor.name);
        m_model.setOutputs(std::move(connectors));
    }

    // At load, desktops created at runtime before an unload come back with their windows.
    if (previous.empty() && m_model.config().variable()) {
        std::vector<Scheme::WorkspaceId> inUse;
        for (const auto &monitor : monitors)
            inUse.push_back(monitor.activeWorkspaceID);
        for (const auto &workspace : m_hypr->getAllWorkspaces())
            if (workspace.windowCount > 0)
                inUse.push_back(workspace.id);
        m_model.setCount(m_model.startingCount(inUse));
    }
    // A session read at load: the number of desktops and their names, before the workspaces
    // are created.
    if (previous.empty() && m_loadedSession)
        restoreSessionDesktops();

    AppLog::logInfo(
        std::format("sync: {} output(s), {} desktop(s)", monitors.size(), m_model.count()));

    for (const auto &slot : m_model.slots()) {
        if (!slot.managed) {
            AppLog::logWarn(std::format("sync: {} is beyond max_slots ({}), left unmanaged",
                                        slot.connector, m_model.config().maxSlots));
            continue;
        }
        const int last = slot.isStatic ? 1 : m_model.count();
        for (int desktop = 1; desktop <= last; ++desktop)
            ensureWorkspace(m_model.workspaceId(desktop, slot), slot.connector,
                            m_model.workspaceName(desktop, slot));
    }

    // Lanes whose slot is gone: merge their windows, release their workspaces.
    for (const auto &gone : previous)
        if (gone.managed && !m_model.slotForLane(gone.lane))
            retireLane(gone);

    // The displays of the slots now, for the next time one of them goes away.
    m_identities.clear();
    for (const auto *slot : m_model.managedSlots())
        m_identities.emplace(slot->connector, identityOf(slot->connector));
    if (m_defaults.restore && !m_homes.empty())
        restoreHomes();

    // A new slot, or a slot now on another output, shows its group's desktop. Not on the
    // first sync: what the outputs show at load is adopted as it is.
    if (!previous.empty()) {
        for (const auto *slot : m_model.managedSlots()) {
            const auto before = std::ranges::find_if(
                previous, [&](const SSlot &old) { return old.managed && old.lane == slot->lane; });
            if (before != previous.end() && before->connector == slot->connector)
                continue;
            const int desktop = slot->isStatic ? 1 : m_model.activeDesktop(slot->group);
            (void)m_hypr->switchToWorkspaceOnMonitor(m_model.workspaceId(desktop, *slot),
                                                     slot->connector);
        }
    }

    reportRuleConflicts();
    if (previous.empty())
        adoptActiveDesktops();
    if (previous.empty() && m_loadedSession)
        finishSessionRestore();

    // vdm.layout when slots, groups or output geometry changed (not on the first setup).
    const auto status = Queries::status();
    nlohmann::json layout = {{"slots", status["slots"]}, {"groups", nlohmann::json::array()}};
    for (const auto &group : status["groups"])
        layout["groups"].push_back({{"name", group["name"]}, {"slots", group["slots"]}});
    for (auto &slot : layout["slots"])
        slot.erase("workspace"); // which desktop is shown is vdm.desktop's business
    if (!m_lastLayout.is_null() && layout != m_lastLayout)
        Events::post("layout");
    m_lastLayout = std::move(layout);
    refreshAppRules();
    evaluateSpare();
    return true;
}

Result<bool> CVirtualDesktopManager::switchDesktop(const SDesktopTarget &target,
                                                   const std::optional<std::string> &group,
                                                   const std::optional<std::string> &output,
                                                   std::string_view cause, bool explicitSwitch) {
    if (!m_hypr || !m_configApplied || m_model.slots().empty())
        return fail(eErrorCode::NotReady, "the plugin has not set up its desktops yet");

    const auto targetGroup = m_model.targetGroup(group, output, m_hypr->getFocusedMonitorName());
    if (!targetGroup)
        return std::unexpected(targetGroup.error());
    const auto desktop = m_model.targetDesktop(*targetGroup, target, explicitSwitch);
    if (!desktop)
        return std::unexpected(desktop.error());

    // A native change may have left a slot elsewhere: only a group already showing the
    // desktop everywhere is a no-op.
    if (*desktop == m_model.activeDesktop(*targetGroup) && groupShows(*targetGroup, *desktop))
        return false;

    {
        CApplyingGuard applying(m_applying);
        for (const auto *slot : m_model.slotsOfGroup(*targetGroup))
            ensureWorkspace(m_model.workspaceId(*desktop, *slot), slot->connector,
                            m_model.workspaceName(*desktop, *slot));
        // Sticky windows the plugin moves are in the new desktop before it shows.
        const auto refocus =
            followStickyOnSwitch(*targetGroup, m_model.activeDesktop(*targetGroup), *desktop);
        for (const auto *slot : m_model.slotsOfGroup(*targetGroup)) {
            const auto id = m_model.workspaceId(*desktop, *slot);
            // Focus stays on the focused output, the cursor does not move.
            if (!m_hypr->switchToWorkspaceOnMonitor(id, slot->connector))
                AppLog::logError(
                    std::format("switch: cannot show workspace {} on {}", id, slot->connector));
        }
        // A focused sticky window keeps the focus, as Hyprland does for a pinned one.
        if (refocus)
            (void)m_hypr->focusWindow(*refocus);
    }

    AppLog::logInfo(std::format("switch: group {} from desktop {} to {}", *targetGroup,
                                m_model.activeDesktop(*targetGroup), *desktop));
    const int previous = m_model.activeDesktop(*targetGroup);
    m_model.setActiveDesktop(*targetGroup, *desktop);
    if (previous != *desktop) {
        closeScratchpadsOnSwitch(*targetGroup, previous);
        Events::post("desktop", {{"group", *targetGroup},
                                 {"desktop", *desktop},
                                 {"previous", previous},
                                 {"cause", cause}});
        m_hypr->emitLuaEvent("vdm.desktop.changed", {*targetGroup, *desktop});
        if (m_model.config().notify)
            Notices::notify(Notices::eLevel::Info, "desktop_changed",
                            std::format("Desktop {}: {}", *desktop, m_model.desktopName(*desktop)));
        // Leaving an empty last desktop may let it go.
        evaluateSpare();
    }
    return true;
}

bool CVirtualDesktopManager::groupShows(std::string_view group, int desktop) const {
    for (const auto *slot : m_model.slotsOfGroup(group)) {
        const auto info = m_hypr->getMonitorInfo(slot->connector);
        if (!info || info->activeWorkspaceID != m_model.workspaceId(desktop, *slot))
            return false;
    }
    return true;
}

void CVirtualDesktopManager::onWorkspaceActivated(Scheme::WorkspaceId workspace,
                                                  const std::string &monitor) {
    if (m_applying || !m_configApplied || !m_model.config().syncExternal)
        return;
    const auto location = m_model.locate(workspace);
    const auto *slot = m_model.slotForConnector(monitor);
    if (!location && m_model.locateReserved(workspace) && slot && slot->managed &&
        !slot->group.empty()) {
        // A desktop that does not exist yet: not followed (switch never creates desktops).
        const auto message = std::format(
            "Workspace {} would be desktop {}, but there are {} desktops: group {} does not "
            "follow it",
            workspace, m_model.locateReserved(workspace)->desktop, m_model.count(), slot->group);
        Notices::notify(Notices::eLevel::Warn, "beyond_count", message);
        return;
    }
    // Only a managed workspace shown on its own slot counts; static slots never switch.
    if (!location || !slot || !slot->managed || slot->group.empty() || slot->lane != location->lane)
        return;
    if (location->desktop == m_model.activeDesktop(slot->group))
        return;

    // Inside Hyprland's handler: follow on the next iteration, the latest change wins.
    m_followGroup = slot->group;
    m_followDesktop = location->desktop;
    if (m_pendingFollow != 0)
        return;
    m_pendingFollow = m_hypr->doLater([this] {
        m_pendingFollow = 0;
        AppLog::logInfo(std::format("native change: group {} follows desktop {}", m_followGroup,
                                    m_followDesktop));
        if (auto result = switchDesktop(SDesktopTarget::desktop(m_followDesktop), m_followGroup,
                                        std::nullopt, "external");
            !result)
            AppLog::logWarn(std::format("native change: {}", result.error().message));
    });
}

Result<CHyprlandUtils::WindowInfo>
CVirtualDesktopManager::resolveWindow(const std::optional<std::string> &address) const {
    if (!address) {
        if (auto focused = m_hypr->getFocusedWindow())
            return *focused;
        return fail(eErrorCode::NotFound, "no window has focus");
    }
    const auto canonical = normalizeAddress(*address);
    if (!canonical)
        return fail(eErrorCode::BadArgument, std::format("'{}' is not a window address", *address));
    if (auto window = m_hypr->getWindow(*canonical))
        return *window;
    return fail(eErrorCode::NotFound, std::format("no window {}", *canonical));
}

std::optional<SRect> CVirtualDesktopManager::outputRect(const std::string &connector) const {
    const auto info = m_hypr->getMonitorInfo(connector);
    if (!info)
        return std::nullopt;
    return SRect{static_cast<double>(info->x), static_cast<double>(info->y),
                 static_cast<double>(info->width), static_cast<double>(info->height)};
}

Result<void> CVirtualDesktopManager::moveWindow(const SMoveRequest &request) {
    if (!m_hypr || !m_configApplied || m_model.slots().empty())
        return fail(eErrorCode::NotReady, "the plugin has not set up its desktops yet");
    if (request.desktop < 1 || request.desktop > m_model.count())
        return fail(eErrorCode::NotFound,
                    std::format("no desktop {} (there are {})", request.desktop, m_model.count()));

    const auto window = resolveWindow(request.window);
    if (!window)
        return std::unexpected(window.error());
    // Moved to a desktop: it stays there, as an ordinary window.
    setSticky(window->address, false, "move");

    // Destination slot: the given one, else the window's own, else the focused output's.
    const SSlot *destination = nullptr;
    if (request.slot) {
        if (*request.slot < 0 || static_cast<size_t>(*request.slot) >= m_model.slots().size())
            return fail(eErrorCode::NotFound, std::format("no slot {}", *request.slot));
        destination = &m_model.slots()[static_cast<size_t>(*request.slot)];
    } else if (request.output) {
        destination = m_model.slotForConnector(*request.output);
        if (!destination)
            return fail(eErrorCode::NotFound, std::format("no output named '{}'", *request.output));
    } else {
        if (const auto location = m_model.locate(window->workspace); location && !window->special)
            destination = m_model.slotForLane(location->lane);
        if (!destination)
            if (const auto focused = m_hypr->getFocusedMonitorName())
                destination = m_model.slotForConnector(*focused);
        if (!destination)
            destination = &m_model.slots().front();
    }
    if (!destination->managed)
        return fail(eErrorCode::NotApplicable,
                    std::format("output '{}' is not managed", destination->connector));

    const auto id = m_model.workspaceId(request.desktop, *destination);
    ensureWorkspace(id, destination->connector,
                    m_model.workspaceName(request.desktop, *destination));
    if (window->workspace != id && !m_hypr->moveWindowToWorkspace(window->address, id))
        return fail(eErrorCode::Internal,
                    std::format("cannot move {} to workspace {}", window->address, id));

    if (window->floating) {
        const SRect rect{window->x, window->y, window->w, window->h};
        const auto to = outputRect(destination->connector);
        const auto from = outputRect(window->monitor);
        std::optional<SRect> placed;
        if (to && request.x && request.y)
            placed = placeOnOutput(rect, *to, *request.x, *request.y);
        else if (to && from && window->monitor != destination->connector)
            placed = carryToOutput(rect, *from, *to);
        if (placed &&
            !m_hypr->setWindowGeometry(window->address, placed->x, placed->y, placed->w, placed->h))
            AppLog::logWarn(std::format("move: cannot place floating window {}", window->address));
    }

    AppLog::logInfo(std::format("move: window {} to desktop {} on {}", window->address,
                                request.desktop, destination->connector));

    if (request.follow && !destination->group.empty()) {
        if (auto switched = switchDesktop(SDesktopTarget::desktop(request.desktop),
                                          destination->group, std::nullopt);
            !switched)
            return std::unexpected(switched.error());
    }
    return {};
}

Result<void> CVirtualDesktopManager::focusWindow(const std::string &address) {
    if (!m_hypr || !m_configApplied)
        return fail(eErrorCode::NotReady, "the plugin has not set up its desktops yet");
    const auto window = resolveWindow(address);
    if (!window)
        return std::unexpected(window.error());

    // On a hidden desktop of a group: show the whole desktop first, then focus.
    if (const auto location = m_model.locate(window->workspace); location && !window->special) {
        const auto *slot = m_model.slotForLane(location->lane);
        if (slot && !slot->group.empty() &&
            location->desktop != m_model.activeDesktop(slot->group)) {
            if (auto switched = switchDesktop(SDesktopTarget::desktop(location->desktop),
                                              slot->group, std::nullopt);
                !switched)
                return std::unexpected(switched.error());
        }
    }

    if (!m_hypr->focusWindow(window->address))
        return fail(eErrorCode::Internal, std::format("cannot focus {}", window->address));
    return {};
}

Result<void> CVirtualDesktopManager::swapWindows(const std::string &a, const std::string &b) {
    if (!m_hypr || !m_configApplied)
        return fail(eErrorCode::NotReady, "the plugin has not set up its desktops yet");
    const auto first = resolveWindow(a);
    if (!first)
        return std::unexpected(first.error());
    const auto second = resolveWindow(b);
    if (!second)
        return std::unexpected(second.error());
    if (first->address == second->address)
        return {};
    for (const auto *w : {&*first, &*second}) {
        if (w->floating)
            return fail(eErrorCode::NotApplicable, std::format("{} is floating", w->address));
        if (w->fullscreen != 0)
            return fail(eErrorCode::NotApplicable,
                        std::format("{} is fullscreen or maximized", w->address));
        if (w->special || !m_model.locate(w->workspace))
            return fail(eErrorCode::NotApplicable,
                        std::format("{} is not on a workspace of the plugin", w->address));
    }
    if (!m_hypr->swapWindows(first->address, second->address))
        return fail(eErrorCode::Internal, "Hyprland could not swap the windows");
    AppLog::logInfo(std::format("swap: {} and {}", first->address, second->address));
    return {};
}

Result<void> CVirtualDesktopManager::renameDesktop(int desktop, const std::string &name) {
    if (!m_hypr || !m_configApplied)
        return fail(eErrorCode::NotReady, "the plugin has not set up its desktops yet");
    if (auto renamed = m_model.rename(desktop, name); !renamed)
        return renamed;
    for (const auto *slot : m_model.managedSlots()) {
        if (slot->isStatic && desktop != 1)
            continue;
        ensureWorkspace(m_model.workspaceId(desktop, *slot), slot->connector,
                        m_model.workspaceName(desktop, *slot));
    }
    AppLog::logInfo(std::format("rename: desktop {} is now '{}'", desktop, name));
    postDesktops("rename", desktop);
    return {};
}

Result<void> CVirtualDesktopManager::desktopProperties(const SPropertiesCommand &command) {
    if (!m_hypr || !m_configApplied || m_model.slots().empty())
        return fail(eErrorCode::NotReady, "the plugin has not set up its desktops yet");
    int desktop = 0;
    if (command.desktop) {
        desktop = *command.desktop;
    } else {
        const auto group =
            m_model.targetGroup(std::nullopt, std::nullopt, m_hypr->getFocusedMonitorName());
        desktop = m_model.activeDesktop(group ? *group : std::string(MAIN_GROUP));
    }
    SDesktopProperties set = command.set;
    if (set.wallpaper)
        set.wallpaper = expandHome(*set.wallpaper, std::getenv("HOME") ? std::getenv("HOME") : "");
    const auto before = m_model.properties(desktop);
    auto changed = command.reset ? m_model.resetProperties(desktop, *command.reset)
                                 : m_model.setProperties(desktop, set);
    if (!changed)
        return changed;
    if (m_model.properties(desktop) == before)
        return {};
    for (const auto *slot : m_model.managedSlots()) {
        if (slot->isStatic)
            continue;
        ensureWorkspace(m_model.workspaceId(desktop, *slot), slot->connector,
                        m_model.workspaceName(desktop, *slot));
    }
    AppLog::logInfo(std::format("properties: desktop {} now has {}", desktop,
                                propertiesJson(m_model.properties(desktop))));
    postDesktops("properties", desktop);
    return {};
}

void CVirtualDesktopManager::postDesktops(std::string_view cause,
                                          std::optional<int> desktop) const {
    Events::post("desktops", {{"desktops", desktopList()},
                              {"count", m_model.count()},
                              {"cause", cause},
                              {"desktop", desktop ? nlohmann::json(*desktop) : nullptr}});
}

Result<int> CVirtualDesktopManager::createDesktop(const std::optional<std::string> &name) {
    if (!m_hypr || !m_configApplied)
        return fail(eErrorCode::NotReady, "the plugin has not set up its desktops yet");
    if (m_model.config().dynamic)
        return fail(eErrorCode::NotApplicable,
                    "desktops are dynamic: a desktop is added when the last empty one is used");
    return addDesktop(name, "create");
}

Result<int> CVirtualDesktopManager::addDesktop(const std::optional<std::string> &name,
                                               std::string_view cause) {
    if (auto checked = m_model.checkCreate(name); !checked)
        return std::unexpected(checked.error());
    m_model.create(name);
    const int desktop = m_model.count();
    {
        CApplyingGuard applying(m_applying);
        for (const auto *slot : m_model.managedSlots())
            if (!slot->isStatic)
                ensureWorkspace(m_model.workspaceId(desktop, *slot), slot->connector,
                                m_model.workspaceName(desktop, *slot));
    }
    AppLog::logInfo(
        std::format("{}: desktop {} ('{}') added", cause, desktop, m_model.desktopName(desktop)));
    postDesktops(cause, desktop);
    if (m_model.config().notify)
        Notices::notify(Notices::eLevel::Info, "desktop_created",
                        std::format("Desktop {} added", m_model.desktopName(desktop)));
    refreshAppRules();
    return desktop;
}

Result<void> CVirtualDesktopManager::destroyDesktop(std::optional<int> desktop) {
    if (!m_hypr || !m_configApplied || m_model.slots().empty())
        return fail(eErrorCode::NotReady, "the plugin has not set up its desktops yet");
    if (!desktop) {
        const auto group =
            m_model.targetGroup(std::nullopt, std::nullopt, m_hypr->getFocusedMonitorName());
        desktop = m_model.activeDesktop(group ? *group : std::string(MAIN_GROUP));
    }
    if (m_model.config().dynamic && m_model.spareWouldUndo(*desktop, desktopEmptiness()))
        return fail(
            eErrorCode::NotApplicable,
            std::format("desktop {} is a spare desktop: it would be added again", *desktop));
    if (auto removed = removeDesktop(*desktop, "destroy"); !removed)
        return removed;
    evaluateSpare();
    return {};
}

Result<void> CVirtualDesktopManager::removeDesktop(int desktop, std::string_view cause) {
    const auto plan = m_model.planDestroy(desktop);
    if (!plan)
        return std::unexpected(plan.error());
    const int k = plan->desktop;
    const auto name = m_model.desktopName(k);

    // What every slot shows now, and what it shows after the renumbering.
    std::vector<std::pair<std::string, Scheme::WorkspaceId>> reshow;
    for (const auto *slot : m_model.managedSlots()) {
        if (slot->isStatic)
            continue;
        const auto info = m_hypr->getMonitorInfo(slot->connector);
        const auto location = info ? m_model.locate(info->activeWorkspaceID) : std::nullopt;
        if (location && location->lane == slot->lane && location->desktop >= k)
            reshow.emplace_back(
                slot->connector,
                m_model.workspaceId(CDesktopModel::renumbered(location->desktop, k), *slot));
    }
    const auto focused = m_hypr->getFocusedWindow();
    std::vector<Scheme::WorkspaceId> touched;
    {
        CApplyingGuard applying(m_applying);
        std::vector<std::pair<std::string, int>> fullscreen;
        for (const auto &move : plan->moves) {
            // Least recently focused first: the layout places the most recent last.
            std::vector<CHyprlandUtils::WindowInfo> windows;
            for (const auto &address : m_hypr->getWindowsOnWorkspace(move.from))
                if (auto info = m_hypr->getWindow(address))
                    windows.push_back(std::move(*info));
            std::ranges::sort(windows, std::greater{}, &CHyprlandUtils::WindowInfo::focus);
            for (const auto &window : windows) {
                // A window group moves as one: its other members are already there.
                const auto now = m_hypr->getWindow(window.address);
                if (!now || now->workspace != move.from)
                    continue;
                if (now->fullscreen != 0) {
                    fullscreen.emplace_back(now->address, now->fullscreen);
                    (void)m_hypr->setWindowFullscreen(now->address, 0);
                }
                if (!m_hypr->moveWindowToWorkspace(now->address, move.to))
                    AppLog::logWarn(std::format("destroy: cannot move {} from {} to {}",
                                                now->address, move.from, move.to));
            }
            if (!windows.empty()) {
                touched.push_back(move.from);
                touched.push_back(move.to);
            }
        }
        // A workspace has one fullscreen window: on the merge target the first one keeps it.
        for (const auto &[address, mode] : fullscreen) {
            const auto window = m_hypr->getWindow(address);
            const auto workspace =
                window ? m_hypr->getWorkspaceInfo(window->workspace) : std::nullopt;
            if (workspace && !workspace->hasFullscreen)
                (void)m_hypr->setWindowFullscreen(address, mode);
        }
        for (const auto &[connector, id] : reshow)
            if (!m_hypr->switchToWorkspaceOnMonitor(id, connector))
                AppLog::logError(
                    std::format("destroy: cannot show workspace {} on {}", id, connector));

        renumberScratchpadsOnDestroy(k, m_model.count());
        m_model.destroy(*plan);
        for (const auto id : plan->released)
            m_hypr->releaseManagedWorkspaceRule(id);
        for (int d = k; d <= m_model.count(); ++d)
            for (const auto *slot : m_model.managedSlots())
                if (!slot->isStatic)
                    ensureWorkspace(m_model.workspaceId(d, *slot), slot->connector,
                                    m_model.workspaceName(d, *slot));
        if (focused) {
            const auto now = m_hypr->getWindow(focused->address);
            if (now && now->workspace != focused->workspace)
                (void)m_hypr->focusWindow(focused->address);
        }
    }

    AppLog::logInfo(std::format("{}: desktop {} ('{}') removed, {} workspace move(s), {} left",
                                cause, k, name, plan->moves.size(), m_model.count()));
    postDesktops(cause, k);
    for (const auto &change : plan->groups) {
        Events::post("desktop", {{"group", change.group},
                                 {"desktop", change.after},
                                 {"previous", change.before},
                                 {"cause", "renumber"}});
        m_hypr->emitLuaEvent("vdm.desktop.changed", {change.group, change.after});
    }
    if (m_model.config().notify)
        Notices::notify(Notices::eLevel::Info, "desktop_destroyed",
                        std::format("Desktop {} removed", name));
    onWindowsChanged(touched);
    refreshAppRules();
    return {};
}

std::vector<bool> CVirtualDesktopManager::desktopEmptiness() const {
    std::vector<bool> empty;
    // A window in a scratchpad makes its desktop occupied.
    std::set<int> withScratchpad;
    for (const auto &[ref, _] : scratchpadWindows())
        withScratchpad.insert(ref.desktop);
    for (int d = 1; d <= m_model.count(); ++d) {
        bool none = !withScratchpad.contains(d);
        for (const auto *slot : m_model.managedSlots()) {
            if (slot->isStatic || !none)
                continue;
            // Pinned and sticky windows belong to whatever their output shows: they do not
            // count.
            for (const auto &address : m_hypr->getWindowsOnWorkspace(m_model.workspaceId(d, *slot)))
                if (const auto window = m_hypr->getWindow(address);
                    window && !window->pinned && !m_sticky.contains(address)) {
                    none = false;
                    break;
                }
        }
        empty.push_back(none);
    }
    return empty;
}

std::set<int> CVirtualDesktopManager::shownDesktops() const {
    std::set<int> shown;
    for (const auto &group : m_model.groups())
        shown.insert(m_model.activeDesktop(group));
    for (const auto *slot : m_model.managedSlots()) {
        if (slot->isStatic)
            continue;
        if (const auto info = m_hypr->getMonitorInfo(slot->connector))
            if (const auto location = m_model.locate(info->activeWorkspaceID))
                shown.insert(location->desktop);
    }
    return shown;
}

void CVirtualDesktopManager::evaluateSpare(bool shrinkNow) {
    const auto &dynamic = m_model.config().dynamic;
    if (!dynamic || !m_hypr || !m_configApplied || m_model.slots().empty() || m_inSpare)
        return;
    m_inSpare = true;
    // Bounded: each pass adds or removes a desktop, between min and max.
    for (int pass = 0; pass <= m_model.maxCount(); ++pass) {
        const auto decision = m_model.evaluateSpare(desktopEmptiness(), shownDesktops());
        if (decision.add > 0) {
            if (!addDesktop(std::nullopt, "spare"))
                break;
            continue;
        }
        if (decision.remove > 0) {
            if (shrinkNow || dynamic->shrinkDelayMs == 0) {
                if (!removeDesktop(m_model.count(), "spare"))
                    break;
                continue;
            }
            // Wait for a quiet moment: every evaluation that would shrink restarts the delay.
            m_hypr->armTimer(m_shrinkTimer, dynamic->shrinkDelayMs);
        }
        break;
    }
    m_inSpare = false;
}

Result<void> CVirtualDesktopManager::execute(const SVdctlCommand &command) {
    return std::visit(
        [this](const auto &c) -> Result<void> {
            using T = std::decay_t<decltype(c)>;
            if constexpr (std::is_same_v<T, SSwitchCommand>) {
                auto result = switchDesktop(c.target, c.group, c.output, "plugin",
                                            c.explicitSwitch);
                if (!result)
                    return std::unexpected(result.error());
                return {};
            } else if constexpr (std::is_same_v<T, SMoveCommand>) {
                return moveWindow(c.request);
            } else if constexpr (std::is_same_v<T, SRenameCommand>) {
                return renameDesktop(c.desktop, c.name);
            } else if constexpr (std::is_same_v<T, SProfileCommand>) {
                return useProfile(c.name);
            } else if constexpr (std::is_same_v<T, SFocusCommand>) {
                return focusWindow(c.window);
            } else if constexpr (std::is_same_v<T, SSwapCommand>) {
                return swapWindows(c.window, c.with);
            } else if constexpr (std::is_same_v<T, SExecCommand>) {
                return execPlaced(c);
            } else if constexpr (std::is_same_v<T, SCreateCommand>) {
                auto created = createDesktop(c.name);
                if (!created)
                    return std::unexpected(created.error());
                return {};
            } else if constexpr (std::is_same_v<T, SDestroyCommand>) {
                return destroyDesktop(c.desktop);
            } else if constexpr (std::is_same_v<T, SLidCommand>) {
                return setLid(c.state);
            } else if constexpr (std::is_same_v<T, SSessionCommand>) {
                return sessionAction(c.action);
            } else if constexpr (std::is_same_v<T, SLayoutCommand>) {
                return layoutAction(c.action);
            } else if constexpr (std::is_same_v<T, SPropertiesCommand>) {
                return desktopProperties(c);
            } else if constexpr (std::is_same_v<T, SScratchpadCommand>) {
                return scratchpadAction(c);
            } else if constexpr (std::is_same_v<T, SStickyCommand>) {
                return stickyAction(c);
            } else {
                // Every command has its branch: a new one must not fall through to apply_rules.
                static_assert(std::is_same_v<T, SApplyRulesCommand>, "unhandled vdctl command");
                return applyRules(c.window);
            }
        },
        command);
}

Result<bool> CVirtualDesktopManager::submit(const SVdctlCommand &command) {
    if (!isReady())
        return fail(eErrorCode::NotReady, "the plugin has not set up its desktops yet");
    // The lid only changes state and restarts the debounce: like the switch itself, it is
    // never queued, so closing and opening within the debounce changes nothing.
    if (std::holds_alternative<SLidCommand>(command) ||
        std::holds_alternative<SSessionCommand>(command) ||
        std::holds_alternative<SLayoutCommand>(command)) {
        if (auto result = execute(command); !result)
            return std::unexpected(result.error());
        return false;
    }
    if (inTransition()) {
        if (m_queue.size() >= MAX_QUEUED)
            return fail(eErrorCode::NotReady,
                        std::format("{} commands are already waiting for the outputs to settle",
                                    MAX_QUEUED));
        m_queue.push_back(command);
        AppLog::logInfo(
            std::format("queued a command until the outputs settle ({} waiting)", m_queue.size()));
        return true;
    }
    if (auto result = execute(command); !result)
        return std::unexpected(result.error());
    return false;
}

void CVirtualDesktopManager::flushQueue() {
    for (const auto &command : std::exchange(m_queue, {})) {
        if (auto result = execute(command); !result)
            Notices::notify(Notices::eLevel::Error, errorCodeName(result.error().code),
                            std::format("Queued command failed: {}", result.error().message));
    }
}

// ── application rules ───────────────────────────────────────────────────────

std::vector<std::pair<std::string, std::string>>
CVirtualDesktopManager::declaredConnectors() const {
    std::vector<std::pair<std::string, std::string>> out;
    if (m_selection)
        for (const auto &plan : m_selection->outputs)
            if (plan.declaration)
                out.emplace_back(*plan.declaration, plan.connector);
    return out;
}

void CVirtualDesktopManager::refreshAppRules(bool remove,
                                             const std::optional<std::string> &focusedOutput) {
    if (!m_hypr)
        return;
    const bool changedDecls =
        m_appRules.size() != m_appRuleDecls.size() ||
        !std::ranges::equal(m_appRules, m_appRuleDecls,
                            [](const auto &a, const auto &b) { return a.rule == b; });
    if (remove || changedDecls) {
        for (const auto &r : m_appRules)
            if (r.handle)
                m_hypr->removeWindowRule(r.handle);
        m_appRules.clear();
        if (remove) {
            refreshPlaceRules(false, false, /*remove=*/true);
            return;
        }
        for (const auto &decl : m_appRuleDecls) {
            SInstalledRule installed;
            installed.rule = decl;
            m_appRules.push_back(std::move(installed));
        }
    }
    const bool wiped = m_appRulesStale;
    const bool all = std::exchange(m_appRulesStale, false) || changedDecls;
    bool readded = false;

    const auto declared = declaredConnectors();
    const auto focused = focusedOutput ? focusedOutput : m_hypr->getFocusedMonitorName();
    for (auto &r : m_appRules) {
        // A sticky rule places nothing: it tags the windows it matches, wherever they open.
        if (r.rule.sticky) {
            if (r.handle && !all)
                continue;
            if (r.handle)
                m_hypr->removeWindowRule(r.handle);
            r.handle.reset();
            r.error.clear();
            r.placement.reset();
            auto handle = m_hypr->addTagRule(r.rule.match, std::string(STICKY_TAG));
            if (!handle) {
                r.error = handle.error();
                Notices::notify(
                    Notices::eLevel::Error, "app_rule",
                    std::format("Rule '{}' refused by Hyprland: {}", r.rule.name, r.error));
                continue;
            }
            r.handle = std::move(*handle);
            readded = true;
            AppLog::logInfo(std::format("app rule '{}': sticky", r.rule.name));
            continue;
        }
        auto placement =
            isReady() ? resolvePlacement(r.rule.desktop, r.rule.target, m_model, declared, focused)
                      : std::nullopt;
        const bool same = !all && r.error.empty() &&
                          placement.has_value() == r.placement.has_value() &&
                          (!placement || placement->workspace == r.placement->workspace);
        if (same) {
            r.placement = placement;
            continue;
        }
        if (r.handle)
            m_hypr->removeWindowRule(r.handle);
        r.handle.reset();
        r.error.clear();
        r.placement = placement;
        if (!placement) {
            AppLog::logInfo(std::format("app rule '{}': suspended ({})", r.rule.name,
                                        describeTarget(r.rule.target)));
            continue;
        }
        const auto workspace =
            std::format("{}{}", placement->workspace, r.rule.follow ? "" : " silent");
        auto handle = m_hypr->addWindowRule(r.rule.match, workspace);
        if (!handle) {
            r.error = handle.error();
            Notices::notify(Notices::eLevel::Error, "app_rule",
                            std::format("Rule '{}' refused by Hyprland: {}", r.rule.name, r.error));
            continue;
        }
        r.handle = std::move(*handle);
        readded = true;
        AppLog::logInfo(std::format("app rule '{}': workspace {} on {}{}", r.rule.name,
                                    placement->workspace, placement->connector,
                                    placement->fallback ? " (target missing: fallback)" : ""));
    }
    // Places win over application rules: theirs come after.
    refreshPlaceRules(wiped, readded);
}

void CVirtualDesktopManager::onWindowOpened(const std::string &address) {
    const auto now = std::chrono::steady_clock::now();
    std::erase_if(m_execPlacements, [&](const auto &p) { return p.expires < now; });
    if (!m_places.empty())
        takePlace(address);

    // Inside Hyprland's map handler: made sticky on the next turn.
    if (std::ranges::any_of(m_appRules, [&](const auto &r) {
            return r.rule.sticky && r.handle && m_hypr->windowMatchesRule(r.handle, address);
        })) {
        m_stickyOpened.push_back(address);
        scheduleStickyUpdate();
    }

    bool follow = false;
    for (const auto &r : m_appRules)
        if (r.rule.follow && r.handle && m_hypr->windowMatchesRule(r.handle, address))
            follow = true;
    for (const auto &p : m_execPlacements)
        if (!p.group.empty() && m_hypr->windowMatchesRule(p.handle, address))
            follow = true;
    if (!follow)
        return;
    if (const auto window = m_hypr->getWindow(address); window && !window->special)
        followWorkspace(window->workspace);
}

void CVirtualDesktopManager::followWorkspace(Scheme::WorkspaceId workspace) {
    const auto location = m_model.locate(workspace);
    const auto *slot = location ? m_model.slotForLane(location->lane) : nullptr;
    if (!slot || slot->group.empty())
        return;
    // Inside Hyprland's map handler: switch on the next iteration.
    m_ruleFollowGroup = slot->group;
    m_ruleFollowDesktop = location->desktop;
    if (m_pendingRuleFollow != 0)
        return;
    m_pendingRuleFollow = m_hypr->doLater([this] {
        m_pendingRuleFollow = 0;
        if (auto result = submit(SSwitchCommand{SDesktopTarget::desktop(m_ruleFollowDesktop),
                                                m_ruleFollowGroup, std::nullopt});
            !result)
            AppLog::logWarn(std::format("follow: {}", result.error().message));
    });
}

Result<void> CVirtualDesktopManager::execPlaced(const SExecCommand &command) {
    if (!m_hypr || !isReady())
        return fail(eErrorCode::NotReady, "the plugin has not set up its desktops yet");
    if (command.desktop && (*command.desktop < 1 || *command.desktop > m_model.maxCount()))
        return fail(eErrorCode::NotFound, std::format("no desktop {} (at most {})",
                                                      *command.desktop, m_model.maxCount()));
    const auto declared = declaredConnectors();
    const auto focused = m_hypr->getFocusedMonitorName();
    auto placement =
        resolvePlacement(command.desktop.value_or(1), command.target, m_model, declared, focused);
    if (!placement)
        return fail(eErrorCode::NotApplicable,
                    "the focused output is not managed: give a slot, an output or a group");
    if (placement->fallback)
        return fail(eErrorCode::NotFound,
                    std::format("{} has no managed slot now", describeTarget(command.target)));
    const auto *slot = m_model.slotForConnector(placement->connector);
    if (!command.desktop && slot && !slot->isStatic)
        placement = resolvePlacement(m_model.activeDesktop(slot->group), command.target, m_model,
                                     declared, focused);

    const auto workspace =
        std::format("{}{}", placement->workspace, command.follow ? "" : " silent");
    auto spawned = m_hypr->spawnPlaced(command.command, workspace);
    if (!spawned)
        return fail(eErrorCode::Internal, std::format("cannot run '{}'", command.command));
    m_execPlacements.push_back(
        {.handle = std::move(spawned->second),
         .group = command.follow && slot ? slot->group : std::string(),
         .desktop = placement->desktop,
         .expires = std::chrono::steady_clock::now() + std::chrono::minutes(1)});
    AppLog::logInfo(std::format("exec: pid {} '{}' on workspace {} ({})", spawned->first,
                                command.command, placement->workspace, placement->connector));
    return {};
}

Result<void> CVirtualDesktopManager::applyRules(const std::optional<std::string> &window) {
    if (!m_hypr || !isReady())
        return fail(eErrorCode::NotReady, "the plugin has not set up its desktops yet");
    std::vector<std::string> addresses;
    if (window) {
        const auto info = resolveWindow(window);
        if (!info)
            return std::unexpected(info.error());
        addresses.push_back(info->address);
    } else {
        addresses = m_hypr->getMappedWindows();
    }

    int moved = 0;
    bool matched = false;
    for (const auto &address : addresses) {
        const auto info = m_hypr->getWindow(address);
        if (!info || info->special)
            continue;
        const SInstalledRule *last = nullptr; // as in Hyprland, the last match wins
        for (const auto &r : m_appRules) {
            if (!r.handle || !m_hypr->windowMatchesRule(r.handle, address))
                continue;
            if (r.rule.sticky) {
                matched = true;
                setSticky(address, true, "rule");
            } else if (r.placement) {
                last = &r;
            }
        }
        if (!last)
            continue;
        matched = true;
        if (info->workspace == last->placement->workspace)
            continue;
        SMoveRequest request;
        request.desktop = last->placement->desktop;
        request.window = address;
        request.output = last->placement->connector;
        if (auto result = moveWindow(request); !result)
            AppLog::logWarn(std::format("apply_rules: {}", result.error().message));
        else
            ++moved;
    }
    if (window && !matched)
        return fail(eErrorCode::NotApplicable,
                    std::format("no application rule matches {}", addresses.front()));
    AppLog::logInfo(std::format("apply_rules: {} window(s) moved", moved));
    return {};
}

} // namespace VDM