// SPDX-License-Identifier: GPL-3.0-or-later

// Host test of shm::Lock (built for Android, run on the device): mutual exclusion across
// processes, and recovery of a lock whose owner was killed while holding it.
//   scripts/test-host.sh
#include <signal.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <ctime>

#include "../../kernel/shm.h"

namespace idroid {
void logf(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc('\n', stderr);
}
[[noreturn]] void fatal(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc('\n', stderr);
  abort();
}
}  // namespace idroid

using namespace idroid;

struct Shared {
  shm::Lock lock;
  uint64_t counter;
  std::atomic<uint32_t> held;
  std::atomic<unsigned> reads;
  std::atomic<bool> entered;
};

enum class Probe { interrupted, error, empty, short_name };
static Shared* observed;  // non-null only inside a test waiter probing the live owner
static Probe probe;
static size_t short_size;

extern "C" ssize_t __real_read(int, void*, size_t);
extern "C" ssize_t __wrap_read(int fd, void* buf, size_t size) {
  if (observed && observed->reads.fetch_add(1) == 0) {
    switch (probe) {
      case Probe::interrupted: errno = EINTR; return -1;
      case Probe::error: errno = EIO; return -1;
      case Probe::empty: return 0;
      case Probe::short_name: if (size > short_size) size = short_size; break;
    }
  }
  return __real_read(fd, buf, size);
}

static double now() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec + ts.tv_nsec / 1e9;
}

static bool retains_live_owner(Shared* s, Probe issue) {
  s->reads = 0;
  s->entered = false;
  s->lock.lock();
  pid_t waiter = fork();
  if (waiter == 0) {
    observed = s;
    probe = issue;
    {
      shm::Hold lock(s->lock);
      observed = nullptr;
      s->entered = true;
    }
    _exit(0);
  }
  double until = now() + 5;
  while (waiter > 0 && !s->entered && s->reads < 2 && now() < until) usleep(1000);
  // On a transient/incomplete observation, a still-locked owner survives another
  // read. A waiter that entered before release has wrongly taken the lock.
  bool ok = waiter > 0 && s->reads >= 2 && !s->entered;
  s->lock.unlock();
  if (waiter > 0) {
    int status;
    ok = waitpid(waiter, &status, 0) == waiter && WIFEXITED(status) && WEXITSTATUS(status) == 0 && ok;
  }
  return ok;
}

int main() {
  shm::init();
  Shared* s = shm::make<Shared>();
  int failures = 0;

  // 1. Eight processes add to a counter under the lock.
  constexpr int kProcs = 8, kRounds = 200000;
  for (int p = 0; p < kProcs; ++p)
    if (fork() == 0) {
      for (int i = 0; i < kRounds; ++i) {
        shm::Hold h(s->lock);
        s->counter++;
      }
      _exit(0);
    }
  while (wait(nullptr) > 0) {}
  printf("exclusion: counter %llu of %d\n", (unsigned long long)s->counter, kProcs * kRounds);
  failures += s->counter != static_cast<uint64_t>(kProcs) * kRounds;

  // The first fragment of the Linux task name can look like a zombie stat line.
  char old_name[16] = {}, prefix[40];
  if (prctl(PR_GET_NAME, old_name) || prctl(PR_SET_NAME, "live) Z owner")) return 1;
  short_size = static_cast<size_t>(snprintf(prefix, sizeof prefix, "%d (live) Z ", getpid()));
  const struct { Probe issue; const char* name; } probes[] = {
      {Probe::interrupted, "EINTR"}, {Probe::error, "EIO"},
      {Probe::empty, "empty read"}, {Probe::short_name, "short task name"}};
  for (const auto& test : probes) {
    bool ok = retains_live_owner(s, test.issue);
    printf("live owner, %s: %s\n", test.name, ok ? "ok" : "FAILED");
    failures += !ok;
  }
  if (prctl(PR_SET_NAME, old_name)) return 1;

  // 2. The owner is killed holding the lock; three lockers wait for it.
  pid_t owner = fork();
  if (owner == 0) {
    s->lock.lock();
    s->held.store(1);
    pause();
    _exit(0);
  }
  while (!s->held.load()) usleep(1000);
  s->counter = 0;
  pid_t waiters[3];
  for (pid_t& w : waiters)
    if ((w = fork()) == 0) {
      {
        shm::Hold h(s->lock);
        s->counter++;
      }
      _exit(0);
    }
  usleep(300 * 1000);
  printf("while the owner lives: %llu lockers got in\n", (unsigned long long)s->counter);
  failures += s->counter != 0;
  double t = now();
  kill(owner, SIGKILL);  // not reaped yet: a zombie holds nothing either
  for (pid_t w : waiters) {
    int st;
    waitpid(w, &st, 0);
  }
  printf("after the owner is killed: %llu of 3 lockers got in, %.2f s\n", (unsigned long long)s->counter, now() - t);
  failures += s->counter != 3;
  waitpid(owner, nullptr, 0);

  // 3. And the lock works afterwards.
  s->lock.lock();
  s->lock.unlock();
  printf(failures ? "FAILED\n" : "done\n");
  return failures != 0;
}
