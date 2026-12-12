// SPDX-License-Identifier: GPL-3.0-or-later

#include "pacga_probe.h"

#include <pthread.h>
#include <sys/auxv.h>

#include <array>
#include <cerrno>
#include <cstdint>
#include <new>

#include "log.h"

namespace idroid::isa_compat {
namespace {

// Use one instruction site on every thread. The destination must be distinct
// from both operands, and its low bits start nonzero to detect a missing write.
__attribute__((noinline)) uint64_t sample(uint64_t value, uint64_t modifier, uint64_t dest) {
  asm volatile(".arch_extension pauth\n\tpacga %0, %1, %2"
               : "+&r"(dest) : "r"(value), "r"(modifier));
  return dest;
}

struct Reading {
  std::array<uint64_t, 3> codes;
  bool format = true;
  bool repeat = true;
};

Reading measure() {
  // Fixed, synthetic inputs only. Vary each operand independently.
  Reading r{};
  for (size_t i = 0; i < r.codes.size(); ++i) {
    const uint64_t value = i == 1 ? 0x100000011ull : 17;
    const uint64_t modifier = i == 2 ? 0x10000001full : 31;
    const auto a = sample(value, modifier, 1);
    const auto b = sample(value, modifier, 2);
    // The Arm PACGA result occupies the upper 32 bits. A constant response
    // to all inputs is also insufficient evidence of a working instruction.
    if (static_cast<uint32_t>(a | b)) r.format = false;
    if (a != b) r.repeat = false;
    r.codes[i] = a;
  }
  if (r.codes[0] == r.codes[1] && r.codes[0] == r.codes[2]) r.format = false;
  return r;
}

void* worker(void*) {
  // Returning an owned result avoids a dangling pointer to the caller's
  // stack even if pthread_join fails.
  return new (std::nothrow) Reading(measure());
}

PacgaStatus untested(PacgaStatus status) {
  logf("ikernel: PACGA probe status=%s format=untested repeat=untested cross_thread=untested",
       status == PacgaStatus::kAbsent ? "absent" : "unavailable");
  return status;
}

}  // namespace

PacgaStatus probe_pacga() {
  errno = 0;
  const auto hw = getauxval(AT_HWCAP);
  if (!hw && errno) return untested(PacgaStatus::kUnavailable);
  if (!(hw & HWCAP_PACG)) return untested(PacgaStatus::kAbsent);

  const Reading before = measure();
  Reading others[2];
  for (auto& other : others) {
    pthread_t thread;
    void* result = nullptr;
    if (pthread_create(&thread, nullptr, worker, nullptr) != 0 ||
        pthread_join(thread, &result) != 0 || !result) return untested(PacgaStatus::kUnavailable);
    auto* reading = static_cast<Reading*>(result);
    other = *reading;
    delete reading;
  }
  const Reading after = measure();
  bool format = before.format && after.format;
  bool repeat = before.repeat && after.repeat && before.codes == after.codes;
  bool cross = true;
  for (const auto& other : others) {
    format &= other.format;
    repeat &= other.repeat;
    cross &= before.codes == other.codes;
  }
  // Cross-thread comparisons require a valid and stable reference. Never
  // print computed values, even where only one of the comparisons failed.
  const bool valid = format && repeat;
  const bool ok = valid && cross;
  logf("ikernel: PACGA probe status=%s format=%s repeat=%s cross_thread=%s",
       ok ? "coherent" : "mismatch", format ? "ok" : "mismatch", repeat ? "ok" : "mismatch",
       !valid ? "untested" : cross ? "ok" : "mismatch");
  return ok ? PacgaStatus::kCoherent : PacgaStatus::kMismatch;
}

}  // namespace idroid::isa_compat
