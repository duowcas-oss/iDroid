// SPDX-License-Identifier: GPL-3.0-or-later

// Code signatures of guest executables: the identifier, team ID and entitlements from the
// Mach-O's embedded signature (LC_CODE_SIGNATURE superblob), for csops. Nothing is
// verified; the firmware's binaries are all platform binaries.
#include <fcntl.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include "darwin.h"
#include "log.h"
#include "path.h"
#include "proc.h"
#include "trap.h"

namespace idroid::trap {
namespace {

namespace d = idroid::darwin;

uint32_t be32(const uint8_t* p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }
uint32_t le32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }

struct Sig {
  uint32_t hash;
  char path[256];
  char ident[256];
  char team[64];
  uint8_t* ents;      // XML entitlements blob, with its header
  uint32_t ents_len;
  uint8_t* der;       // DER entitlements blob, with its header
  uint32_t der_len;
};

constexpr int kCache = 512;
std::mutex g_sig_mu;
Sig g_cache[kCache];
int g_next;
int g_count;

uint32_t path_hash(const char* s) {
  uint32_t h = 2166136261u;
  for (const auto* p = reinterpret_cast<const unsigned char*>(s); *p; ++p)
    h = (h ^ *p) * 16777619u;
  return h;
}

// Reads the signature of a (thin or fat) arm64e Mach-O.
bool load(const char* guest_path, Sig* s) {
  char hp[path::kMax];
  if (path::resolve(guest_path, true, hp)) return false;
  int fd = open(hp, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return false;
  uint8_t h[32];
  uint64_t base = 0;
  bool ok = false;
  if (pread(fd, h, 32, 0) == 32 && be32(h) == 0xCAFEBABE) {  // fat: pick arm64
    uint32_t n = be32(h + 4);
    for (uint32_t i = 0; i < n && i < 8; ++i) {
      uint8_t a[20];
      if (pread(fd, a, 20, 8 + i * 20) != 20) break;
      if (be32(a) == 0x0100000C) { base = be32(a + 8); if ((be32(a + 4) & 0xff) == 2) break; }
    }
    pread(fd, h, 32, static_cast<off_t>(base));
  }
  if (le32(h) == 0xFEEDFACF) {
    uint32_t ncmds = le32(h + 16), sz = le32(h + 20);
    uint8_t* cmds = static_cast<uint8_t*>(malloc(sz));
    if (pread(fd, cmds, sz, static_cast<off_t>(base + 32)) == static_cast<ssize_t>(sz)) {
      for (uint32_t i = 0, off = 0; i < ncmds && off + 8 <= sz; ++i) {
        uint32_t cmd = le32(cmds + off), csz = le32(cmds + off + 4);
        if (cmd == 0x1d) {  // LC_CODE_SIGNATURE
          uint32_t dataoff = le32(cmds + off + 8), datasize = le32(cmds + off + 12);
          uint8_t* blob = static_cast<uint8_t*>(malloc(datasize));
          if (pread(fd, blob, datasize, static_cast<off_t>(base + dataoff)) == static_cast<ssize_t>(datasize) &&
              be32(blob) == 0xfade0cc0) {
            uint32_t count = be32(blob + 8);
            for (uint32_t k = 0; k < count; ++k) {
              uint32_t type = be32(blob + 12 + k * 8), boff = be32(blob + 16 + k * 8);
              if (boff + 8 > datasize) continue;
              const uint8_t* b = blob + boff;
              uint32_t magic = be32(b), blen = be32(b + 4);
              if (boff + blen > datasize) continue;
              if (type == 0 && magic == 0xfade0c02) {
                uint32_t version = be32(b + 8), ioff = be32(b + 20);
                if (ioff < blen) snprintf(s->ident, sizeof s->ident, "%s", reinterpret_cast<const char*>(b + ioff));
                if (version >= 0x20200) {
                  uint32_t toff = be32(b + 48);
                  if (toff && toff < blen) snprintf(s->team, sizeof s->team, "%s", reinterpret_cast<const char*>(b + toff));
                }
                ok = true;
              } else if (magic == 0xfade7171) {
                s->ents = static_cast<uint8_t*>(malloc(blen));
                memcpy(s->ents, b, blen);
                s->ents_len = blen;
              } else if (magic == 0xfade7172) {
                s->der = static_cast<uint8_t*>(malloc(blen));
                memcpy(s->der, b, blen);
                s->der_len = blen;
              }
            }
          }
          free(blob);
        }
        off += csz;
      }
    }
    free(cmds);
  }
  close(fd);
  return ok;
}

const Sig* sig_of(const char* guest_path) {
  const uint32_t h = path_hash(guest_path);
  for (int i = 0; i < g_count; ++i)
    if (g_cache[i].hash == h && strcmp(g_cache[i].path, guest_path) == 0) return &g_cache[i];
  const int idx = g_next++ % kCache;
  if (g_count < kCache) ++g_count;
  Sig& s = g_cache[idx];
  free(s.ents);
  free(s.der);
  s = {};
  s.hash = h;
  snprintf(s.path, sizeof s.path, "%s", guest_path);
  load(guest_path, &s);
  return &s;
}

}  // namespace

// The value of an entitlement in a program's signature, read from the XML form
// (<key>NAME</key> followed by the value): "" when the entitlement is absent or false, the
// text of its first string when it is a string or a list of strings, "true" otherwise.
bool entitlement(const char* guest_path, const char* key, char* out, size_t cap) {
  out[0] = 0;
  std::lock_guard<std::mutex> lock(g_sig_mu);
  const Sig* s = sig_of(guest_path);
  if (!s->ents || s->ents_len <= 8) return false;
  char want[200];
  int n = snprintf(want, sizeof want, "<key>%s</key>", key);
  const char* p = static_cast<const char*>(memmem(s->ents + 8, s->ents_len - 8, want, static_cast<size_t>(n)));
  if (!p) return false;
  const char* end = reinterpret_cast<const char*>(s->ents) + s->ents_len;
  p += n;
  auto skip = [&](const char* tag) {
    while (p < end && (*p == ' ' || *p == '\n' || *p == '\t' || *p == '\r')) ++p;
    size_t len = strlen(tag);
    if (static_cast<size_t>(end - p) < len || memcmp(p, tag, len)) return false;
    p += len;
    return true;
  };
  if (skip("<false/>")) return false;
  skip("<array>");
  if (skip("<string>")) {
    const char* e = static_cast<const char*>(memmem(p, static_cast<size_t>(end - p), "</string>", 9));
    size_t len = e ? static_cast<size_t>(e - p) : 0;
    if (len >= cap) len = cap - 1;
    memcpy(out, p, len);
    out[len] = 0;
  } else {
    snprintf(out, cap, "true");
  }
  return true;
}

// csops(pid, ops, useraddr, usersize) / csops_audittoken(..., token)
Sys csops(Ctx&, const uint64_t* a) {
  int32_t pid = static_cast<int32_t>(a[0]);
  uint32_t ops = static_cast<uint32_t>(a[1]);
  uint64_t uaddr = a[2], usize = a[3];
  char gpath[256];
  if (!proc::path_of(pid ? pid : proc::self_pid(), gpath, sizeof gpath)) return Sys::fail(d::ESRCH_);
  if (ops == 0) {
    // No trusted signing status has been established for this guest process.
    const uint32_t flags = 0;
    if (usize < sizeof flags) return Sys::fail(d::EINVAL_);
    return copy_out(uaddr, &flags, sizeof flags) ? Sys::ok() : Sys::fail(d::EFAULT_);
  }
  // An identifier in a Mach-O is metadata. It does not attest a signing identity,
  // validated entitlements, a cdhash or a platform validation category.
  return Sys::fail(d::ENOTSUP_);
}

}  // namespace idroid::trap
