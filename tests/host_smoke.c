/* Checks the host services the translated code depends on, without any game file:
 * coroutine switches, and the guest's 4 GiB reservation at its fixed address. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>

#include "cpu.h"
#include "host.h"

static HostCoro *main_co, *co;
static int steps;

static void worker(void *arg)
{
    volatile double x = 1.5;
    for (;;) {
        steps += *(int *)arg;
        x *= 2;
        if (x <= 1.5)
            abort();
        host_coro_switch(main_co);
    }
}

int main(void)
{
    int inc = 3;
    main_co = host_coro_main();
    co = host_coro_new(worker, &inc, 1 << 20);
    if (!co)
        return 1;
    for (int i = 0; i < 100; i++)
        host_coro_switch(co);
    if (steps != 300) {
        printf("coroutines: got %d, expected 300\n", steps);
        return 1;
    }
    host_coro_free(co);

    void *p = mmap((void *)(uintptr_t)MEMBASE, 1ULL << 32, PROT_NONE,
                   MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    if (p != (void *)(uintptr_t)MEMBASE) {
        printf("guest memory: got %p, expected %#llx\n", p, (unsigned long long)MEMBASE);
        return 1;
    }
    if (mprotect(MEM_PTR(0x00400000), 1 << 20, PROT_READ | PROT_WRITE))
        return 1;
    MEM_PTR(0x00400000)[123] = 42;
    puts("host smoke test passed");
    return MEM_PTR(0x00400000)[123] != 42;
}
