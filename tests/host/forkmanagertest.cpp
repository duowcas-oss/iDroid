// SPDX-License-Identifier: GPL-3.0-or-later
// Fork while a real workqueue worker is handling an event-manager upcall.
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>

#include "ipc.h"
#include "kevent.h"
#include "proc.h"
#include "shm.h"
#include "threads.h"
#include "vm.h"

namespace {
int events[2];
struct Event {
  uint64_t ident;
  int16_t filter;
  uint16_t flags;
  int32_t qos;
  uint64_t udata;
  uint32_t fflags, xflags;
  int64_t data;
  uint64_t ext[4];
};
static_assert(sizeof(Event) == 72);

// Submit a triggered one-shot EVFILT_USER at event-manager priority.
void submit(uint64_t id) {
  Event event{};
  event.ident = id;
  event.filter = -10;
  event.flags = 0x1 | 0x10;
  event.qos = 0x02000000;
  event.fflags = 0x01000000;
  idroid::kevent::workq_apply(reinterpret_cast<uint64_t>(&event), 1);
}

bool receive(uint64_t id) {
  pollfd fd{events[0], POLLIN, 0};
  uint64_t got = 0;
  return poll(&fd, 1, 3000) == 1 && read(fd.fd, &got, sizeof got) == sizeof got && got == id;
}
}  // namespace

// Replace the guest pthread library upcall only. Keep its parent worker alive and busy
// while another thread forks. Both processes use the real kernel workqueue and kqueue.
extern "C" void __wrap_idroid_enter_guest_regs(const uint64_t regs[11]) {
  const auto* list = reinterpret_cast<const Event*>(regs[3]);
  if ((regs[4] & 0x00100000) && regs[5] == 1)
    (void)write(events[1], &list->ident, sizeof list->ident);
  for (;;) pause();
}

extern "C" int __wrap_main() {
  using namespace idroid;
  shm::init();
  ipc::init(100);
  proc::init_first(100);
  vm::reserve_all();
  threads::g_reg.pthread_size = 4096;
  if (pipe(events)) return 1;

  submit(1);
  if (!receive(1)) { puts("parent manager did not receive its first event"); return 1; }
  const trap::Sys child = proc::fork();
  if (child.err) return 1;
  if (child.v1) {
    submit(2);
    _exit(receive(2) ? 0 : 2);
  }

  int status;
  if (waitpid(-1, &status, 0) < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    puts("child failed to receive an event while the parent's manager was busy");
    return 1;
  }
  submit(3);
  if (!kevent::workq_pending(true)) return 1;
  puts("ok child receives its manager event and the busy parent retains its pending event");
  return 0;
}
