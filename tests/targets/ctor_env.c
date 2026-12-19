/* Shared library whose constructor edits the environment before rn2's
 * preload constructor runs: setenv() moves libc's environ to the heap,
 * unsetenv() shortens it in place. Neither may break binary mode. */
#include <stdlib.h>

__attribute__((constructor)) static void edit_env(void) {
    setenv("RN2_TEST_CTOR_VAR", "1", 1);
    unsetenv("PATH");
}

int ctor_env_check(const char *b, long n) { return n >= 2 && b[0] == 'E' && b[1] == 'V'; }
