#include "core/Commands.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <vector>

namespace VDM {

namespace {

using json = nlohmann::json;

std::unexpected<SError> bad(std::string message) {
    return fail(eErrorCode::BadArgument, std::move(message));
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\n'))
        s.remove_suffix(1);
    return s;
}

std::vector<std::string_view> words(std::string_view s) {
    std::vector<std::string_view> out;
    while (true) {
        s = trim(s);
        if (s.empty())
            return out;
        const auto end = s.find_first_of(" \t");
        out.push_back(s.substr(0, end));
        if (end == std::string_view::npos)
            return out;
        s.remove_prefix(end);
    }
}

template <typename T>
std::optional<T> number(std::string_view text) {
    T value{};
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc() || end != text.data() + text.size())
        return std::nullopt;
    return value;
}

Result<SDesktopTarget> target(std::string_view text) {
    if (text == "next")
        return SDesktopTarget::next();
    if (text == "prev")
        return SDesktopTarget::prev();
    if (text == "last")
        return SDesktopTarget::last();
    if (const auto n = number<int>(text))
        return SDesktopTarget::desktop(*n);
    return bad(std::format("'{}' is not a desktop number, next, prev or last", text));
}

Result<int> desktopNumber(std::string_view text) {
    if (const auto n = number<int>(text))
        return *n;
    return bad(std::format("'{}' is not a desktop number", text));
}

/** @brief key=value options and bare flags after the positional arguments. */
struct SOptions {
    std::map<std::string, std::string, std::less<>> values;
    std::set<std::string, std::less<>> flags;
};

Result<SOptions> options(const std::vector<std::string_view> &args, size_t from,
                         std::initializer_list<std::string_view> keys,
                         std::initializer_list<std::string_view> flags) {
    SOptions out;
    for (size_t i = from; i < args.size(); ++i) {
        const auto arg = args[i];
        const auto eq = arg.find('=');
        const auto key = arg.substr(0, eq);
        if (eq == std::string_view::npos) {
            if (std::ranges::find(flags, key) == flags.end())
                return bad(std::format("unexpected '{}'", arg));
            out.flags.emplace(key);
            continue;
        }
        if (std::ranges::find(keys, key) == keys.end())
            return bad(std::format("unknown option '{}'", key));
        if (eq + 1 >= arg.size())
            return bad(std::format("option '{}' needs a value", key));
        if (!out.values.emplace(key, arg.substr(eq + 1)).second)
            return bad(std::format("option '{}' given twice", key));
    }
    return out;
}

std::optional<std::string> value(const SOptions &o, std::string_view key) {
    const auto it = o.values.find(key);
    return it == o.values.end() ? std::nullopt : std::optional<std::string>(it->second);
}

/** @brief Checks shared by both forms: exclusive options, x/y together. */
Result<SVdctlCommand> finish(SVdctlCommand command) {
    if (auto *s = std::get_if<SSwitchCommand>(&command); s && s->group && s->output)
        return bad("give either group or output, not both");
    if (auto *m = std::get_if<SMoveCommand>(&command)) {
        if (m->request.slot && m->request.output)
            return bad("give either slot or output, not both");
        if (m->request.x.has_value() != m->request.y.has_value())
            return bad("give x and y together");
    }
    if (auto *r = std::get_if<SRenameCommand>(&command); r && r->name.empty())
        return bad("the name must not be empty");
    if (auto *c = std::get_if<SCreateCommand>(&command); c && c->name && c->name->empty())
        return bad("the name must not be empty");
    if (auto *e = std::get_if<SExecCommand>(&command); e && trim(e->command).empty())
        return bad("exec: the command must not be empty");
    if (auto *l = std::get_if<SLidCommand>(&command);
        l && l->state != "closed" && l->state != "open" && l->state != "auto")
        return bad(std::format("lid: '{}' is not closed, open or auto", l->state));
    if (auto *s = std::get_if<SSessionCommand>(&command);
        s && s->action != "save" && s->action != "forget")
        return bad(std::format("session: '{}' is not save or forget", s->action));
    if (auto *l = std::get_if<SLayoutCommand>(&command);
        l && l->action != "edit" && l->action != "cancel")
        return bad(std::format("layout: '{}' is not edit or cancel", l->action));
    if (auto *c = std::get_if<SScratchpadCommand>(&command)) {
        if (c->action != "toggle" && c->action != "move")
            return bad(std::format("scratchpad: '{}' is not toggle or move", c->action));
        if (const auto error = checkScratchpadName(c->name))
            return bad("scratchpad: " + *error);
        if (c->action == "toggle" && c->window)
            return bad("scratchpad: window goes with move only");
        if (c->window && c->window->empty())
            return bad("scratchpad: the window must not be empty");
    }
    if (auto *c = std::get_if<SStickyCommand>(&command)) {
        if (c->action != "on" && c->action != "off" && c->action != "toggle")
            return bad(std::format("sticky: '{}' is not on, off or toggle", c->action));
        if (c->window && c->window->empty())
            return bad("sticky: the window must not be empty");
    }
    if (auto *p = std::get_if<SPropertiesCommand>(&command)) {
        if (p->reset) {
            for (const auto &f : *p->reset)
                if (!std::ranges::contains(SDesktopProperties::fieldNames(), f))
                    return bad(std::format("desktop: no property '{}'", f));
        } else {
            if (p->set.empty())
                return bad("desktop: set needs at least one <field>=<value>");
            if (const auto errors = validate(p->set); !errors.empty())
                return bad("desktop: " + errors.front());
        }
    }
    return command;
}

/** @brief Sets the target of @p command from slot, output or group; at most one. */
Result<void> setTarget(SAppTarget &target, const std::optional<std::string> &slot,
                       const std::optional<std::string> &output,
                       const std::optional<std::string> &group) {
    if (int(slot.has_value()) + int(output.has_value()) + int(group.has_value()) > 1)
        return bad("give at most one of slot, output and group");
    if (slot) {
        const auto n = number<int>(*slot);
        if (!n)
            return bad(std::format("slot '{}' is not a number", *slot));
        target = {SAppTarget::eKind::Slot, *n, ""};
    } else if (output) {
        target = {SAppTarget::eKind::Output, 0, *output};
    } else if (group) {
        target = {SAppTarget::eKind::Group, 0, *group};
    }
    return {};
}

/** @brief exec: leading options, then the command (the rest of the line, after "--" if any). */
Result<SVdctlCommand> parseExecWords(std::string_view text,
                                     const std::vector<std::string_view> &args) {
    size_t i = 1;
    std::vector<std::string_view> optionWords;
    for (; i < args.size(); ++i) {
        const auto arg = args[i];
        if (arg == "--") {
            ++i;
            break;
        }
        const auto key = arg.substr(0, arg.find('='));
        const bool isOption =
            arg == "follow" || (arg.find('=') != std::string_view::npos &&
                                (key == "desktop" || key == "slot" || key == "output" ||
                                 key == "group"));
        if (!isOption)
            break;
        optionWords.push_back(arg);
    }
    if (i >= args.size())
        return bad("exec: usage exec [desktop=<n>] [slot=<i>|output=<o>|group=<g>] [follow] "
                   "[--] <command>");
    auto o = options(optionWords, 0, {"desktop", "slot", "output", "group"}, {"follow"});
    if (!o)
        return std::unexpected(o.error());
    SExecCommand exec;
    exec.follow = o->flags.contains("follow");
    if (const auto d = value(*o, "desktop")) {
        exec.desktop = number<int>(*d);
        if (!exec.desktop)
            return bad(std::format("'{}' is not a desktop number", *d));
    }
    if (auto ok = setTarget(exec.target, value(*o, "slot"), value(*o, "output"),
                            value(*o, "group"));
        !ok)
        return std::unexpected(ok.error());
    // The command is the rest of the line from its first word, spaces included.
    const auto first = args[i];
    exec.command = std::string(trim(text.substr(static_cast<size_t>(first.data() - text.data()))));
    return finish(exec);
}

/** @brief Sets @p key of @p p from the text of a vdctl word (gaps with commas). */
Result<void> propertyFromText(SDesktopProperties &p, std::string_view key, std::string_view text) {
    const auto boolean = [&](std::optional<bool> &field) -> Result<void> {
        if (text != "true" && text != "false")
            return bad(std::format("{}: '{}' is not true or false", key, text));
        field = text == "true";
        return {};
    };
    if (key == "layout") {
        p.layout = std::string(text);
    } else if (key.starts_with("layout_opts.") && key.size() > 12) {
        if (!p.layoutOpts)
            p.layoutOpts.emplace();
        (*p.layoutOpts)[std::string(key.substr(12))] = std::string(text);
    } else if (key == "gaps_in" || key == "gaps_out") {
        std::string spaced(text);
        std::ranges::replace(spaced, ',', ' ');
        const auto gaps = parseGaps(spaced);
        if (!gaps)
            return bad(std::format("{}: {}", key, gaps.error()));
        (key == "gaps_in" ? p.gapsIn : p.gapsOut) = *gaps;
    } else if (key == "border_size") {
        const auto n = number<int>(text);
        if (!n)
            return bad(std::format("border_size: '{}' is not an integer", text));
        p.borderSize = *n;
    } else if (key == "no_rounding") {
        return boolean(p.noRounding);
    } else if (key == "no_shadow") {
        return boolean(p.noShadow);
    } else if (key == "decorate") {
        return boolean(p.decorate);
    } else if (key == "wallpaper") {
        p.wallpaper = std::string(text);
    } else {
        return bad(std::format("desktop: no property '{}'", key));
    }
    return {};
}

Result<SVdctlCommand> parseWords(std::string_view text) {
    const auto args = words(text);
    if (args.empty())
        return bad("missing operation: switch, move, rename, profile, focus, swap, exec, "
                   "apply_rules, create, destroy, lid, session, layout or desktop");
    const auto op = args[0];

    if (op == "switch") {
        if (args.size() < 2)
            return bad("switch: missing desktop");
        auto t = target(args[1]);
        if (!t)
            return std::unexpected(t.error());
        auto o = options(args, 2, {"group", "output"}, {});
        if (!o)
            return std::unexpected(o.error());
        return finish(SSwitchCommand{*t, value(*o, "group"), value(*o, "output"), true});
    }
    if (op == "move") {
        if (args.size() < 2)
            return bad("move: missing desktop");
        auto d = desktopNumber(args[1]);
        if (!d)
            return std::unexpected(d.error());
        auto o = options(args, 2, {"window", "slot", "output", "x", "y"}, {"follow"});
        if (!o)
            return std::unexpected(o.error());
        SMoveRequest request;
        request.desktop = *d;
        request.window = value(*o, "window");
        request.output = value(*o, "output");
        request.follow = o->flags.contains("follow");
        if (const auto slot = value(*o, "slot")) {
            request.slot = number<int>(*slot);
            if (!request.slot)
                return bad(std::format("slot '{}' is not a number", *slot));
        }
        for (const auto &[key, field] : {std::pair{"x", &request.x}, std::pair{"y", &request.y}}) {
            if (const auto v = value(*o, key)) {
                *field = number<double>(*v);
                if (!*field)
                    return bad(std::format("{} '{}' is not a number", key, *v));
            }
        }
        return finish(SMoveCommand{request});
    }
    if (op == "rename") {
        if (args.size() < 3)
            return bad("rename: usage rename <desktop> <name>");
        auto d = desktopNumber(args[1]);
        if (!d)
            return std::unexpected(d.error());
        // The name is the rest of the line, spaces included.
        auto rest = trim(text);
        rest.remove_prefix(rest.find(args[1]) + args[1].size());
        return finish(SRenameCommand{*d, std::string(trim(rest))});
    }
    if (op == "profile") {
        if (args.size() != 2)
            return bad("profile: usage profile <name|auto>");
        return finish(SProfileCommand{std::string(args[1])});
    }
    if (op == "focus") {
        auto o = options(args, 1, {"window"}, {});
        if (!o)
            return std::unexpected(o.error());
        const auto window = value(*o, "window");
        if (!window)
            return bad("focus: missing window=<address>");
        return finish(SFocusCommand{*window});
    }
    if (op == "swap") {
        auto o = options(args, 1, {"window", "with"}, {});
        if (!o)
            return std::unexpected(o.error());
        const auto window = value(*o, "window"), with = value(*o, "with");
        if (!window || !with)
            return bad("swap: usage swap window=<address> with=<address>");
        return finish(SSwapCommand{*window, *with});
    }
    if (op == "exec")
        return parseExecWords(text, args);
    if (op == "apply_rules") {
        auto o = options(args, 1, {"window"}, {});
        if (!o)
            return std::unexpected(o.error());
        return finish(SApplyRulesCommand{value(*o, "window")});
    }
    if (op == "create") {
        if (args.size() < 2)
            return finish(SCreateCommand{});
        // The name is the rest of the line, spaces included.
        auto rest = trim(text);
        rest.remove_prefix(rest.find(op) + op.size());
        return finish(SCreateCommand{std::string(trim(rest))});
    }
    if (op == "destroy") {
        if (args.size() > 2)
            return bad("destroy: usage destroy [<desktop>|current]");
        if (args.size() < 2 || args[1] == "current")
            return finish(SDestroyCommand{});
        auto d = desktopNumber(args[1]);
        if (!d)
            return std::unexpected(d.error());
        return finish(SDestroyCommand{*d});
    }
    if (op == "lid") {
        if (args.size() != 2)
            return bad("lid: usage lid <closed|open|auto>");
        return finish(SLidCommand{std::string(args[1])});
    }
    if (op == "session") {
        if (args.size() != 2)
            return bad("session: usage session <save|forget>");
        return finish(SSessionCommand{std::string(args[1])});
    }
    if (op == "layout") {
        if (args.size() != 2)
            return bad("layout: usage layout <edit|cancel>");
        return finish(SLayoutCommand{std::string(args[1])});
    }
    if (op == "scratchpad") {
        if (args.size() < 3)
            return bad("scratchpad: usage scratchpad toggle <name> | move <name> [window=<address>]");
        auto o = options(args, 3, {"window"}, {});
        if (!o)
            return std::unexpected(o.error());
        return finish(SScratchpadCommand{std::string(args[1]), std::string(args[2]),
                                         value(*o, "window")});
    }
    if (op == "sticky") {
        if (args.size() < 2)
            return bad("sticky: usage sticky <on|off|toggle> [window=<address>]");
        auto o = options(args, 2, {"window"}, {});
        if (!o)
            return std::unexpected(o.error());
        return finish(SStickyCommand{std::string(args[1]), value(*o, "window")});
    }
    if (op == "desktop") {
        if (args.size() < 3 || (args[2] != "set" && args[2] != "reset"))
            return bad("desktop: usage desktop <n|current> set <field>=<value>… | reset [<field>…]");
        SPropertiesCommand command;
        if (args[1] != "current") {
            auto d = desktopNumber(args[1]);
            if (!d)
                return std::unexpected(d.error());
            command.desktop = *d;
        }
        if (args[2] == "reset") {
            command.reset.emplace();
            for (size_t i = 3; i < args.size(); ++i)
                command.reset->emplace_back(args[i]);
            return finish(command);
        }
        for (size_t i = 3; i < args.size(); ++i) {
            const auto eq = args[i].find('=');
            if (eq == std::string_view::npos || eq == 0 || eq + 1 >= args[i].size())
                return bad(std::format("desktop: '{}' is not <field>=<value>", args[i]));
            if (auto ok = propertyFromText(command.set, args[i].substr(0, eq), args[i].substr(eq + 1));
                !ok)
                return std::unexpected(ok.error());
        }
        return finish(command);
    }
    return bad(std::format("unknown operation '{}'", op));
}

// ── JSON form ───────────────────────────────────────────────────────────────

Result<void> onlyFields(const json &j, std::initializer_list<std::string_view> allowed) {
    for (const auto &[key, _] : j.items())
        if (std::ranges::find(allowed, key) == allowed.end())
            return bad(std::format("unknown field '{}'", key));
    return {};
}

template <typename T>
Result<std::optional<T>> field(const json &j, const char *key) {
    if (!j.contains(key))
        return std::optional<T>{};
    const auto &v = j.at(key);
    if constexpr (std::is_same_v<T, std::string>) {
        if (v.is_string())
            return std::optional<T>{v.get<std::string>()};
        return bad(std::format("field '{}' must be a string", key));
    } else if constexpr (std::is_same_v<T, bool>) {
        if (v.is_boolean())
            return std::optional<T>{v.get<bool>()};
        return bad(std::format("field '{}' must be a boolean", key));
    } else if constexpr (std::is_same_v<T, int>) {
        if (v.is_number_integer())
            return std::optional<T>{v.get<int>()};
        return bad(std::format("field '{}' must be an integer", key));
    } else {
        if (v.is_number())
            return std::optional<T>{v.get<double>()};
        return bad(std::format("field '{}' must be a number", key));
    }
}

#define VDM_FIELD(var, type, j, key)                                                               \
    auto var##_ = field<type>(j, key);                                                             \
    if (!var##_)                                                                                   \
        return std::unexpected(var##_.error());                                                    \
    const auto var = *var##_;

template <typename T>
Result<T> required(const std::optional<T> &v, const char *key) {
    if (!v)
        return bad(std::format("missing field '{}'", key));
    return *v;
}

Result<SVdctlCommand> parseJson(std::string_view text) {
    const json j = json::parse(text, nullptr, /*allow_exceptions=*/false);
    if (j.is_discarded() || !j.is_object())
        return bad("not a JSON object");
    VDM_FIELD(op, std::string, j, "op");
    if (!op)
        return bad("missing field 'op'");

    if (*op == "switch") {
        if (auto ok = onlyFields(j, {"op", "desktop", "group", "output"}); !ok)
            return std::unexpected(ok.error());
        if (!j.contains("desktop"))
            return bad("missing field 'desktop'");
        const auto &d = j.at("desktop");
        Result<SDesktopTarget> t =
            d.is_number_integer() ? Result<SDesktopTarget>(SDesktopTarget::desktop(d.get<int>()))
            : d.is_string()       ? target(d.get<std::string>())
                                  : bad("field 'desktop' must be a number, \"next\", \"prev\" or \"last\"");
        if (!t || (d.is_string() && t->kind == SDesktopTarget::eKind::Number))
            return bad("field 'desktop' must be a number, \"next\", \"prev\" or \"last\"");
        VDM_FIELD(group, std::string, j, "group");
        VDM_FIELD(output, std::string, j, "output");
        return finish(SSwitchCommand{*t, group, output, true});
    }
    if (*op == "move") {
        if (auto ok =
                onlyFields(j, {"op", "desktop", "window", "slot", "output", "x", "y", "follow"});
            !ok)
            return std::unexpected(ok.error());
        VDM_FIELD(desktop, int, j, "desktop");
        VDM_FIELD(window, std::string, j, "window");
        VDM_FIELD(slot, int, j, "slot");
        VDM_FIELD(output, std::string, j, "output");
        VDM_FIELD(x, double, j, "x");
        VDM_FIELD(y, double, j, "y");
        VDM_FIELD(follow, bool, j, "follow");
        auto d = required(desktop, "desktop");
        if (!d)
            return std::unexpected(d.error());
        return finish(SMoveCommand{{*d, window, slot, output, x, y, follow.value_or(false)}});
    }
    if (*op == "rename") {
        if (auto ok = onlyFields(j, {"op", "desktop", "name"}); !ok)
            return std::unexpected(ok.error());
        VDM_FIELD(desktop, int, j, "desktop");
        VDM_FIELD(name, std::string, j, "name");
        auto d = required(desktop, "desktop");
        auto n = required(name, "name");
        if (!d || !n)
            return std::unexpected(!d ? d.error() : n.error());
        return finish(SRenameCommand{*d, *n});
    }
    if (*op == "profile") {
        if (auto ok = onlyFields(j, {"op", "name"}); !ok)
            return std::unexpected(ok.error());
        VDM_FIELD(name, std::string, j, "name");
        auto n = required(name, "name");
        if (!n)
            return std::unexpected(n.error());
        return finish(SProfileCommand{*n});
    }
    if (*op == "focus") {
        if (auto ok = onlyFields(j, {"op", "window"}); !ok)
            return std::unexpected(ok.error());
        VDM_FIELD(window, std::string, j, "window");
        auto w = required(window, "window");
        if (!w)
            return std::unexpected(w.error());
        return finish(SFocusCommand{*w});
    }
    if (*op == "swap") {
        if (auto ok = onlyFields(j, {"op", "window", "with"}); !ok)
            return std::unexpected(ok.error());
        VDM_FIELD(window, std::string, j, "window");
        VDM_FIELD(with, std::string, j, "with");
        auto w = required(window, "window");
        auto o = required(with, "with");
        if (!w || !o)
            return std::unexpected(!w ? w.error() : o.error());
        return finish(SSwapCommand{*w, *o});
    }
    if (*op == "exec") {
        if (auto ok = onlyFields(j, {"op", "command", "desktop", "slot", "output", "group",
                                     "follow"});
            !ok)
            return std::unexpected(ok.error());
        VDM_FIELD(command, std::string, j, "command");
        VDM_FIELD(desktop, int, j, "desktop");
        VDM_FIELD(slot, int, j, "slot");
        VDM_FIELD(output, std::string, j, "output");
        VDM_FIELD(group, std::string, j, "group");
        VDM_FIELD(follow, bool, j, "follow");
        auto c = required(command, "command");
        if (!c)
            return std::unexpected(c.error());
        SExecCommand exec{*c, desktop, {}, follow.value_or(false)};
        const auto slotText = slot ? std::optional<std::string>(std::to_string(*slot)) : std::nullopt;
        if (auto ok = setTarget(exec.target, slotText, output, group); !ok)
            return std::unexpected(ok.error());
        return finish(exec);
    }
    if (*op == "apply_rules") {
        if (auto ok = onlyFields(j, {"op", "window"}); !ok)
            return std::unexpected(ok.error());
        VDM_FIELD(window, std::string, j, "window");
        return finish(SApplyRulesCommand{window});
    }
    if (*op == "create") {
        if (auto ok = onlyFields(j, {"op", "name"}); !ok)
            return std::unexpected(ok.error());
        VDM_FIELD(name, std::string, j, "name");
        return finish(SCreateCommand{name});
    }
    if (*op == "destroy") {
        if (auto ok = onlyFields(j, {"op", "desktop"}); !ok)
            return std::unexpected(ok.error());
        if (!j.contains("desktop") || j.at("desktop") == "current")
            return finish(SDestroyCommand{});
        VDM_FIELD(desktop, int, j, "desktop");
        if (!desktop)
            return bad("field 'desktop' must be a number or \"current\"");
        return finish(SDestroyCommand{desktop});
    }
    if (*op == "lid") {
        if (auto ok = onlyFields(j, {"op", "state"}); !ok)
            return std::unexpected(ok.error());
        VDM_FIELD(state, std::string, j, "state");
        auto st = required(state, "state");
        if (!st)
            return std::unexpected(st.error());
        return finish(SLidCommand{*st});
    }
    if (*op == "session") {
        if (auto ok = onlyFields(j, {"op", "action"}); !ok)
            return std::unexpected(ok.error());
        VDM_FIELD(action, std::string, j, "action");
        auto a = required(action, "action");
        if (!a)
            return std::unexpected(a.error());
        return finish(SSessionCommand{*a});
    }
    if (*op == "layout") {
        if (auto ok = onlyFields(j, {"op", "action"}); !ok)
            return std::unexpected(ok.error());
        VDM_FIELD(action, std::string, j, "action");
        auto a = required(action, "action");
        if (!a)
            return std::unexpected(a.error());
        return finish(SLayoutCommand{*a});
    }
    if (*op == "scratchpad") {
        if (auto ok = onlyFields(j, {"op", "action", "name", "window"}); !ok)
            return std::unexpected(ok.error());
        VDM_FIELD(action, std::string, j, "action");
        VDM_FIELD(name, std::string, j, "name");
        VDM_FIELD(window, std::string, j, "window");
        auto a = required(action, "action");
        if (!a)
            return std::unexpected(a.error());
        auto n = required(name, "name");
        if (!n)
            return std::unexpected(n.error());
        return finish(SScratchpadCommand{*a, *n, window});
    }
    if (*op == "sticky") {
        if (auto ok = onlyFields(j, {"op", "action", "window"}); !ok)
            return std::unexpected(ok.error());
        VDM_FIELD(action, std::string, j, "action");
        VDM_FIELD(window, std::string, j, "window");
        auto a = required(action, "action");
        if (!a)
            return std::unexpected(a.error());
        return finish(SStickyCommand{*a, window});
    }
    if (*op == "desktop") {
        if (auto ok = onlyFields(j, {"op", "desktop", "set", "reset"}); !ok)
            return std::unexpected(ok.error());
        SPropertiesCommand command;
        if (j.contains("desktop") && j.at("desktop") != "current") {
            VDM_FIELD(desktop, int, j, "desktop");
            if (!desktop)
                return bad("field 'desktop' must be a number or \"current\"");
            command.desktop = desktop;
        }
        if (j.contains("set") == j.contains("reset"))
            return bad("give either 'set' or 'reset'");
        if (j.contains("reset")) {
            if (!j.at("reset").is_array())
                return bad("field 'reset' must be an array of field names");
            command.reset.emplace();
            for (const auto &f : j.at("reset")) {
                if (!f.is_string())
                    return bad("field 'reset' must be an array of field names");
                command.reset->push_back(f.get<std::string>());
            }
            return finish(command);
        }
        const auto &set = j.at("set");
        if (!set.is_object())
            return bad("field 'set' must be an object");
        auto properties = propertiesFromJson(set.dump());
        if (!properties)
            return bad("desktop: set: " + properties.error());
        command.set = std::move(*properties);
        return finish(command);
    }
    return bad(std::format("unknown operation '{}'", *op));
}

#undef VDM_FIELD

} // namespace

std::string formatOk(bool asJson, uint64_t seq, bool queued, std::optional<int> desktop) {
    if (!asJson)
        return queued ? "ok (queued)\n" : desktop ? std::format("ok {}\n", *desktop) : "ok\n";
    json j{{"ok", true}, {"seq", seq}};
    if (queued)
        j["queued"] = true;
    if (desktop)
        j["desktop"] = *desktop;
    return j.dump();
}

std::string formatError(bool asJson, const SError &error) {
    if (!asJson)
        return std::format("error: {}\n", error.message);
    return json{{"error", error.message}, {"code", errorCodeName(error.code)}}.dump();
}

Result<SVdctlCommand> parseVdctl(std::string_view args) {
    args = trim(args);
    if (args.starts_with('{'))
        return parseJson(args);
    return parseWords(args);
}

} // namespace VDM
