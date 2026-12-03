#include "core/Selection.hpp"

#include "core/DesktopModel.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>

namespace VDM {

namespace {

/** @brief Bounding box of placed outputs, logical pixels. */
struct SBox {
    double left = 0, top = 0, right = 0, bottom = 0;
    bool empty = true;

    void add(double x, double y, SSize size) {
        if (empty) {
            left = x, top = y, right = x + size.w, bottom = y + size.h;
            empty = false;
            return;
        }
        left = std::min(left, x), top = std::min(top, y);
        right = std::max(right, x + size.w), bottom = std::max(bottom, y + size.h);
    }
};

const SConnectedOutput *findConnected(const std::vector<SConnectedOutput> &connected,
                                      std::string_view connector) {
    const auto it = std::ranges::find(connected, connector, &SConnectedOutput::connector);
    return it == connected.end() ? nullptr : &*it;
}

const SOutputDecl *findDecl(const std::vector<SOutputDecl> &outputs, std::string_view name) {
    const auto it = std::ranges::find(outputs, name, &SOutputDecl::name);
    return it == outputs.end() ? nullptr : &*it;
}

/** @brief Plan of a display from its own declaration (or the policy for unknown ones). */
SOutputPlan basePlan(const std::string &connector, const SIdentities &ids,
                     const std::vector<SOutputDecl> &outputs, const SExtraPolicy &policy) {
    SOutputPlan plan;
    plan.connector = connector;
    plan.declaration = ids.declarationOf(connector);
    if (const auto *decl = plan.declaration ? findDecl(outputs, *plan.declaration) : nullptr) {
        plan.mode = decl->mode;
        plan.scale = decl->scale;
        plan.transform = decl->transform;
        plan.vrr = decl->vrr;
    } else {
        plan.mode = policy.mode;
        plan.scale = policy.scale.value_or(0);
    }
    return plan;
}

SSize sizeOf(const SOutputPlan &plan, const std::vector<SConnectedOutput> &connected) {
    const auto *output = findConnected(connected, plan.connector);
    return output ? logicalSize(*output, plan.mode, plan.scale, plan.transform) : SSize{};
}

/** @brief Places extended extras one after the other on @p placement side of @p box. */
void extend(std::vector<SOutputPlan *> extras, const std::string &placement, SBox box,
            const std::vector<SConnectedOutput> &connected) {
    for (auto *plan : extras) {
        const auto size = sizeOf(*plan, connected);
        double x = 0, y = 0;
        if (box.empty) {
            x = 0, y = 0;
        } else if (placement == "left") {
            x = box.left - size.w, y = box.top;
        } else if (placement == "above") {
            x = box.left, y = box.top - size.h;
        } else if (placement == "below") {
            x = box.left, y = box.bottom;
        } else {
            x = box.right, y = box.top;
        }
        plan->position = {static_cast<int>(std::lround(x)), static_cast<int>(std::lround(y))};
        box.add(x, y, size);
    }
}

} // namespace

std::string_view matchKindName(eMatchKind kind) {
    switch (kind) {
    case eMatchKind::Exact:
        return "exact";
    case eMatchKind::Partial:
        return "partial";
    case eMatchKind::Fallback:
        return "fallback";
    }
    return "fallback";
}

std::vector<std::string> SSelection::slotConnectors() const {
    std::vector<std::string> out;
    for (const auto &plan : outputs)
        if (plan.enabled && !plan.mirrorOf)
            out.push_back(plan.connector);
    return out;
}

SSize logicalSize(const SConnectedOutput &output, std::string_view mode, double scale,
                  int transform) {
    double w = output.preferredWidth > 0 ? output.preferredWidth : 1920;
    double h = output.preferredHeight > 0 ? output.preferredHeight : 1080;
    if (const auto x = mode.find('x'); x != std::string_view::npos && isValidMode(mode)) {
        int mw = 0, mh = 0;
        const auto size = mode.substr(0, mode.find('@'));
        std::from_chars(size.data(), size.data() + x, mw);
        std::from_chars(size.data() + x + 1, size.data() + size.size(), mh);
        w = mw, h = mh;
    }
    const double s = scale > 0 ? scale : 1; // "auto": Hyprland decides; 1 is the estimate
    if (transform % 2 == 1)
        std::swap(w, h);
    return {w / s, h / s};
}

SLidReduction reduceForClosedLid(const std::vector<SConnectedOutput> &connected,
                                 const std::vector<SOutputDecl> &outputs,
                                 const std::vector<SProfileDecl> &profiles) {
    SLidReduction r{connected, profiles, std::nullopt, std::nullopt};
    const auto lid = std::ranges::find_if(outputs, &SOutputDecl::lid);
    if (lid == outputs.end() || connected.size() < 2)
        return r;
    const auto connector = resolveIdentities(connected, outputs).connectorOf(lid->name);
    if (!connector)
        return r;
    r.connector = connector;
    r.declaration = lid->name;
    std::erase_if(r.connected, [&](const auto &o) { return o.connector == *connector; });
    for (auto &p : r.profiles) {
        std::erase_if(p.outputs, [&](const auto &e) { return e.output == lid->name; });
        for (auto &e : p.outputs)
            if (e.mirrorOf == lid->name)
                e.mirrorOf.reset();
    }
    std::erase_if(r.profiles, [](const auto &p) { return p.outputs.empty(); });
    return r;
}

std::vector<std::string> applicableProfiles(const std::vector<SConnectedOutput> &connected,
                                            const std::vector<SOutputDecl> &outputs,
                                            const std::vector<SProfileDecl> &profiles,
                                            bool lidClosed) {
    if (lidClosed) {
        const auto r = reduceForClosedLid(connected, outputs, profiles);
        if (r.connector)
            return applicableProfiles(r.connected, outputs, r.profiles, false);
    }
    const auto ids = resolveIdentities(connected, outputs);
    std::vector<std::string> names;
    for (const auto &p : profiles)
        if (std::ranges::all_of(p.outputs,
                                [&](const auto &e) { return ids.connectorOf(e.output).has_value(); }))
            names.push_back(p.name);
    return names;
}

SSelection selectProfile(const std::vector<SConnectedOutput> &connected,
                         const std::vector<SOutputDecl> &outputs,
                         const std::vector<SProfileDecl> &profiles, const SDefaultsConfig &defaults,
                         const std::optional<std::string> &forced, bool lidClosed) {
    if (lidClosed) {
        const auto r = reduceForClosedLid(connected, outputs, profiles);
        if (r.connector) {
            auto result = selectProfile(r.connected, outputs, r.profiles, defaults, forced, false);
            SOutputPlan off;
            off.connector = *r.connector;
            off.declaration = r.declaration;
            off.enabled = false;
            result.outputs.push_back(std::move(off));
            result.lidOff = r.connector;
            return result;
        }
    }
    SSelection result;
    const auto ids = resolveIdentities(connected, outputs);
    result.warnings = ids.warnings;

    std::vector<std::string> connectors;
    for (const auto &output : connected)
        connectors.push_back(output.connector);
    std::ranges::sort(connectors, naturalLess);

    const auto applicable = [&](const SProfileDecl &p) {
        return std::ranges::all_of(
            p.outputs, [&](const auto &e) { return ids.connectorOf(e.output).has_value(); });
    };
    const auto hasExtras = [&](const SProfileDecl &p) {
        return std::ranges::any_of(connectors, [&](const std::string &c) {
            const auto d = ids.declarationOf(c);
            return !d ||
                   std::ranges::none_of(p.outputs, [&](const auto &e) { return e.output == *d; });
        });
    };

    const SProfileDecl *chosen = nullptr;
    if (forced) {
        const auto it = std::ranges::find(profiles, *forced, &SProfileDecl::name);
        if (it != profiles.end() && applicable(*it)) {
            chosen = &*it;
            result.forced = true;
        } else {
            result.warnings.push_back(std::format("profile '{}' can no longer be used: back to "
                                                  "automatic selection",
                                                  *forced));
        }
    }
    if (!chosen)
        for (const auto &p : profiles)
            if (applicable(p) && !hasExtras(p)) {
                chosen = &p;
                break;
            }
    if (!chosen)
        for (const auto &p : profiles)
            if (applicable(p) && (!chosen || p.outputs.size() > chosen->outputs.size()))
                chosen = &p;

    if (chosen) {
        result.profile = chosen->name;
        result.kind = hasExtras(*chosen) ? eMatchKind::Partial : eMatchKind::Exact;
    }

    const auto &policy = chosen && chosen->extra ? *chosen->extra : defaults.extra;
    std::vector<SOutputPlan> profilePlans, extraPlans;
    SBox box;

    if (chosen) {
        for (const auto &entry : chosen->outputs) {
            const auto connector = *ids.connectorOf(entry.output);
            auto plan = basePlan(connector, ids, outputs, policy);
            plan.enabled = !entry.disabled;
            if (entry.mode)
                plan.mode = *entry.mode;
            if (entry.scale)
                plan.scale = *entry.scale;
            if (entry.transform)
                plan.transform = *entry.transform;
            if (entry.vrr)
                plan.vrr = entry.vrr;
            if (entry.mirrorOf)
                plan.mirrorOf = ids.connectorOf(*entry.mirrorOf);
            plan.isStatic = entry.isStatic;
            plan.group = entry.isStatic ? "" : entry.group;
            if (plan.enabled && !plan.mirrorOf) {
                // "auto": to the right of the entries placed so far.
                const auto size = sizeOf(plan, connected);
                if (entry.position)
                    plan.position = *entry.position;
                else
                    plan.position = box.empty ? SPosition{0, 0}
                                              : SPosition{static_cast<int>(std::lround(box.right)),
                                                          static_cast<int>(std::lround(box.top))};
                box.add(plan.position.x, plan.position.y, size);
            }
            profilePlans.push_back(std::move(plan));
        }
    }

    // Extra outputs, in natural connector order.
    std::vector<SOutputPlan *> toExtend;
    for (const auto &connector : connectors) {
        if (std::ranges::any_of(profilePlans,
                                [&](const auto &p) { return p.connector == connector; }))
            continue;
        auto plan = basePlan(connector, ids, outputs, policy);
        plan.extra = true;
        if (policy.action == "disable") {
            plan.enabled = false;
        } else if (policy.action == "mirror" && chosen && policy.mirrorOf) {
            plan.mirrorOf = ids.connectorOf(*policy.mirrorOf);
        } else {
            plan.isStatic = !policy.group.has_value();
            plan.group = policy.group.value_or("");
        }
        extraPlans.push_back(std::move(plan));
    }
    for (auto &plan : extraPlans)
        if (plan.enabled && !plan.mirrorOf)
            toExtend.push_back(&plan);
    extend(toExtend, policy.placement, box, connected);

    // Never leave every display off.
    const auto anyEnabled = [&] {
        return std::ranges::any_of(profilePlans, [](const auto &p) { return p.enabled; }) ||
               std::ranges::any_of(extraPlans, [](const auto &p) { return p.enabled; });
    };
    if (!connectors.empty() && !anyEnabled()) {
        auto &first = !extraPlans.empty() ? extraPlans.front() : profilePlans.front();
        first.enabled = true;
        first.mirrorOf.reset();
        first.position = {0, 0};
        first.isStatic = false;
        first.group = "main";
        result.warnings.push_back(std::format(
            "the selection would turn every display off: {} stays on", first.connector));
    }

    // Slot order: enabled profile outputs, then extended extras; then the others.
    for (auto *list : {&profilePlans, &extraPlans})
        for (auto &plan : *list)
            if (plan.enabled && !plan.mirrorOf)
                result.outputs.push_back(plan);
    for (auto *list : {&profilePlans, &extraPlans})
        for (auto &plan : *list)
            if (!plan.enabled || plan.mirrorOf)
                result.outputs.push_back(plan);
    return result;
}

} // namespace VDM
