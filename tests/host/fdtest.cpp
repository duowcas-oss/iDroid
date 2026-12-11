// SPDX-License-Identifier: GPL-3.0-or-later

// Host test of getdirentries64 (kernel/bsd_fd.cpp): the entries come back as Darwin's
// struct dirent (64-bit inode), and basep is the offset the block starts at. XNU's
// getdirentries_common returns loff, the offset before the read
// (getdirentries(2): "the position of the block read"), and libc fixes its telldir
// cookies up from it (_fixtelldir); returning the offset after the read instead made a
// seek back to basep skip the block just read.
//   scripts/test-host.sh
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../../kernel/bsd_fd.h"
#include "../../kernel/darwin.h"

namespace idroid {
uint32_t g_log_mask = 0;
void logf(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc(10, stderr);
}
[[noreturn]] void fatal(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc(10, stderr);
  abort();
}
}  // namespace idroid

using namespace idroid;

static int failures;

static void check(bool ok, const char* what) {
  if (!ok) {
    fprintf(stderr, "FAIL %s\n", what);
    ++failures;
  } else {
    printf("ok %s\n", what);
  }
}

// One Darwin struct dirent (64-bit inode) in a returned block.
struct Entry {
  uint64_t ino, seekoff;
  uint16_t reclen, namlen;
  uint8_t type;
  const char* name;
};

static Entry entry(const uint8_t* p) {
  Entry e{};
  memcpy(&e.ino, p, 8);
  memcpy(&e.seekoff, p + 8, 8);
  memcpy(&e.reclen, p + 16, 2);
  memcpy(&e.namlen, p + 18, 2);
  e.type = p[20];
  e.name = reinterpret_cast<const char*>(p + 21);
  return e;
}

// Calls getdirentries64 on fd; returns the byte count (-1 on error).
static int64_t getdents(int fd, uint8_t* buf, size_t cap, int64_t* base, int* err) {
  *base = -1;
  *err = 0;
  return bsd_fd::getdirentries64(fd, buf, cap, base, err);
}

// launchd starts a boot task with stderr connected to a datagram socket whose
// reader has not started yet. Ordinary writes and vector writes must not wait.
static void datagram_writes() {
  int sender = socket(AF_UNIX, SOCK_DGRAM, 0), receiver = socket(AF_UNIX, SOCK_DGRAM, 0);
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  snprintf(address.sun_path + 1, sizeof address.sun_path - 1, "idroid-fdtest-%d", getpid());
  if (sender < 0 || receiver < 0 || bind(receiver, reinterpret_cast<sockaddr*>(&address), sizeof address) ||
      connect(sender, reinterpret_cast<sockaddr*>(&address), sizeof address)) {
    perror("local datagram sockets");
    exit(2);
  }
  timeval timeout{0, 200000};
  if (setsockopt(sender, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout) != 0) {
    perror("SO_SNDTIMEO");
    exit(2);
  }
  char data[] = "abcd", received[16];
  iovec vectors[] = {{data, 2}, {data + 2, 2}};
  check(bsd_fd::write(sender, data, 4) == 4 && recv(receiver, received, sizeof received, MSG_DONTWAIT) == 4
        && !memcmp(received, data, 4), "ordinary write delivers one datagram");
  check(bsd_fd::writev(sender, vectors, 2) == 4 && recv(receiver, received, sizeof received, MSG_DONTWAIT) == 4
        && !memcmp(received, data, 4), "writev delivers all vectors as one datagram");
  while (send(sender, data, 4, MSG_DONTWAIT) == 4) {}
  check(errno == EAGAIN, "local datagram receiver is full");
  check(bsd_fd::write(sender, data, 4) == -1 && errno == ENOBUFS, "full receiver gives write ENOBUFS");
  check(bsd_fd::writev(sender, vectors, 2) == -1 && errno == ENOBUFS, "full receiver gives writev ENOBUFS");
  check(!(fcntl(sender, F_GETFL) & O_NONBLOCK), "sending does not change the blocking descriptor");
  close(sender);
  close(receiver);

  int pipefd[2];
  if (pipe2(pipefd, O_NONBLOCK) < 0) {
    perror("pipe");
    exit(2);
  }
  check(bsd_fd::write(pipefd[1], data, 4) == 4 && bsd_fd::writev(pipefd[1], vectors, 2) == 4
        && read(pipefd[0], received, sizeof received) == 8 && !memcmp(received, "abcdabcd", 8),
        "ordinary pipe writes retain their data");
  char page[4096] = {};
  while (::write(pipefd[1], page, sizeof page) > 0) {}
  check(bsd_fd::write(pipefd[1], data, 4) == -1 && errno == EAGAIN, "full nonblocking pipe keeps write EAGAIN");
  check(bsd_fd::writev(pipefd[1], vectors, 2) == -1 && errno == EAGAIN, "full nonblocking pipe keeps writev EAGAIN");
  close(pipefd[0]);
  close(pipefd[1]);
}

