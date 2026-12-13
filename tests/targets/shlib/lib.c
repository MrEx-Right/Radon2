/* Instrumented shared library: its edges must land in rn2's map. */
int lib_check(const char *s) {
    if (s[0] == 'A') {
        if (s[1] == 'B')
            return 2;
        return 1;
    }
    return 0;
}
