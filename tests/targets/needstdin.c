/* Aborts if it was started without a standard input: rn2 must always hand
 * the test case over on fd 0, whatever descriptors rn2 itself started with. */
#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>

int main(void) {
    if (fcntl(0, F_GETFD) < 0)
        abort();
    char b[4];
    if (read(0, b, sizeof(b)) < 0)
        abort();
    return 0;
}