int main() {
  datagram_writes();
  const char* tmp = getenv("TMPDIR");
  if (!tmp || !*tmp) tmp = access("/data/local/tmp", W_OK) == 0 ? "/data/local/tmp" : "/tmp";
  char root[512];
  snprintf(root, sizeof root, "%s/fdtest.XXXXXX", tmp);
  if (!mkdtemp(root)) {
    perror("mkdtemp");
    return 2;
  }
  const char* names[] = {"a", "bb", "ccc"};
  for (const char* name : names) {
    char p[600];
    snprintf(p, sizeof p, "%s/%s", root, name);
    int f = open(p, O_CREAT | O_WRONLY, 0644);
    if (f < 0) {
      perror("open");
      return 2;
    }
    close(f);
  }
  int fd = open(root, O_RDONLY | O_DIRECTORY);
  if (fd < 0) {
    perror("open dir");
    return 2;
  }

  // The first block starts at 0: that is basep, not where the read ended.
  uint8_t buf[4096] = {}, buf2[4096] = {};
  int64_t base = -1;
  int e = 0;
  int64_t n = getdents(fd, buf, sizeof buf, &base, &e);
  check(n > 0, "the first block is not empty");
  check(e == 0, "the first block has no error");
  check(base == 0, "basep of the first block is 0");

  // Every record is Darwin's dirent: 8-aligned, long enough for its name, the name
  // terminated, and for the files the inode the file system has.
  bool names_seen[3] = {};
  bool records_ok = true;
  for (int64_t i = 0; i < n;) {
    Entry en = entry(buf + i);
    if (en.reclen == 0 || en.reclen % 8 || en.reclen < 22 + en.namlen ||
        en.namlen != strlen(en.name) || i + en.reclen > n) {
      records_ok = false;
      break;
    }
    for (int k = 0; k < 3; ++k) {
      if (!strcmp(en.name, names[k])) {
        char p[600];
        snprintf(p, sizeof p, "%s/%s", root, names[k]);
        struct stat st;
        if (stat(p, &st) != 0 || st.st_ino != en.ino) records_ok = false;
        names_seen[k] = true;
      }
    }
    i += en.reclen;
  }
  check(records_ok, "the records are Darwin's dirent");
  check(names_seen[0] && names_seen[1] && names_seen[2], "the files are in the block");

  // Seeking back to basep re-reads the same block - what libc's telldir does. With
  // the offset after the read, the second read started past the block and was empty.
  check(lseek(fd, base, SEEK_SET) == base, "seek to basep");
  int64_t base2 = -1;
  int64_t n2 = getdents(fd, buf2, sizeof buf2, &base2, &e);
  check(n2 == n, "the block from basep has the same size");
  check(n2 == n && memcmp(buf, buf2, static_cast<size_t>(n)) == 0,
        "the block from basep is the same");
  check(base2 == base, "the block from basep starts at basep");

  // A block cut short by the buffer: basep still marks its start, and the next block
  // starts where this one stopped.
  check(lseek(fd, 0, SEEK_SET) == 0, "rewind");
  uint8_t small[64] = {};
  int64_t sbase = -1;
  int64_t sn = getdents(fd, small, sizeof small, &sbase, &e);
  check(sn > 0 && sn <= static_cast<int64_t>(sizeof small), "a short block fits the buffer");
  check(sbase == 0, "basep of the short block is 0");
  off_t after = lseek(fd, 0, SEEK_CUR);
  check(after > 0, "the short block moved the offset");
  int64_t nbase = -1;
  int64_t nn = getdents(fd, buf, sizeof buf, &nbase, &e);
  check(nn > 0, "the next block is not empty");
  check(nbase == after, "the next block starts where the short one ended");
  check(lseek(fd, nbase, SEEK_SET) == nbase, "seek to the next block");
  int64_t rbase = -1;
  int64_t rn = getdents(fd, buf2, sizeof buf2, &rbase, &e);
  check(rn == nn && rn > 0 && memcmp(buf, buf2, static_cast<size_t>(rn)) == 0,
        "the next block is at its basep");

  // A closed descriptor is EBADF, and basep is not written.
  int64_t badbase = -1;
  int64_t bad = getdents(-1, buf, sizeof buf, &badbase, &e);
  check(bad == -1 && e == darwin::EBADF_, "a bad descriptor is EBADF");
  check(badbase == -1, "basep is not written on error");

  // Clean up.
  close(fd);
  for (const char* name : names) {
    char p[600];
    snprintf(p, sizeof p, "%s/%s", root, name);
    unlink(p);
  }
  rmdir(root);

  if (failures) {
    fprintf(stderr, "fdtest: %d failed\n", failures);
    return 1;
  }
  printf("fdtest: all ok\n");
  return 0;
}
