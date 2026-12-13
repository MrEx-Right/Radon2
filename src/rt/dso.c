/*
 * Radon 2 runtime — fallback symbols for shared libraries built by rn2-cc.
 *
 * Instrumented code references __rn2_area_ptr and __rn2_prev_loc. In an
 * executable they come from rn2-rt.o, which rn2-cc also exports
 * (rn2-rt.dynlist), so at load time every library binds to the
 * executable's copies. These weak definitions only matter when the library
 * is loaded by a program without the runtime: coverage then goes to a
 * private dummy map instead of failing with an undefined symbol. They also
 * let libraries link with -Wl,-z,defs.
 */
#include "rn2/config.h"
#include "sys.h"

static uint8_t dso_dummy_map[RN2_MAP_SIZE];

__attribute__((weak, visibility("default"))) uint8_t *__rn2_area_ptr = dso_dummy_map;
__attribute__((weak, visibility("default"))) __thread uint32_t __rn2_prev_loc;
