// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace opus::app::platform {

/// Milliseconds since the operating system created this process, or a negative value when the
/// platform cannot tell. Used to measure real cold-start time, loader work included.
/// [thread: any]
[[nodiscard]] double millisecondsSinceProcessStart() noexcept;

} // namespace opus::app::platform
