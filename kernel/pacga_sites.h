// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <vector>

namespace idroid::isa_compat {

inline constexpr bool is_pacga(uint32_t insn) {
  return (insn & 0xffe0fc00u) == 0x9ac03000u;
}

// An ARM64 UDF immediate reserved by the guest translator. The word alone
// never authorizes emulation. Only locations in the current image qualify.
inline constexpr uint32_t kPacgaUdf = 0x00004741u;

struct PacgaSite {
  uint64_t pc;
  uint32_t insn;
};
using PacgaSites = std::vector<PacgaSite>;

// The loader publishes before entering the guest, with no guest workers running.
// exec can preserve the shared cache, but must discard the old executable.
void reset_pacga_sites(bool keep_cache);
void publish_pacga_sites(PacgaSites sites, bool shared_cache);
uint32_t original_pacga(uint64_t pc);

}  // namespace idroid::isa_compat
