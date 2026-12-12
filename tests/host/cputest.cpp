// SPDX-License-Identifier: GPL-3.0-or-later
// Run cputest [first|N] in a full or restricted host cpuset. Exercise the same
// guest-visible interfaces as a new process and again after narrowing a child.
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <array>

#include "commpage.h"
#include "cpu.h"
#include "gen/mig_names.inc"
#include "gen/trap_names.inc"
#include "isa_compat.h"
#include "log.h"
#include "mig.h"
#include "pacga_sites.h"
#include "proc.h"
#include "shm.h"
#include "trap.h"
#include "vm.h"

namespace {
using namespace idroid;

int failures;
void check(bool pass, const char* label) {
  if (!pass) {
    fprintf(stderr, "FAIL %s\n", label);
    ++failures;
  }
}

int first_cpu(const cpu_set_t& mask) {
  for (int i = 0; i < CPU_SETSIZE; ++i)
    if (CPU_ISSET(i, &mask)) return i;
  return -1;
}

// The X6 log reports PACG. Compare a fixed input in the *same* process, without
// changing any keys or exposing the computed value. A pass tests repeatability
// only. It cannot establish why a particular guest object was rejected.
__attribute__((noinline)) uint64_t sample_code() {
  uint64_t result = 1;
  asm volatile(".arch_extension pauth\n\tpacga %0, %1, %2"
               : "+&r"(result) : "r"(uint64_t{17}), "r"(uint64_t{31}));
  return result;
}

uint64_t frequency() {
  uint64_t hz;
  asm volatile("mrs %0, cntfrq_el0" : "=r"(hz));
  return hz;
}

struct Repeatability {
  cpu_set_t allowed;
  bool pacg = (getauxval(AT_HWCAP) & HWCAP_PACG) != 0;
  uint64_t reference = pacg ? sample_code() : 0;
  uint64_t hz = frequency();
  int tested = 0;
  bool code_ok = true, counter_ok = true;
};

void* visit_cpus(void* data) {
  auto& test = *static_cast<Repeatability*>(data);
  for (int i = 0; i < CPU_SETSIZE; ++i) {
    if (!CPU_ISSET(i, &test.allowed)) continue;
    cpu_set_t one{};
    CPU_SET(i, &one);
    if (sched_setaffinity(0, sizeof one, &one) || sched_getcpu() != i) continue;
    ++test.tested;
    if (frequency() != test.hz || !test.hz) test.counter_ok = false;
    if (test.pacg && sample_code() != test.reference) test.code_ok = false;
  }
  return nullptr;
}

bool check_cpus(const cpu_set_t& allowed) {
  Repeatability test{allowed};
  pthread_t thread;
  // Restrict this short-lived worker only. Leave the main thread and fork test alone.
  if (pthread_create(&thread, nullptr, visit_cpus, &test) || pthread_join(thread, nullptr)) {
    fputs("FAIL CPU test worker\n", stderr);
    exit(2);
  }
  const int count = CPU_COUNT(&allowed);
  printf("CPU consistency tested=%d allowed=%d counter=%s pacga=%s\n", test.tested, count,
         test.counter_ok ? "ok" : "mismatch", !test.pacg ? "unavailable" : test.code_ok ? "ok" : "mismatch");
  // Mobile CPU sets may change after the initial read. Report incomplete
  // coverage separately from a calculation failure. A pinned CPU must run.
  check(test.tested > 0, "worker could not visit an allowed CPU");
  check(test.counter_ok, "counter frequency differs between CPUs");
  return test.code_ok;
}

// A three-instruction function in our own guest VM. Use the test process's
// signal stack, since these are ordinary pthreads, then dispatch through the
// production ARM64 decoder. No guest files or app permissions are needed.
using Function = uint64_t (*)(uint64_t, uint64_t);
using Results = std::array<uint64_t, 5>;
Function guest;

void on_ill(int, siginfo_t* info, void* context) {
  auto* uc = static_cast<ucontext_t*>(context);
  if (info->si_code == ILL_ILLOPC && uc->uc_mcontext.pc == reinterpret_cast<uint64_t>(guest) &&
      isa_compat::emulate(uc)) return;
  _exit(3);
}

Results values() {
  return {guest(17, 31), guest(0x100000011ull, 31), guest(17, 0x10000001full),
          guest(0xaaaaaaaa55555555ull, 0x51515151ull), guest(17, 31)};
}

void* measure_guest(void* p) {
  *static_cast<Results*>(p) = values();
  return nullptr;
}

bool check_guest() {
  uint64_t pc = 0;
  if (vm::map_anon(&pc, vm::kPage, 0, 1, PROT_READ | PROT_WRITE)) return false;
  // pacga x2,x0,x1 / mov x0,x2 / ret. The instruction is never replaced
  // with a constant. Hardware and software must both use both operands.
  uint32_t code[] = {0x9ac13002, 0xaa0203e0, 0xd65f03c0};
  if (isa_compat::translate_pacga()) {
    isa_compat::publish_pacga_sites({{pc, code[0]}}, false);
    code[0] = isa_compat::kPacgaUdf;
  }
  auto* page = reinterpret_cast<char*>(pc);
  memcpy(page, code, sizeof code);
  __builtin___clear_cache(page, page + sizeof code);
  if (mprotect(page, vm::kPage, PROT_READ | PROT_EXEC) != 0) return false;
  guest = reinterpret_cast<Function>(pc);
  struct sigaction handler{}, saved{};
  handler.sa_sigaction = on_ill;
  handler.sa_flags = SA_SIGINFO;
  sigemptyset(&handler.sa_mask);
  if (sigaction(SIGILL, &handler, &saved) != 0) return false;
  const auto reference = values();
  bool threads = true;
  for (int i = 0; i < 2; ++i) {
    pthread_t thread;
    Results other{};
    if (pthread_create(&thread, nullptr, measure_guest, &other) || pthread_join(thread, nullptr))
      _exit(2);
    threads &= other == reference;
  }
  threads &= reference == values();
  const pid_t child = fork();
  if (child == 0) _exit(values() == reference ? 0 : 1);
  int status = 0;
  bool inherited = child > 0 && waitpid(child, &status, 0) == child &&
                   WIFEXITED(status) && WEXITSTATUS(status) == 0;
  bool inputs = reference[0] == reference[4] && reference[0] != reference[1] &&
                reference[0] != reference[2] && reference[0] != reference[3];
  bool layout = true;
  for (uint64_t value : reference) layout &= static_cast<uint32_t>(value) == 0;
  if (sigaction(SIGILL, &saved, nullptr)) return false;
  isa_compat::reset_pacga_sites(false);
  vm::release(pc, vm::kPage);
  auto word = [](bool pass) { return pass ? "ok" : "failed"; };
  printf("guest PACGA threads=%s fork=%s inputs=%s layout=%s\n", word(threads), word(inherited),
         word(inputs), word(layout));
  return threads && inherited && inputs && layout;
}

struct Memory {
  char name[64];
  uint64_t value, length;
};

void check_interfaces(Memory* mem, int logical, int physical) {
  const auto hw = getauxval(AT_HWCAP);
  const bool lse = hw & HWCAP_ATOMICS, crc32 = hw & HWCAP_CRC32;
  trap::Ctx context{};
  auto query = [&](const char* name, int expected, size_t width = 4) {
    snprintf(mem->name, sizeof mem->name, "%s", name);
    mem->length = sizeof mem->value;
    mem->value = 0;
    uint64_t args[] = {reinterpret_cast<uint64_t>(mem->name), strlen(mem->name),
                       reinterpret_cast<uint64_t>(&mem->value), reinterpret_cast<uint64_t>(&mem->length), 0, 0};
    int err = trap::bsd(context, gen::B_sysctlbyname, args).err;
    if (err || mem->length != width || mem->value != static_cast<uint64_t>(expected)) {
      fprintf(stderr, "FAIL %s: expected %d/%zu bytes, got %llu/%llu bytes err=%d\n", name, expected,
              width, (unsigned long long)mem->value, (unsigned long long)mem->length, err);
      ++failures;
    }
  };
  for (auto name : {"hw.ncpu", "hw.availcpu", "hw.activecpu", "hw.logicalcpu", "hw.logicalcpu_max",
                    "hw.perflevel0.logicalcpu", "hw.perflevel0.logicalcpu_max"})
    query(name, logical);
  for (auto name : {"hw.physicalcpu", "hw.physicalcpu_max", "hw.perflevel0.physicalcpu",
                    "hw.perflevel0.physicalcpu_max"})
    query(name, physical);
  query("hw.cachelinesize", 64, 8);
  query("hw.optional.arm.FEAT_LSE", lse);
  query("hw.optional.armv8_crc32", crc32);

  // host_info wire layout from kernel/mig.cpp: NDR, HOST_BASIC_INFO, count.
  const uint32_t body[] = {0, 1, 1, 12};
  mig::Request rq{};
  rq.id = gen::MIG_host_info;
  rq.size = 24 + sizeof body;
  rq.body = reinterpret_cast<const uint8_t*>(body);
  uint32_t reply[24]{}, size = 0;
  uint64_t notifier = 0;
  bool ok = mig::parse(rq) && !mig::serve(context, mig::Kobj::kHost, rq, reinterpret_cast<uint8_t*>(reply),
                                         sizeof reply, &size, &notifier);
  check(ok && size == 88 && reply[8] == 0 && reply[9] == 12, "HOST_BASIC_INFO reply");
  const auto* info = reply + 10;  // header, NDR, RetCode and count
  for (int i : {0, 1, 8, 9}) check(info[i] == unsigned(logical), "HOST_BASIC_INFO logical");
  for (int i : {6, 7}) check(info[i] == unsigned(physical), "HOST_BASIC_INFO physical");

  // Rebuild on each invocation to catch a fresh read of the child's affinity.
  // Offsets and capability bits follow kernel/commpage.cpp.
  commpage::install();
  for (auto addr : {vm::kCommpage, vm::kCommpageRo}) {
    auto* p = reinterpret_cast<const uint8_t*>(addr);
    uint64_t caps;
    uint32_t caps32;
    uint16_t cache;
    memcpy(&caps, p + 0x10, sizeof caps);
    memcpy(&caps32, p + 0x20, sizeof caps32);
    memcpy(&cache, p + 0x26, sizeof cache);
    check(p[0x34] == logical && p[0x35] == physical && p[0x36] == logical, "commpage CPU counts");
    check(caps32 == uint32_t(caps) && p[0x22] == logical, "commpage capability counts");
    check(bool(caps & 0x8000) == (logical == 1), "commpage uniprocessor");
    check(cache == 64 && (caps & 0x20), "commpage cache line");
    check(bool(caps & 0x02000000) == lse && bool(caps & 0x04000000) == crc32, "commpage LSE/CRC32");
  }
}

}  // namespace

