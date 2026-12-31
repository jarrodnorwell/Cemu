// xbyak_aarch64 allocates code memory with MAP_JIT on Apple platforms. On iOS this needs an entitlement that isn't available to third
// party apps. Without the flag, a process with JIT permission (CS_DEBUGGED) can still make regular memory executable. The recompiler
// always writes the code before it switches the pages to read + execute.
#pragma once

#include <sys/mman.h>
#undef MAP_JIT
#define MAP_JIT 0
