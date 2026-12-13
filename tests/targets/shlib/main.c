#include <unistd.h>

int lib_check(const char *s);

int main(void) {
    char b[4] = {0};
    if (read(0, b, 3) < 0)
        return 1;
    return lib_check(b) == 7; /* never: keeps the result used */
}
