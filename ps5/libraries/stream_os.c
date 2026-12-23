/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "stream_os.h"

#define MEMORY_TYPE 12    /* cached on the CPU and visible to the GPU and the encoder */
#define PROTECTION 0x33   /* CPU and GPU, read and write */
#define PAGE_64K 0x10000ull
#define LEFT_FOR_THE_GAME (16ull << 20)

void *memcpy(void *restrict to, const void *restrict from, size_t size)
{
    void *at = to;
    __asm__ volatile("rep movsb" : "+D"(at), "+S"(from), "+c"(size) : : "memory");
    return to;
}

void *memmove(void *to, const void *from, size_t size)
{
    if ((uintptr_t)to - (uintptr_t)from >= size)
        return memcpy(to, from, size);
    for (volatile uint8_t *at = to; size; size--)
        at[size - 1] = ((const uint8_t *)from)[size - 1];
    return to;
}

void *memset(void *to, int value, size_t size)
{
    void *at = to;
    __asm__ volatile("rep stosb" : "+D"(at), "+c"(size) : "a"(value) : "memory");
    return to;
}

int memcmp(const void *a, const void *b, size_t size)
{
    const volatile uint8_t *x = a, *y = b;
    for (; size; size--, x++, y++)
        if (*x != *y)
            return *x < *y ? -1 : 1;
    return 0;
}

long os_read_file(const char *path, char *out, size_t size)
{
    int fd = sceKernelOpen(path, OS_READ, 0);
    if (fd < 0)
        return -1;
    long result = sceKernelRead(fd, out, size - 1);
    sceKernelClose(fd);
    out[result > 0 ? result : 0] = '\0';
    return result;
}

int os_write_file(const char *path, const void *data, size_t size)
{
    int fd = sceKernelOpen(path, OS_WRITE_NEW, 0666);
    if (fd < 0)
        return fd;
    long result = sceKernelWrite(fd, data, size);
    sceKernelClose(fd);
    return result == (long)size ? 0 : -1;
}

uint64_t os_unix_time(void)
{
    os_time now = {0, 0};
    sceKernelGettimeofday(&now);
    return (uint64_t)now.tv_sec;
}

int os_thread(void **thread, void *(*entry)(void *), const char *name)
{
    int result = scePthreadCreate(thread, 0, entry, 0, name);
    if (result)
        vr_log("  thread %s: 0x%x\n", name, (uint32_t)result);
    return result;
}

/* ---- memory lent by the game ---- */

#define LENT_PAGES 8192 /* 512 MiB */
#define LENT_RANGES 16
static struct {
    uint8_t *base;
    size_t pages;
    uint8_t used[LENT_PAGES];
    os_mapping before[LENT_RANGES];
    int ranges;
    int number; /* goes up with each loan: a block of an old one does not touch the current one */
} g_lent;

void os_memory_lend(void *address, size_t size)
{
    uint64_t start = ((uint64_t)address + PAGE_64K - 1) & ~(PAGE_64K - 1);
    uint64_t end = ((uint64_t)address + size) & ~(PAGE_64K - 1);
    g_lent.pages = 0;
    g_lent.ranges = 0;
    g_lent.number++;
    for (uint64_t at = start; at < end;) {
        os_mapping map;
        memset(&map, 0, sizeof(map));
        int result = sceKernelVirtualQuery((const void *)at, 0, &map, sizeof(map));
        if (result || map.end <= at || g_lent.ranges == LENT_RANGES) {
            vr_log("  game memory: %X has no data (0x%x)\n", at, (uint32_t)result);
            os_memory_unlend();
            return;
        }
        map.start = at;
        map.end = map.end < end ? map.end : end;
        size_t length = map.end - map.start;
        int retyped = 0, protected_ = 0;
        if (map.type != MEMORY_TYPE)
            retyped = sceKernelMtypeprotect((void *)at, length, MEMORY_TYPE, PROTECTION);
        if (map.type == MEMORY_TYPE || retyped)
            protected_ = (map.protection & PROTECTION) == PROTECTION
                             ? 0 : sceKernelMprotect((void *)at, length, map.protection | PROTECTION);
        vr_log("  game memory: %X, %u KiB, type %d (change 0x%x), protection 0x%x (change 0x%x)\n",
               at, (uint32_t)(length >> 10), map.type, (uint32_t)retyped, (uint32_t)map.protection,
               (uint32_t)protected_);
        g_lent.before[g_lent.ranges++] = map;
        if (protected_) {
            os_memory_unlend();
            return;
        }
        at = map.end;
    }
    memset(g_lent.used, 0, sizeof(g_lent.used));
    g_lent.base = (uint8_t *)start;
    g_lent.pages = end > start ? (end - start) / PAGE_64K : 0;
    if (g_lent.pages > LENT_PAGES)
        g_lent.pages = LENT_PAGES;
}

