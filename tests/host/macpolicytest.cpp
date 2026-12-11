// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the actual Darwin BSD entry using memory allocated by the production VM.
// The firmware's own libSystem can reject startup before a guest test reaches main.
#include <cstdio>
#include <cstring>
#include <sys/mman.h>

#include "darwin.h"
#include "gen/trap_names.inc"
#include "proc.h"
#include "shm.h"
#include "trap.h"
#include "vm.h"

namespace {
struct Memory {
  char amfi[5], sandbox[8];
  uint64_t input, output_address, exceptions;
  uint32_t status;
};

int failures;
void check(bool pass, const char* label) {
  printf("%s %s\n", pass ? "ok" : "FAIL", label);
  if (!pass) ++failures;
}
}  // namespace

extern "C" int __wrap_main() {
  using namespace idroid;
  shm::init();
  proc::init_first(100);
  vm::reserve_all();
  uint64_t address = 0;
  if (vm::map_anon(&address, vm::kPage, 0, 1 /* VM_FLAGS_ANYWHERE */, PROT_READ | PROT_WRITE) != 0) {
    fputs("failed to allocate test memory\n", stderr);
    return 2;
  }
  auto* mem = reinterpret_cast<Memory*>(address);
  strcpy(mem->amfi, "AMFI");
  strcpy(mem->sandbox, "Sandbox");
  mem->output_address = reinterpret_cast<uint64_t>(&mem->exceptions);
  mem->exceptions = UINT64_MAX;
  trap::Ctx context{};
  auto policy = [&](const char* name, int op, const void* argument) {
    uint64_t args[] = {reinterpret_cast<uint64_t>(name), static_cast<uint64_t>(op),
                       reinterpret_cast<uint64_t>(argument)};
    return trap::bsd(context, gen::B___mac_syscall, args);
  };
  check(policy(mem->amfi, 90, &mem->input).err == 0 && mem->exceptions == 0, "dyld grants no exceptions");
  check(policy(mem->amfi, 102, nullptr).err == darwin::EPERM_, "unsupported AMFI launch constraint denied");
  check(policy(mem->sandbox, 0x105, nullptr).err == darwin::EPERM_, "unsupported Sandbox operation denied");
  check(policy(nullptr, 90, &mem->input).err == darwin::EFAULT_, "missing policy name");
  check(policy(mem->amfi, 90, nullptr).err == darwin::EFAULT_, "missing dyld query");
  mem->output_address = 0;
  check(policy(mem->amfi, 90, &mem->input).err == darwin::EFAULT_, "missing dyld output");

  uint64_t args[] = {0, 0, reinterpret_cast<uint64_t>(&mem->status), sizeof(mem->status)};
  mem->status = UINT32_MAX;
  check(trap::bsd(context, gen::B_csops, args).err == 0 && mem->status == 0, "no unverified signing flags");
  args[1] = 5;  // CS_OPS_CDHASH
  check(trap::bsd(context, gen::B_csops, args).err == darwin::ENOTSUP_, "unverified signature hash unavailable");
  args[1] = 7;  // CS_OPS_ENTITLEMENTS_BLOB
  check(trap::bsd(context, gen::B_csops, args).err == darwin::ENOTSUP_, "unverified entitlements unavailable");
  return failures != 0;
}
