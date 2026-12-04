// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <tl/expected.hpp>

#include <string>
#include <utility>

namespace opus {

/// Broad failure categories. Callers branch on these; the message is for logs.
enum class ErrorCode {
    Unknown,
    InvalidArgument,
    NotFound,
    IoError,
    Unsupported,
    Corrupt,
    DeviceUnavailable,
    Cancelled,
};

/// An expected, recoverable failure. Messages are English and never shown to users as-is.
struct Error {
    ErrorCode code = ErrorCode::Unknown;
    std::string message;
};

/// Return type for operations that can fail in an expected way. See CODING_STANDARDS §2.5.
template <typename T>
using Result = tl::expected<T, Error>;

/// Convenience for `return makeError(ErrorCode::NotFound, "...")`.
[[nodiscard]] inline tl::unexpected<Error> makeError(ErrorCode code, std::string message) {
    return tl::unexpected<Error>(Error{code, std::move(message)});
}

} // namespace opus
