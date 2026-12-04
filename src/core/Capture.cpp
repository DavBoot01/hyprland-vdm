#include "core/Capture.hpp"

#include "core/DesktopModel.hpp"
#include "core/Selection.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <format>
#include <map>
#include <ranges>
#include <set>

namespace VDM {

namespace {

/** @brief An explicit mode: "WxH" or "WxH@R". */
struct SExplicitMode {
    int width = 0, height = 0;
    std::optional<double> refresh;
};

std::optional<SExplicitMode> parseExplicitMode(std::string_view mode) {
    SExplicitMode m;
    const auto x = mode.find('x');
    if (x == std::string_view::npos)
        return std::nullopt;
    const auto at = mode.find('@', x);
    const auto heightText = mode.substr(x + 1, at == std::string_view::npos ? mode.npos : at - x - 1);
    const auto parseInt = [](std::string_view text, int &out) {
        const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
        return ec == std::errc{} && ptr == text.data() + text.size();
    };
    if (!parseInt(mode.substr(0, x), m.width) || !parseInt(heightText, m.height))
        return std::nullopt;
    if (at != std::string_view::npos) {
        double r = 0;
        const auto text = mode.substr(at + 1);
        const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), r);
        if (ec != std::errc{} || ptr != text.data() + text.size())
            return std::nullopt;
        m.refresh = r;
    }
    return m;
}

bool sameRefresh(double a, double b) { return std::abs(a - b) < 0.005; }

/** @brief Whether the declaration's mode gives the display's current mode again. */
bool sameMode(const std::string &declared, const SCapturedOutput &o) {
    if (declared == "preferred")
        return o.identity.preferredWidth == o.pixelWidth &&
               o.identity.preferredHeight == o.pixelHeight && o.pixelWidth > 0 &&
               o.preferredRefresh && sameRefresh(*o.preferredRefresh, o.refresh);
    const auto m = parseExplicitMode(declared); // highres and highrr cannot be told
    return m && m->width == o.pixelWidth && m->height == o.pixelHeight &&
           (!m->refresh || sameRefresh(*m->refresh, o.refresh));
}

/** @brief The settings fields of an output in its current state ("mode = …, scale = …"). */
std::vector<std::string> settingsFields(const SCapturedOutput &o, const SOutputDecl *declared) {
    std::vector<std::string> fields;
    if (!declared || !sameMode(declared->mode, o))
        fields.push_back(std::format("mode = {}", luaQuote(captureMode(o.pixelWidth, o.pixelHeight,
                                                                          o.refresh))));
    // A declaration with scale auto cannot tell which scale auto picks: always explicit.
    if (!declared || declared->scale <= 0 || std::abs(declared->scale - o.scale) > 1e-6)
        fields.push_back(std::format("scale = {}", captureScale(o.scale)));
    if (o.transform != (declared ? declared->transform : 0))
        fields.push_back(std::format("transform = {}", o.transform));
    const int declaredVrr = declared && declared->vrr ? *declared->vrr : 0;
    if (o.vrr && declaredVrr == 0)
        fields.push_back("vrr = 1");
    else if (!o.vrr && declaredVrr == 1)
        fields.push_back("vrr = 0");
    return fields;
}

std::string join(const std::vector<std::string> &parts) {
    std::string out;
    for (const auto &p : parts)
        out += (out.empty() ? "" : ", ") + p;
    return out;
}

/** @brief The Lua table of an extra policy, with the fields that differ from the defaults. */
std::string extraTable(const SExtraPolicy &e) {
    const SExtraPolicy defaults;
    std::vector<std::string> fields{std::format("action = {}", luaQuote(e.action))};
    if (e.placement != defaults.placement)
        fields.push_back(std::format("placement = {}", luaQuote(e.placement)));
    if (e.mirrorOf)
        fields.push_back(std::format("mirror_of = {}", luaQuote(*e.mirrorOf)));
    if (e.mode != defaults.mode)
        fields.push_back(std::format("mode = {}", luaQuote(e.mode)));
    if (e.scale)
        fields.push_back(std::format("scale = {}", captureScale(*e.scale)));
    if (!e.group)
        fields.push_back("group = false");
    else if (*e.group != *defaults.group)
        fields.push_back(std::format("group = {}", luaQuote(*e.group)));
    return std::format("{{ {} }}", join(fields));
}

