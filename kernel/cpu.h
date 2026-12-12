// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

namespace idroid::cpu {

// The guest presents a fixed set of CPUs for the lifetime of a boot. A worker's
// later affinity (or the CPU on which it happens to exec) must not redefine it.
struct Topology {
  int logical;
  int physical;
  bool lse;
  bool crc32;
};
inline constexpr int kCacheLine = 64;  // guest ABI, paired with kCache64

// Called once, before the first worker or fork. An explicit CPU must be verified.
bool init(const char* single_cpu);
const Topology& get();

}  // namespace idroid::cpu
