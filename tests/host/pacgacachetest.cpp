// SPDX-License-Identifier: GPL-3.0-or-later
// Synthetic cache and Mach-O images, using the offsets consumed in kernel/loader.cpp.
// This test neither loads a firmware image nor executes the fixture's words.
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "isa_compat.h"
#include "loader.h"
#include "log.h"
#include "memobj.h"
#include "pacga_probe.h"
#include "pacga_sites.h"
#include "path.h"
#include "proc.h"
#include "shm.h"
#include "vm.h"

namespace {
using namespace idroid;
constexpr uint64_t kBase = vm::kSharedRegionBase;
constexpr size_t kImage = vm::kPage, kCode = kImage + 0x400, kData = kImage + 0x500;
constexpr uint32_t kPacga = 0x9ac13002;  // PACGA X2, X0, X1
constexpr uint32_t kBrk = 0xd4200000 | (0xc470u << 5);
using Cache = std::array<uint8_t, 2 * vm::kPage>;
int failures;

void check(bool ok, const char* label) {
  if (!ok) {
    fprintf(stderr, "FAIL %s\n", label);
    ++failures;
  }
}

// The code lives on the second page. The cache can put the header on a separate
// R-- page. MH_EXECUTE and MH_DYLINKER keep both together, with file offset zero.
void make_fixture(Cache& file, uint32_t type = 6, bool split = false) {
  auto u32 = [&](size_t off, uint32_t value) { memcpy(file.data() + off, &value, 4); };
  auto u64 = [&](size_t off, uint64_t value) { memcpy(file.data() + off, &value, 8); };
  auto name = [&](size_t off, const char* text) { memcpy(file.data() + off, text, strlen(text) + 1); };
  constexpr size_t map = 0x300, info = 0x340, path = 0x380;
  name(0, "dyld_v1  arm64e");
  u32(0x10, map);
  u32(0x14, split ? 2 : 1);
  u64(0xe0, kBase);
  u64(0xe8, file.size());
  u32(0x1c0, info);
  u32(0x1c4, 1);
  u64(map, kBase);
  u64(map + 8, split ? vm::kPage : file.size());
  u32(map + 24, split ? 1 : 5);
  u32(map + 28, split ? 1 : 5);
  if (split) {
    u64(map + 32, kBase + kImage);
    u64(map + 40, vm::kPage);
    u64(map + 48, kImage);
    u32(map + 56, 5);
    u32(map + 60, 5);
  }
  constexpr size_t header = 0x500;
  u64(info, kBase + (split ? header : kImage));
  u32(info + 24, path);
  name(path, "/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation");

  constexpr size_t segment = kImage + 32, command_size = 72 + 2 * 80;
  const uint64_t address = type == 6 ? kBase + kImage : type == 2 ? vm::kGuestLo : 0;
  const uint32_t file_offset = type == 6 ? kImage : 0;
  u32(kImage, 0xfeedfacf);
  u32(kImage + 4, 0x0100000c);
  u32(kImage + 8, 2);
  u32(kImage + 12, type);
  u32(kImage + 16, 1);
  u32(kImage + 20, command_size);
  u32(segment, 0x19);  // LC_SEGMENT_64
  u32(segment + 4, command_size);
  name(segment + 8, "__TEXT");
  u64(segment + 24, address);
  u64(segment + 32, vm::kPage);
  u64(segment + 40, file_offset);
  u64(segment + 48, vm::kPage);
  u32(segment + 56, 5);
  u32(segment + 60, 5);
  u32(segment + 64, 2);
  auto section = [&](size_t off, const char* label, size_t start, size_t length, uint32_t flags) {
    name(off, label);
    name(off + 16, "__TEXT");
    u64(off + 32, address + (start - kImage));
    u64(off + 40, length);
    u32(off + 48, file_offset + (start - kImage));
    u32(off + 52, 2);
    u32(off + 64, flags);
  };
  section(segment + 72, "__text", kCode, 12, 0x80000400);
  section(segment + 72 + 80, "__const", kData, 4, 0);
  u32(kCode, kPacga);
  u32(kCode + 4, isa_compat::kPacgaUdf);  // existing, unregistered UDF
  u32(kCode + 8, kBrk);
  u32(kData, kPacga);  // bit-identical data in the executable segment
  if (split) {
    name(segment + 8, "__TEXT_EXEC");
    for (size_t i : {0, 1}) name(segment + 72 + i * 80 + 16, "__TEXT_EXEC");
    memcpy(file.data() + header, file.data() + kImage, 32 + command_size);
    memset(file.data() + kImage, 0, 32 + command_size);
  }
  if (type == 7) {
    constexpr size_t thread = segment + command_size;
    u32(kImage + 16, 2);
    u32(kImage + 20, command_size + 288);
    u32(thread, 5);  // LC_UNIXTHREAD, ARM_THREAD_STATE64
    u32(thread + 4, 288);
    u32(thread + 8, 6);
    u32(thread + 12, 68);
    u64(thread + 16 + 32 * 8, kCode - kImage);
  }
}

uint64_t inspect(const Cache& original, uint64_t image = kBase + kImage) {
  const size_t start = image == kBase + kImage ? 0 : kImage;
  const uint64_t pc = image + (kCode - kImage);
  const auto* site = isa_compat::translated_pacga(pc);
  check(site && site->insn == kPacga && site->core_foundation == (start == 0),
        "only the shared fixture belongs to CoreFoundation");
  const auto* mapped = reinterpret_cast<const uint8_t*>(pc);
  uint32_t word;
  memcpy(&word, mapped, sizeof word);
  check(word == isa_compat::kPacgaUdf, "translated PACGA in __text");
  check(!memcmp(mapped - (kCode - start), original.data() + start, kCode - start) &&
        !memcmp(mapped + 4, original.data() + kCode + 4, original.size() - kCode - 4),
        "all other mapped bytes unchanged");
  ucontext_t uc{};
  auto& m = uc.uc_mcontext;
  m.regs[0] = 17;
  m.regs[1] = 31;
  m.regs[2] = 1;
  m.pc = pc;
  check(isa_compat::emulate(&uc) && m.pc == pc + 4 &&
        m.regs[0] == 17 && m.regs[1] == 31 && uint32_t(m.regs[2]) == 0, "registered site");
  const auto result = m.regs[2];
  for (size_t off : {kCode + 4, kCode + 8, kData}) {
    const auto other = image + (off - kImage);
    m.pc = other;
    check(!isa_compat::emulate(&uc) && m.pc == other && m.regs[2] == result,
          "unregistered UDF, BRK or data rejected");
  }
  return result;
}

uint64_t standalone(bool dyld, uint64_t expected) {
  Cache fixture{};
  make_fixture(fixture, dyld ? 7 : 2);
  char file[path::kMax];
  snprintf(file, sizeof file, "%s/program", path::root());
  int fd = open(file, O_EXCL | O_CREAT | O_RDWR | O_CLOEXEC, 0600);
  const auto* page = fixture.data() + kImage;
  if (fd < 0 || write(fd, page, vm::kPage) != ssize_t(vm::kPage)) fatal("standalone fixture");
  loader::Image image{};
  int error = dyld ? loader::map_dylinker("/program", &image) : loader::map_executable("/program", &image);
  std::array<uint8_t, vm::kPage> disk{};
  check(pread(fd, disk.data(), disk.size(), 0) == ssize_t(disk.size()) && !memcmp(page, disk.data(), disk.size()),
        "standalone file unchanged");
  close(fd);
  check(unlink(file) == 0, "remove standalone file");
  if (error || !vm::range_in_guest(image.mh, vm::kPage)) fatal("standalone load failed: %d", error);
  const uint64_t pc = image.mh + (kCode - kImage);
  uint64_t offset = 0;
  const char* kind = loader::program_location(pc, &offset);
  check(kind && !strcmp(kind, dyld ? "dyld" : "main") && offset == kCode - kImage,
        "relative location in standalone program");
  check(dyld ? image.entry == pc && image.mh > vm::kGuestLo : image.mh == vm::kGuestLo,
        "standalone image address and dyld slide");
  check(inspect(fixture, image.mh) == expected, "same instruction result for standalone image");
  return pc;
}
}  // namespace

