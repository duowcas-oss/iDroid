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
  bool core_foundation = false;
};
using PacgaSites = std::vector<PacgaSite>;

// The loader publishes before entering the guest, with no guest workers running.
// exec can preserve the shared cache, but must discard the old executable.
void reset_pacga_sites(bool keep_cache);
void publish_pacga_sites(PacgaSites sites, bool shared_cache);
const PacgaSite* translated_pacga(uint64_t pc);
void note_pacga_execution(const PacgaSite& site);
bool core_foundation_pacga_executed();

}  // namespace idroid::isa_compat