void os_memory_unlend(void)
{
    for (int i = 0; i < g_lent.ranges; i++) {
        const os_mapping *map = &g_lent.before[i];
        void *at = (void *)map->start;
        if (map->type == MEMORY_TYPE ||
            sceKernelMtypeprotect(at, map->end - map->start, map->type, map->protection))
            sceKernelMprotect(at, map->end - map->start, map->protection);
    }
    g_lent.ranges = 0;
    g_lent.pages = 0;
}

static int lent_get(os_memory *memory)
{
    size_t need = memory->size / PAGE_64K, run = 0;
    for (size_t i = 0; i < g_lent.pages; i++) {
        run = g_lent.used[i] ? 0 : run + 1;
        if (run < need)
            continue;
        memory->address = g_lent.base + (i + 1 - need) * PAGE_64K;
        memory->lent = g_lent.number;
        memset(g_lent.used + i + 1 - need, 1, need);
        return 1;
    }
    return 0;
}

int os_memory_borrow(os_memory *memory, size_t size)
{
    *memory = (os_memory){.size = (size + PAGE_64K - 1) & ~(PAGE_64K - 1), .physical = -1};
    if (lent_get(memory)) {
        memset(memory->address, 0, memory->size);
        return 0;
    }
    *memory = (os_memory){.physical = -1};
    return -1;
}

size_t os_memory_left(void)
{
    int64_t where;
    size_t largest = 0;
    return sceKernelAvailableDirectMemorySize(0, (int64_t)sceKernelGetDirectMemorySize(), PAGE_64K, &where, &largest)
               ? 0 : largest;
}

int os_memory_get(os_memory *memory, size_t size)
{
    *memory = (os_memory){.size = (size + PAGE_64K - 1) & ~(PAGE_64K - 1), .physical = -1};
    if (lent_get(memory)) {
        memset(memory->address, 0, memory->size);
        return 0;
    }
    int64_t limit = (int64_t)sceKernelGetDirectMemorySize(), where;
    size_t largest = 0;
    int result = sceKernelAvailableDirectMemorySize(0, limit, PAGE_64K, &where, &largest);
    /* The game may still ask for some: the last of it is never ours. */
    if (!result && largest < memory->size + LEFT_FOR_THE_GAME)
        result = -1;
    else
        result = sceKernelAllocateDirectMemory(0, limit, memory->size, PAGE_64K, MEMORY_TYPE,
                                               &memory->physical);
    if (result) {
        size_t unused = 0;
        for (size_t i = 0; i < g_lent.pages; i++)
            unused += !g_lent.used[i];
        vr_log("  memory: %u KiB refused (0x%x); %u KiB left from the game and %u KiB from the system\n",
               (uint32_t)(memory->size >> 10), (uint32_t)result, (uint32_t)(unused * 64),
               (uint32_t)(largest >> 10));
        *memory = (os_memory){.physical = -1};
        return result;
    }
    result = sceKernelMapDirectMemory(&memory->address, memory->size, PROTECTION, 0,
                                      memory->physical, PAGE_64K);
    if (result) {
        vr_log("  memory: %u KiB could not be mapped (0x%x)\n", (uint32_t)(memory->size >> 10),
               (uint32_t)result);
        sceKernelReleaseDirectMemory(memory->physical, memory->size);
        *memory = (os_memory){.physical = -1};
        return result;
    }
    memset(memory->address, 0, memory->size);
    return 0;
}

void os_memory_free(os_memory *memory)
{
    if (!memory->address)
        return;
    if (memory->lent) {
        if (memory->lent == g_lent.number)
            memset(g_lent.used + ((uint8_t *)memory->address - g_lent.base) / PAGE_64K, 0,
                   memory->size / PAGE_64K);
    } else {
        sceKernelMunmap(memory->address, memory->size);
        sceKernelReleaseDirectMemory(memory->physical, memory->size);
    }
    *memory = (os_memory){.physical = -1};
}

int os_memory_peek(const void *address, size_t size)
{
    uint64_t at = (uint64_t)address, end = at + size;
    if (at < 0x10000 || end < at || at >> 47)
        return 0;
    while (at < end) {
        os_mapping map;
        memset(&map, 0, sizeof(map));
        if (sceKernelVirtualQuery((const void *)at, 0, &map, sizeof(map)) || map.start > at || map.end <= at ||
            !(map.protection & 1))
            return 0;
        at = map.end;
    }
    return 1;
}

int os_memory_readable(const void *address, size_t size)
{
    uint64_t at = (uint64_t)address, end = at + size;
    while (at < end) {
        os_mapping map;
        memset(&map, 0, sizeof(map));
        int result = sceKernelVirtualQuery((const void *)at, 0, &map, sizeof(map));
        if (!result && map.end > at && !(map.protection & 1))
            result = sceKernelMprotect((void *)map.start, map.end - map.start, map.protection | 1);
        vr_log("  game image: %X, type %d, protection 0x%x -> 0x%x\n", at, map.type,
               (uint32_t)map.protection, (uint32_t)result);
        if (result || map.end <= at)
            return 0;
        at = map.end;
    }
    return 1;
}