extern "C" int __wrap_main() {
  using namespace idroid;
  log_init();
  char root[path::kMax], filename[path::kMax];
  const char* tmp = getenv("TMPDIR");
  if (snprintf(root, sizeof root, "%s/cache-test-XXXXXX", tmp ? tmp : "/data/local/tmp")
          >= static_cast<int>(sizeof root) || !mkdtemp(root)) return 2;
  if (snprintf(filename, sizeof filename, "%s/dyld_shared_cache_arm64e", root)
          >= static_cast<int>(sizeof filename)) {
    rmdir(root);
    return 2;
  }
  Cache original{}, disk{};
  make_fixture(original);
  int fd = open(filename, O_EXCL | O_CREAT | O_RDWR | O_CLOEXEC, 0600);
  if (fd < 0 || write(fd, original.data(), original.size()) != ssize_t(original.size())) {
    if (fd >= 0) { close(fd); unlink(filename); }
    rmdir(root);
    return 2;
  }
  path::set_root(root);
  shm::init();
  proc::init_first(100);
  memobj::init();
  vm::reserve_all();
  isa_compat::init(isa_compat::PacgaStatus::kMismatch);
  g_log_mask |= static_cast<uint32_t>(Log::kMissing);
  loader::map_shared_cache("/");
  check(!isa_compat::core_foundation_pacga_executed(), "loading alone does not establish execution");
  const uint64_t expected = inspect(original);
  check(isa_compat::core_foundation_pacga_executed(), "completed emulation recorded");
  check(pread(fd, disk.data(), disk.size(), 0) == ssize_t(disk.size()) && disk == original,
        "single-mapping file is unchanged");
  original.fill(0);
  make_fixture(original, 6, true);
  if (pwrite(fd, original.data(), original.size(), 0) != ssize_t(original.size()))
    fatal("cannot prepare split image");
  vm::note_ro_cache_write(kBase + kCode, 4);
  loader::reset_and_map_shared_cache("/");
  check(!isa_compat::core_foundation_pacga_executed(), "full remap cleared execution record");
  check(inspect(original) == expected, "remap with separate R-- header and R-X code");
  check(pread(fd, disk.data(), disk.size(), 0) == ssize_t(disk.size()) && disk == original,
        "source file is unchanged");
  close(fd);
  const uint64_t main_pc = standalone(false, expected);
  const uint64_t dyld_pc = standalone(true, expected);
  uint64_t offset;
  check(!loader::program_location(kBase + kCode, &offset), "cache outside program and dyld");
  auto has_program = [&](uint32_t insn) {
    for (auto pc : {main_pc, dyld_pc}) {
      const auto* site = isa_compat::translated_pacga(pc);
      if ((site ? site->insn : 0) != insn) return false;
    }
    return true;
  };
  check(has_program(kPacga), "main and dyld sites coexist");
  // Remove the fixture first so a misplaced full remap in the child will fail.
  check(unlink(filename) == 0 && rmdir(root) == 0, "remove temporary cache");
  const pid_t child = fork();
  if (child == 0) {
    loader::reset_and_map_shared_cache("/");
    check(!isa_compat::core_foundation_pacga_executed(), "exec cleared inherited execution record");
    check(!loader::program_location(main_pc, &offset) && !loader::program_location(dyld_pc, &offset),
          "guest exec cleared standalone executable ranges");
    check(has_program(0), "guest exec cleared previous program and dyld sites");
    check(inspect(original) == expected, "child retained cache after guest exec");
    _exit(failures != 0);
  }
  int status = 0;
  check(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0,
        "fork and guest exec");
  check(inspect(original) == expected, "parent cache after fork");
  check(has_program(kPacga), "parent program and dyld sites survived child exec");
  if (!failures) puts("ok synthetic PACGA cache, executable, slid dyld, remap and fork/exec");
  return failures != 0;
}