extern "C" int __wrap_main(int argc, char** argv) {
  using namespace idroid;
  log_init();
  // The test-only fixture lets a coherent ARM64 VM exercise the phone branch.
  bool simulate = argc > 1 && !strcmp(argv[1], "--simulate-mismatch");
  if (simulate) { ++argv; --argc; }
  cpu_set_t before{}, allowed{};
  if (sched_getaffinity(0, sizeof before, &before) || first_cpu(before) < 0) return 2;
  if (!cpu::init(argc > 1 ? argv[1] : nullptr)) return 2;
  if (sched_getaffinity(0, sizeof allowed, &allowed) || first_cpu(allowed) < 0) return 2;
  int logical = CPU_COUNT(&allowed);
  int physical = cpu::get().physical;
  if (argc > 1) {
    int selected = strcmp(argv[1], "first") == 0 ? first_cpu(before) : atoi(argv[1]);
    check(logical == 1 && first_cpu(allowed) == selected && CPU_ISSET(selected, &before), "selected host CPU");
  } else {
    check(CPU_EQUAL(&before, &allowed), "default keeps host affinity");
  }
  check(cpu::get().logical == logical && physical >= 1 && physical <= logical, "CPU topology snapshot");
  bool raw_consistent = check_cpus(allowed);
  auto status = isa_compat::probe_pacga();
  if (status == isa_compat::PacgaStatus::kUnavailable) return 2;
  if (simulate) {
    puts("test fixture: injecting PACGA mismatch");
    status = isa_compat::PacgaStatus::kMismatch;
  }
  isa_compat::init(status);
  check(raw_consistent || isa_compat::translate_pacga(), "hardware disagreement without translation");
  shm::init();
  proc::init_first(100);
  vm::reserve_all();
  check(check_guest(), "guest PACGA regression");
  uint64_t address = 0;
  if (vm::map_anon(&address, vm::kPage, 0, 1 /* VM_FLAGS_ANYWHERE */, PROT_READ | PROT_WRITE)) return 2;
  auto* mem = reinterpret_cast<Memory*>(address);
  check_interfaces(mem, logical, physical);
  if (logical > 1) {
    pid_t child = fork();
    if (child < 0) return 2;
    if (!child) {
      failures = 0;
      cpu_set_t one{};
      CPU_SET(first_cpu(allowed), &one);
      cpu_set_t effective{};
      if (sched_setaffinity(0, sizeof one, &one) ||
          sched_getaffinity(0, sizeof effective, &effective) || !CPU_EQUAL(&one, &effective)) _exit(2);
      check_interfaces(mem, logical, physical);
      _exit(failures != 0);
    }
    int status;
    check(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status),
          "topology survives narrower child affinity");
  }
  printf("%s logical=%d physical=%d first=%d\n", failures ? "FAIL" : "ok", logical, physical, first_cpu(allowed));
  return failures != 0;
}
