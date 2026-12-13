/* Eight threads enter the same fresh basic blocks at once. Binary mode must
 * not mistake the losers of that race for a crash. */
#include <pthread.h>
#include <unistd.h>

static pthread_barrier_t bar;

__attribute__((noinline)) static int work(int x) {
    int s = 0;
    for (int i = 0; i < x; i++)
        s += i * 3;
    return s;
}

static void *run(void *arg) {
    pthread_barrier_wait(&bar);
    return (void *)(long)work((int)(long)arg);
}

int main(void) {
    enum { N = 8 };
    char c;
    pthread_t t[N];
    if (read(0, &c, 1) < 0)
        return 1;
    pthread_barrier_init(&bar, NULL, N);
    for (long i = 0; i < N; i++)
        pthread_create(&t[i], NULL, run, (void *)(i + 5));
    for (int i = 0; i < N; i++)
        pthread_join(t[i], NULL);
    return 0;
}
