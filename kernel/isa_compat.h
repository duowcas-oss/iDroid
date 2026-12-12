// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <sys/ucontext.h>

#include "pacga_probe.h"

namespace idroid::isa_compat {

void init(PacgaStatus status = startup_pacga());
bool translate_pacga();
bool emulate(ucontext_t* uc);

}  // namespace idroid::isa_compat
