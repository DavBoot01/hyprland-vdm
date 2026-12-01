#pragma once

/**
 * @file Result.hpp
 * @brief Outcome of an operation, with the error codes of the client interface.
 */

#include <expected>
#include <string>
#include <string_view>

namespace VDM {

/** @brief Error codes shared by Lua functions, vdctl answers and vdm.notice events. */
enum class eErrorCode { BadArgument, NotFound, NotApplicable, NotReady, Internal };

/** @brief Wire name of a code: "bad_argument", "not_found", … */
constexpr std::string_view errorCodeName(eErrorCode code) {
    switch (code) {
    case eErrorCode::BadArgument:
        return "bad_argument";
    case eErrorCode::NotFound:
        return "not_found";
    case eErrorCode::NotApplicable:
        return "not_applicable";
    case eErrorCode::NotReady:
        return "not_ready";
    case eErrorCode::Internal:
        return "internal";
    }
    return "internal";
}

struct SError {
    eErrorCode code = eErrorCode::Internal;
    std::string message;
};

template <typename T>
using Result = std::expected<T, SError>;

/** @brief Shorthand for returning an error: `return fail(eErrorCode::NotFound, "…");` */
inline std::unexpected<SError> fail(eErrorCode code, std::string message) {
    return std::unexpected(SError{code, std::move(message)});
}

} // namespace VDM
