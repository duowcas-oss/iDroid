// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

namespace idroid::isa_compat {

enum class PacgaStatus { kAbsent, kCoherent, kMismatch, kUnavailable };

// Run once before guest startup. kUnavailable means that the test could
// not establish compatibility, not that the instruction is absent.
PacgaStatus probe_pacga();

// Share the same observation between an optional scheduling trial and
// instruction selection. Never probe a second time with a narrower affinity.
inline PacgaStatus startup_pacga() {
  static const auto status = probe_pacga();
  return status;
}

}  // namespace idroid::isa_compat