/** @brief A profile entry as written in the configuration, kept as it is. */
std::string entryLine(const SProfileEntry &e) {
    std::vector<std::string> fields{std::format("output = {}", luaQuote(e.output))};
    if (e.position)
        fields.push_back(std::format("position = \"{}x{}\"", e.position->x, e.position->y));
    if (e.disabled)
        fields.push_back("disabled = true");
    if (e.mirrorOf)
        fields.push_back(std::format("mirror_of = {}", luaQuote(*e.mirrorOf)));
    if (e.mode)
        fields.push_back(std::format("mode = {}", luaQuote(*e.mode)));
    if (e.scale)
        fields.push_back(*e.scale > 0 ? std::format("scale = {}", captureScale(*e.scale))
                                      : std::string("scale = \"auto\""));
    if (e.transform)
        fields.push_back(std::format("transform = {}", *e.transform));
    if (e.vrr)
        fields.push_back(std::format("vrr = {}", *e.vrr));
    if (e.isStatic)
        fields.push_back("static = true");
    else if (e.group != "main")
        fields.push_back(std::format("group = {}", luaQuote(e.group)));
    return std::format("    {{ {} }},", join(fields));
}

/** @brief A name for a new declaration: after the connector, made unique. */
std::string newDeclarationName(const SConnectedOutput &o, const std::set<std::string> &taken) {
    std::string base;
    for (const char c : o.connector)
        base.push_back(std::isalnum(static_cast<unsigned char>(c))
                           ? static_cast<char>(std::tolower(static_cast<unsigned char>(c)))
                           : '_');
    std::string name = base;
    for (int n = 2; taken.contains(name); ++n)
        name = std::format("{}_{}", base, n);
    return name;
}

} // namespace

std::string SCapture::text() const {
    std::string out;
    for (const auto &line : lines)
        out += line + "\n";
    return out;
}

std::string captureMode(int width, int height, double refresh) {
    return std::format("{}x{}@{:.2f}", width, height, refresh);
}

std::string captureScale(double scale) { return std::format("{}", scale); }

