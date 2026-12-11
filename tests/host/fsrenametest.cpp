// SPDX-License-Identifier: GPL-3.0-or-later
// Run on ARM64 Linux with a disposable parent directory and the expected
// backend ("9p" or "atomic"). Exercise real guest dispatch and host directory inodes.
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "darwin.h"
#include "gen/trap_names.inc"
#include "path.h"
#include "trap.h"

namespace {
using namespace idroid;

int failures = 0;
void check(bool ok, const char* what) {
  printf("%s %s\n", ok ? "ok" : "FAIL", what);
  if (!ok) ++failures;
}

int rename_guest(const char* from, const char* to, unsigned flags) {
  trap::Ctx c{};
  constexpr uint64_t cwd = static_cast<uint64_t>(darwin::AT_FDCWD_);
  uint64_t a[] = {cwd, reinterpret_cast<uint64_t>(from), cwd, reinterpret_cast<uint64_t>(to), flags};
  return trap::bsd(c, gen::B_renameatx_np, a).err;
}

ino_t inode(int dir, const char* name) {
  struct stat st;
  return fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) == 0 ? st.st_ino : 0;
}

bool check_caps(int dir, bool named, bool atomic) {
  uint32_t attrs[6] = {5, 0, 0x80020000};  // ATTR_VOL_INFO | ATTR_VOL_CAPABILITIES
  struct { uint32_t size, caps[8]; } buf{};
  uint64_t a[] = {named ? reinterpret_cast<uint64_t>("/") : static_cast<uint64_t>(dir),
                  reinterpret_cast<uint64_t>(attrs), reinterpret_cast<uint64_t>(&buf), sizeof buf, 0};
  trap::Ctx c{};
  int e = trap::bsd(c, named ? gen::B_getattrlist : gen::B_fgetattrlist, a).err;
  constexpr uint32_t bits = 0xc0000;
  return !e && buf.size == sizeof buf && (buf.caps[5] & bits) == bits &&
         (buf.caps[1] & bits) == (atomic ? bits : 0u);
}
}  // namespace

extern "C" int __wrap_main(int argc, char** argv) {
  using namespace idroid;
  if (argc != 3 || (strcmp(argv[2], "9p") && strcmp(argv[2], "atomic"))) return 2;
  bool atomic = !strcmp(argv[2], "atomic");
  std::string root = std::string(argv[1]) + "/rename.XXXXXX";
  if (!mkdtemp(root.data())) return 2;
  path::set_root(root.c_str());
  int fd = open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0 || mkdirat(fd, "a", 0700) || mkdirat(fd, "b", 0700)) return 2;
  ino_t a = inode(fd, "a"), b = inode(fd, "b");
  check(a && b && a != b, "two distinct directories");
  check(check_caps(fd, true, atomic), "path volume capabilities");
  check(check_caps(fd, false, atomic), "descriptor volume capabilities");

  // Observe the actual VFS for both flag cases independently. A same-inode
  // exchange is not a useful probe because VFS can complete it before the driver.
  long raw = syscall(SYS_renameat2, fd, "a", fd, "b", 2);
  check(atomic ? raw == 0 : raw == -1 && errno == EINVAL, "host exchange");
  if (atomic && raw == 0 && syscall(SYS_renameat2, fd, "a", fd, "b", 2)) return 2;
  raw = syscall(SYS_renameat2, fd, "a", fd, "c", 1);
  check(atomic ? raw == 0 : raw == -1 && errno == EINVAL, "host no-replace on absent target");
  if (atomic && raw == 0 && renameat(fd, "c", fd, "a")) return 2;

  check(rename_guest("/a", "/b", 0x8) == darwin::EINVAL_, "reserved flag rejected");
  check(rename_guest("/a", "/b", 0x6) == darwin::EINVAL_, "swap and exclusive conflict");
  check(rename_guest("/a", "/b", 0x10) == darwin::ENOTSUP_, "unsupported path restriction rejected");
  check(rename_guest("/a", "/b", 0x4) == darwin::EEXIST_, "exclusive preserves existing target");
  check(inode(fd, "a") == a && inode(fd, "b") == b, "failed calls preserve both names");
  check(rename_guest("/missing", "/b", 0x2) == darwin::ENOENT_, "missing source error preserved");
  check(rename_guest("/a", "/b", 0x2) == (atomic ? 0 : darwin::ENOTSUP_), "guest exchange");
  check(inode(fd, "a") == (atomic ? b : a) && inode(fd, "b") == (atomic ? a : b), "exchange inode result");
  check(rename_guest("/a", "/c", 0x4) == (atomic ? 0 : darwin::ENOTSUP_), "guest exclusive to absent target");
  if (atomic) check(rename_guest("/c", "/a", 0) == 0, "plain rename after exclusive");
  check(rename_guest("/a", "/c", 0) == 0 && inode(fd, "c") == (atomic ? b : a),
        "ordinary rename on same backend");
  if (unlinkat(fd, "b", AT_REMOVEDIR) || unlinkat(fd, "c", AT_REMOVEDIR)) return 2;
  close(fd);
  if (rmdir(root.c_str())) return 2;
  return failures != 0;
}
