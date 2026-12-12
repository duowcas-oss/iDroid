// SPDX-License-Identifier: GPL-3.0-or-later

#include "cpu.h"

#include <sched.h>
#include <sys/auxv.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <vector>

#include "log.h"

namespace idroid::cpu {
namespace {

Topology boot{1, 1, false, false};

bool pin(const char* request, cpu_set_t& allowed) {
  unsigned cpu = 0;
  if (strcmp(request, "first") == 0) {
    while (cpu < CPU_SETSIZE && !CPU_ISSET(cpu, &allowed)) ++cpu;
  } else {
    const char* end = request + strlen(request);
    auto parsed = std::from_chars(request, end, cpu);
    if (parsed.ec != std::errc{} || parsed.ptr != end || cpu >= CPU_SETSIZE) {
      logf("ikernel: invalid CPU for --single-cpu: %s", request);
      return false;
    }
  }
  if (cpu >= CPU_SETSIZE || !CPU_ISSET(cpu, &allowed)) {
    logf("ikernel: requested host CPU is outside the allowed set: %s", request);
    return false;
  }
  cpu_set_t selected{};
  CPU_SET(cpu, &selected);
  if (sched_setaffinity(0, sizeof selected, &selected) != 0) {
    logf("ikernel: cannot set host CPU affinity to %u: %s", cpu, strerror(errno));
    return false;
  }
  cpu_set_t effective{};
  if (sched_getaffinity(0, sizeof effective, &effective) != 0 ||
      !CPU_EQUAL(&selected, &effective)) {
    logf("ikernel: could not verify host CPU affinity for CPU %u", cpu);
    return false;
  }
  allowed = effective;
  logf("ikernel: host CPU affinity set to %u", cpu);
  return true;
}

// Linux sysfs formats sibling sets as lists like "0-1,4,6-7". A cpuset can
// give the app just one thread on a core, or sparse nonzero CPU numbers.
bool siblings(int id, cpu_set_t& mask) {
  char path[128], line[4096];
  FILE* file = nullptr;
  for (auto name : {"core_cpus_list", "thread_siblings_list"}) {
    snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/topology/%s", id, name);
    if ((file = fopen(path, "re"))) break;
  }
  if (!file) return false;
  const bool read = fgets(line, sizeof line, file) != nullptr;
  fclose(file);
  if (!read) return false;
  const char* end = strchr(line, '\n');
  if (!end) return false;  // missing or truncated list
  const char* p = line;
  auto number = [&](unsigned& n) {
    auto result = std::from_chars(p, end, n);
    p = result.ptr;
    return result.ec == std::errc{} && n < CPU_SETSIZE;
  };
  for (;;) {
    unsigned first;
    if (!number(first)) return false;
    unsigned last = first;
    if (p != end && *p == '-') {
      ++p;
      if (!number(last) || last < first) return false;
    }
    for (unsigned i = first; i <= last; ++i) CPU_SET(i, &mask);
    if (p == end) return CPU_ISSET(id, &mask);
    if (*p++ != ',') return false;
  }
}

// Do not assume a Kirin core/thread ratio. Only collapse SMT siblings when
// every allowed CPU reports a consistent, non-overlapping partition.
int count_cores(const cpu_set_t& allowed) {
  std::vector<cpu_set_t> cores;
  for (int i = 0; i < CPU_SETSIZE; ++i) {
    if (!CPU_ISSET(i, &allowed)) continue;
    cpu_set_t all{}, group{};
    if (!siblings(i, all)) return 0;
    CPU_AND(&group, &all, &allowed);
    bool seen = false;
    for (const auto& core : cores) {
      cpu_set_t overlap{};
      CPU_AND(&overlap, &core, &group);
      if (!CPU_COUNT(&overlap)) continue;
      if (!CPU_EQUAL(&group, &core)) return 0;
      seen = true;
      break;
    }
    if (!seen) cores.push_back(group);
  }
  return static_cast<int>(cores.size());
}

}  // namespace

bool init(const char* single_cpu) {
  cpu_set_t allowed{};
  const bool have_mask = sched_getaffinity(0, sizeof allowed, &allowed) == 0 && CPU_COUNT(&allowed);
  if (single_cpu) {
    if (!have_mask) {
      logf("ikernel: cannot read host CPU affinity for --single-cpu");
      return false;
    }
    if (!pin(single_cpu, allowed)) return false;
  }
  // The commpage carries the CPU count in one byte. Never advertise zero or
  // wrap a large host's count, even when the scheduler query is unavailable.
  const long count = have_mask ? CPU_COUNT(&allowed) : sysconf(_SC_NPROCESSORS_ONLN);
  const int logical = static_cast<int>(std::clamp(count, 1L, 255L));
  const int cores = have_mask && count == logical && count > 1 ? count_cores(allowed) : 0;
  const auto hw = getauxval(AT_HWCAP);
  boot = {logical, cores ? cores : logical, bool(hw & HWCAP_ATOMICS), bool(hw & HWCAP_CRC32)};
  logf("ikernel: guest CPUs logical=%d physical=%d source=%s cores=%s lse=%d crc32=%d",
       boot.logical, boot.physical, have_mask ? "affinity" : "online",
       cores ? "sysfs" : "logical", boot.lse, boot.crc32);
  return true;
}

const Topology& get() { return boot; }

}  // namespace idroid::cpu