SCapture capture(const SCaptureInput &input) {
    SCapture result;
    std::vector<std::string> comments;
    const auto warn = [&](std::string message) {
        comments.push_back("-- warning: " + message);
        result.warnings.push_back(std::move(message));
    };

    std::vector<SConnectedOutput> connected;
    for (const auto &o : input.outputs)
        connected.push_back(o.identity);
    auto profiles = input.profiles;
    std::optional<std::string> lidLeftOut, lidDeclaration;
    if (input.lidClosed) {
        auto reduced = reduceForClosedLid(connected, input.declarations, input.profiles);
        if (reduced.connector) {
            lidLeftOut = reduced.connector;
            lidDeclaration = reduced.declaration;
            connected = std::move(reduced.connected);
            profiles = std::move(reduced.profiles);
        }
    }
    std::vector<const SCapturedOutput *> outputs;
    for (const auto &o : input.outputs)
        if (o.identity.connector != lidLeftOut)
            outputs.push_back(&o);
    if (outputs.empty()) {
        warn("no display connected: nothing to capture");
        result.lines = comments;
        return result;
    }

    const auto ids = resolveIdentities(connected, input.declarations);
    for (const auto &w : ids.warnings)
        warn(w);

    // Names: the declaration, else a new one after the connector.
    std::set<std::string> taken;
    for (const auto &d : input.declarations)
        taken.insert(d.name);
    std::map<std::string, std::string> nameOf; // connector → output name in the profile
    std::vector<std::string> declarationLines;
    for (const auto *o : outputs) {
        if (const auto d = ids.declarationOf(o->identity.connector)) {
            nameOf[o->identity.connector] = *d;
            continue;
        }
        const auto name = newDeclarationName(o->identity, taken);
        taken.insert(name);
        nameOf[o->identity.connector] = name;
        auto line = identifyLine(o->identity, name);
        if (o->enabled) {
            const auto fields = settingsFields(*o, nullptr);
            line.insert(line.size() - 3, ", " + join(fields)); // before " })"
        }
        const bool byConnector = line.find("{ connector = ") != std::string::npos;
        declarationLines.push_back(std::move(line));
        if (byConnector)
            warn(std::format("{} reports no EDID data: it is recognised only on that port",
                             o->identity.connector));
    }

    // Order: enabled, non-mirroring outputs left to right; then mirrors; then disabled ones.
    const auto rank = [](const SCapturedOutput *o) { return !o->enabled ? 2 : o->mirrorOf ? 1 : 0; };
    std::ranges::stable_sort(outputs, [&](const SCapturedOutput *a, const SCapturedOutput *b) {
        if (rank(a) != rank(b))
            return rank(a) < rank(b);
        if (rank(a) == 0 && a->position.x != b->position.x)
            return a->position.x < b->position.x;
        if (rank(a) == 0 && a->position.y != b->position.y)
            return a->position.y < b->position.y;
        return naturalLess(a->identity.connector, b->identity.connector);
    });

    const auto existing = std::ranges::find(input.profiles, input.name, &SProfileDecl::name);
    const bool replaces = existing != input.profiles.end();
    const auto entryOf = [&](const std::string &output) -> const SProfileEntry * {
        if (!replaces)
            return nullptr;
        const auto e = std::ranges::find(existing->outputs, output, &SProfileEntry::output);
        return e == existing->outputs.end() ? nullptr : &*e;
    };

    std::vector<std::string> entries;
    for (const auto *o : outputs) {
        const auto &name = nameOf.at(o->identity.connector);
        const auto declared = std::ranges::find(input.declarations, name, &SOutputDecl::name);
        const SOutputDecl *decl = declared == input.declarations.end() ? nullptr : &*declared;
        std::vector<std::string> fields{std::format("output = {}", luaQuote(name))};
        if (!o->enabled) {
            fields.push_back("disabled = true");
        } else {
            if (o->mirrorOf && nameOf.contains(*o->mirrorOf))
                fields.push_back(std::format("mirror_of = {}", luaQuote(nameOf.at(*o->mirrorOf))));
            else
                fields.push_back(std::format("position = \"{}x{}\"", o->position.x, o->position.y));
            // A new declaration already carries the current settings.
            if (decl)
                for (auto &f : settingsFields(*o, decl))
                    fields.push_back(std::move(f));
            if (const auto *previous = entryOf(name)) {
                if (previous->isStatic)
                    fields.push_back("static = true");
                else if (previous->group != "main")
                    fields.push_back(std::format("group = {}", luaQuote(previous->group)));
            }
        }
        entries.push_back(std::format("    {{ {} }},", join(fields)));
    }

    // With the lid closed nothing is known of the panel: a profile being replaced keeps the
    // panel's entry as it was, at its place in the order.
    if (lidDeclaration) {
        const auto *kept = entryOf(*lidDeclaration);
        if (kept) {
            const auto index = static_cast<size_t>(std::distance(
                existing->outputs.data(), static_cast<const SProfileEntry *>(kept)));
            entries.insert(entries.begin() + static_cast<long>(std::min(index, entries.size())),
                           entryLine(*kept));
            comments.push_back(std::format("-- the lid is closed: {} keeps its entry of profile {}",
                                           *lidDeclaration, luaQuote(input.name)));
        } else {
            comments.push_back(
                std::format("-- the lid is closed: {} is left out of the profile", *lidDeclaration));
        }
    }

    // An earlier profile matching exactly the same displays would win over this one.
    std::set<std::string> captured;
    for (const auto *o : outputs)
        captured.insert(nameOf.at(o->identity.connector));
    for (const auto &p : profiles) {
        if (p.name == input.name)
            break; // declared after the one being replaced: this one wins
        std::set<std::string> listed;
        for (const auto &e : p.outputs)
            listed.insert(e.output);
        if (listed == captured)
            warn(std::format("profile \"{}\" matches these displays exactly and is declared "
                             "before: remove it, or put this profile before it",
                             p.name));
    }

    result.lines = comments;
    if (replaces)
        result.lines.push_back(std::format("-- replaces profile {}", luaQuote(input.name)));
    for (auto &l : declarationLines)
        result.lines.push_back(std::move(l));
    result.lines.push_back(std::format("vdm.profile({}, {{ outputs = {{", luaQuote(input.name)));
    for (auto &e : entries)
        result.lines.push_back(std::move(e));
    if (replaces && existing->extra)
        result.lines.push_back(std::format("}}, extra = {} }})", extraTable(*existing->extra)));
    else
        result.lines.push_back("} })");
    return result;
}

} // namespace VDM
