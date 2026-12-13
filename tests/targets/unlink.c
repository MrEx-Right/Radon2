/* Reads its @@ file, then deletes it. rn2 must give every later run a
 * fresh file with the right content: 'X' crashes. */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(int argc, char **argv) {
    if (argc < 2)
        return 1;
    FILE *f = fopen(argv[1], "rb");
    if (!f)
        return 2;
    int c = fgetc(f);
    fclose(f);
    unlink(argv[1]);
    if (c == 'X')
        abort();
    return 0;
}
