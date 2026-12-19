/* 'S': a single-step trap (TF) lands on the first byte of a page whose
 * previous page is unmapped. The target dies of SIGTRAP; under rn2 -B the
 * trap handler must not fault reading rip - 1 and report a SIGSEGV. */
#include <sys/mman.h>
#include <unistd.h>

int main(void) {
    unsigned char *p = mmap(0, 8192, PROT_READ | PROT_WRITE | PROT_EXEC,
                            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED)
        return 1;
    p[4096] = 0xc3; /* ret */
    mprotect(p, 4096, PROT_NONE);
    char c = 0;
    if (read(0, &c, 1) != 1 || c != 'S')
        return 0;
    __asm__ volatile("pushfq; orq $0x100, (%%rsp); popfq; call *%0;"
                     "pushfq; andq $~0x100, (%%rsp); popfq"
                     :
                     : "r"(p + 4096)
                     : "memory", "cc");
    return 0;
}
