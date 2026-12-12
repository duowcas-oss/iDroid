// SPDX-License-Identifier: GPL-3.0-or-later

#include "pacga_sites.h"

#include <algorithm>
#include <atomic>

#include "isa_compat.h"
#include "loader.h"
#include "log.h"
#include "vm.h"

namespace idroid::isa_compat {
namespace {

PacgaSites cache, program;
std::atomic_flag cf_executed = ATOMIC_FLAG_INIT;
std::atomic_flag any_executed = ATOMIC_FLAG_INIT;

// Signal path: the tables are immutable throughout execution, including in
// fork children. No allocations, locks, file reads or access to guest metadata.
const PacgaSite* find(const PacgaSites& sites, uint64_t pc) {
  auto it = std::lower_bound(sites.begin(), sites.end(), pc,
                             [](const PacgaSite& site, uint64_t p) { return site.pc < p; });
  return it != sites.end() && it->pc == pc ? &*it : nullptr;
}

}  // namespace

void reset_pacga_sites(bool keep_cache) {
  cf_executed.clear(std::memory_order_relaxed);
  any_executed.clear(std::memory_order_relaxed);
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

const PacgaSite* translated_pacga(uint64_t pc) {
  const auto* site = find(program, pc);
  return site ? site : find(cache, pc);
}

bool core_foundation_pacga_executed() {
  return cf_executed.test(std::memory_order_relaxed);
}

// Signal path. Only record a completed instruction, not its PC, inputs or result.
void note_pacga_execution(const PacgaSite& site) {
  if (log_on(Log::kMissing) && !any_executed.test(std::memory_order_relaxed) &&
      !any_executed.test_and_set(std::memory_order_relaxed)) {
    uint64_t offset;
    const char* program = loader::program_location(site.pc, &offset);
    logf("ikernel: PACGA first execution=%s", program ? program : site.core_foundation ? "CoreFoundation" : "cache");
  }
  if (site.core_foundation && !core_foundation_pacga_executed() &&
      !cf_executed.test_and_set(std::memory_order_relaxed))
    ILOG(kMissing, "ikernel: PACGA CoreFoundation executed");
}

}  // namespace idroid::isa_compat
