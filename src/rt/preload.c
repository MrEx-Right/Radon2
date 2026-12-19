/*
 * Radon 2 runtime — binary mode entry for dynamically linked ELFs.
 * Loaded with LD_PRELOAD=rn2-preload.so; its constructor runs after libc
 * is initialised and before the executable's own constructors.
 */
#include "rn2/config.h"
#include "rn2/protocol.h"
#include "sys.h"

extern int fork(void) __attribute__((weak));
static long libc_fork(void) { return fork(); }

static volatile const char rn2_runtime_mark[] __attribute__((used)) =
    RN2_MARK_RUNTIME;

/* glibc hands constructors (argc, argv, envp); musl calls them with no
 * arguments. libc's environ is set before any constructor runs, but the
 * constructors of the target's own libraries run before ours and may have
 * called setenv() (environ moved to the heap) or unsetenv() (environ
 * shortened in place): neither is a safe base for walking to the aux
 * vector, so AT_ENTRY comes from /proc/self/auxv. */
extern char **environ __attribute__((weak));

__attribute__((constructor(101))) static void rn2_preload_ctor(int argc,
                                                               char **argv,
                                                               char **envp) {
    (void)argc;
    (void)argv;
    char **stack_envp = envp;
    if (&environ && environ)
        envp = environ;
    else if (!envp)
        return;
    int shm = rt_shm_id(rt_getenv(envp, RN2_ENV_SHM));
    if (shm < 0)
        return; /* not under rn2 (an empty or garbled id is no id) */
    uint8_t *map = rt_shmat(shm);
    if (!map)
        rt_exit(1);

    uint64_t entry = rt_auxv_proc(9 /* AT_ENTRY */);
    if (!entry) /* no /proc: best effort from the initial stack */
        entry = rt_auxv_get(stack_envp ? stack_envp : envp, 9);
    if (__rn2_trap_setup(envp, entry, map) < 0)
        rt_exit(1);

    struct rn2_fs_hooks hooks = {0};
    if (fork)
        hooks.fork_fn = libc_fork;
    hooks.before_fork = __rn2_trap_before_fork;
    __rn2_forkserver(RN2_HELLO_TRAP, 0, &hooks);
}
