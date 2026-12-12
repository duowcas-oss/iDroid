// SPDX-License-Identifier: GPL-3.0-or-later

#include "pacga_sites.h"

#include <algorithm>

#include "isa_compat.h"
#include "log.h"
#include "vm.h"

namespace idroid::isa_compat {
namespace {

PacgaSites cache, program;

// Signal path: the tables are immutable throughout execution, including in
// fork children. No allocations, locks, file reads or access to guest metadata.
uint32_t find(const PacgaSites& sites, uint64_t pc) {
  auto it = std::lower_bound(sites.begin(), sites.end(), pc,
                             [](const PacgaSite& site, uint64_t p) { return site.pc < p; });
  return it != sites.end() && it->pc == pc ? it->insn : 0;
}

}  // namespace

void reset_pacga_sites(bool keep_cache) {
  program.clear();
  if (!keep_cache) cache.clear();
}

void publish_pacga_sites(PacgaSites sites, bool shared_cache) {
  if (sites.empty()) return;
  if (!translate_pacga()) fatal("unexpected guest PACGA translation");
  auto& table = shared_cache ? cache : program;
  for (auto site : sites) {
    if ((site.pc & 3) || !vm::range_in_guest(site.pc, 4) || !is_pacga(site.insn))
      fatal("invalid guest PACGA site");
  }
  table.insert(table.end(), sites.begin(), sites.end());
  std::sort(table.begin(), table.end(), [](const PacgaSite& a, const PacgaSite& b) {
    return a.pc < b.pc;
  });
  for (size_t i = 1; i < table.size(); ++i)
    if (table[i - 1].pc == table[i].pc && table[i - 1].insn != table[i].insn)
      fatal("inconsistent guest PACGA sites");
}

uint32_t original_pacga(uint64_t pc) {
  uint32_t word = find(program, pc);
  return word ? word : find(cache, pc);
}

}  // namespace idroid::isa_compat
