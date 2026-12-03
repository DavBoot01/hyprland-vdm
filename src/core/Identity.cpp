#include "core/Identity.hpp"

#include "core/DesktopModel.hpp"

#include <algorithm>
#include <cctype>
#include <format>
#include <map>

namespace VDM {

namespace {

std::string_view trim(std::string_view s) {
    const auto first = s.find_first_not_of(" \t");
    if (first == std::string_view::npos)
        return {};
    return s.substr(first, s.find_last_not_of(" \t") - first + 1);
}

bool fieldMatches(const std::optional<std::string> &wanted, std::string_view actual) {
    return !wanted || trim(*wanted) == trim(actual);
}

} // namespace

std::optional<std::string> SIdentities::declarationOf(std::string_view connector) const {
    for (const auto &[c, d] : matches)
        if (c == connector)
            return d;
    return std::nullopt;
}

std::optional<std::string> SIdentities::connectorOf(std::string_view declaration) const {
    for (const auto &[c, d] : matches)
        if (d == declaration)
            return c;
    return std::nullopt;
}

namespace {

/** @brief A Lua string literal. */
std::string luaQuote(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\')
            out.push_back('\\');
        if (c == '\n') {
            out += "\\n";
            continue;
        }
        out.push_back(c);
    }
    return out + "\"";
}

} // namespace

std::string identifyLine(const SConnectedOutput &output, const std::optional<std::string> &name) {
    std::string id = name.value_or("");
    if (id.empty()) {
        for (const char c : output.connector)
            id.push_back(std::isalnum(static_cast<unsigned char>(c))
                             ? static_cast<char>(std::tolower(static_cast<unsigned char>(c)))
                             : '_');
    }
    std::vector<std::string> fields;
    for (const auto &[key, value] :
         {std::pair{"make", trim(output.make)}, std::pair{"model", trim(output.model)},
          std::pair{"serial", trim(output.serial)}})
        if (!value.empty())
            fields.push_back(std::format("{} = {}", key, luaQuote(value)));
    if (fields.empty())
        fields.push_back(std::format("connector = {}", luaQuote(output.connector)));
    std::string spec;
    for (const auto &f : fields)
        spec += (spec.empty() ? "" : ", ") + f;
    return std::format("vdm.output({}, {{ {} }})", luaQuote(id), spec);
}

std::string displayIdentity(const SConnectedOutput &output,
                            const std::optional<std::string> &declaration) {
    if (declaration)
        return *declaration;
    if (const auto serial = trim(output.serial); !serial.empty()) {
        std::string id;
        for (const auto field : {trim(output.make), trim(output.model), serial})
            if (!field.empty())
                id += (id.empty() ? "" : " ") + std::string(field);
        return id;
    }
    return output.connector;
}

bool selects(const SOutputDecl &declaration, const SConnectedOutput &output) {
    if (declaration.connector)
        return *declaration.connector == output.connector;
    if (!declaration.usesEdid())
        return false;
    return fieldMatches(declaration.make, output.make) &&
           fieldMatches(declaration.model, output.model) &&
           fieldMatches(declaration.serial, output.serial);
}

int specificity(const SOutputDecl &declaration) {
    if (declaration.connector)
        return 4;
    return int(declaration.make.has_value()) + int(declaration.model.has_value()) +
           int(declaration.serial.has_value());
}

SIdentities resolveIdentities(const std::vector<SConnectedOutput> &connected,
                              const std::vector<SOutputDecl> &declarations) {
    SIdentities result;

    // Each output's best declaration.
    std::map<std::string, std::vector<std::string>, std::less<>> claimants; // decl → connectors
    for (const auto &output : connected) {
        const SOutputDecl *best = nullptr;
        bool tie = false;
        for (const auto &declaration : declarations) {
            if (!selects(declaration, output))
                continue;
            if (!best || specificity(declaration) > specificity(*best)) {
                best = &declaration;
                tie = false;
            } else if (specificity(declaration) == specificity(*best)) {
                tie = true; // earlier declaration kept
            }
        }
        if (!best)
            continue;
        if (tie)
            result.warnings.push_back(std::format(
                "{} matches several outputs declared equally precisely; using '{}', the first "
                "declared",
                output.connector, best->name));
        claimants[best->name].push_back(output.connector);
    }

    // A declaration taken by several outputs (twins without serial) goes to the first
    // connector in natural order.
    for (auto &[declaration, connectors] : claimants) {
        std::ranges::sort(connectors, naturalLess);
        result.matches.emplace_back(connectors.front(), declaration);
        if (connectors.size() > 1) {
            std::string others;
            for (size_t i = 1; i < connectors.size(); ++i)
                others += (i > 1 ? ", " : "") + connectors[i];
            result.warnings.push_back(std::format(
                "'{}' matches {} and {}: {} takes it, the others are treated as unknown "
                "(add a serial to tell them apart)",
                declaration, connectors.front(), others, connectors.front()));
        }
    }

    // Report matches in connection order.
    std::ranges::sort(result.matches, [&](const auto &a, const auto &b) {
        const auto pos = [&](const std::string &c) {
            return std::ranges::find(connected, c, &SConnectedOutput::connector) -
                   connected.begin();
        };
        return pos(a.first) < pos(b.first);
    });
    return result;
}

} // namespace VDM
