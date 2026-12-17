// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// What the root helper and the GUI have to agree on.
namespace helper {

/// Mirror ranking takes no arguments from the caller.
inline constexpr char kRateMirrors[] = "/usr/bin/cachyos-rate-mirrors";

/// Printed immediately before attempting to start a command. Its absence on
/// exit 126 or 127 distinguishes refused authorization from a command failure.
inline constexpr char kStarted[] = "cachyos-pi-helper: running ";

}  // namespace helper
