/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Memory borrowed from the game (ps5/libraries/stream_os.c), with a fake libkernel that keeps the type
 * and protection of each page. Around the borrowed area there are forbidden pages: writing outside
 * it brings the case down. */
#define _GNU_SOURCE
/* The module's four memory functions get another name, so as not to replace ASan's. */
#include <string.h>
#define memcpy own_memcpy
#define memmove own_memmove
#define memset own_memset
#define memcmp own_memcmp
#include "../ps5/libraries/stream_os.c"
#undef memcpy
#undef memmove
#undef memset
#undef memcmp

#include "case.h"

#include <sys/mman.h>

#define K64 0x10000ull
#define PAGES 256u
#define GAME_TYPE 3
#define GAME_PROTECTION 0x31

static uint8_t *g_area; /* PAGES pages of 64 KiB with a forbidden one at each end */
static struct { int type, protection, mapped; } g_pages[PAGES];
static int64_t g_direct_left;
static int g_direct_out, g_map_fails, g_no_retype, g_no_protect, g_queries_left;

static size_t page_of(const void *address)
{
    return (size_t)((const uint8_t *)address - g_area) / K64;
}
static int same_page(size_t a, size_t b)
{
    return g_pages[a].type == g_pages[b].type && g_pages[a].protection == g_pages[b].protection &&
           g_pages[a].mapped == g_pages[b].mapped;
}

/* ---- libkernel ---- */

int sceKernelVirtualQuery(const void *address, int flags, os_mapping *out, size_t size)
{
    size_t page = page_of(address), first = page, last = page;
    (void)flags;
    if (size != sizeof(*out) || page >= PAGES || !g_pages[page].mapped || !g_queries_left)
        return (int)0x80020002;
    g_queries_left--;
    while (first && same_page(first - 1, page))
        first--;
    while (last + 1 < PAGES && same_page(last + 1, page))
        last++;
    *out = (os_mapping){.start = (uint64_t)(g_area + first * K64), .end = (uint64_t)(g_area + (last + 1) * K64),
                        .protection = g_pages[page].protection, .type = g_pages[page].type};
    return 0;
}
static int change(const void *address, size_t size, int type, int protection)
{
    size_t first = page_of(address);
    CHECK((uint64_t)address % K64 == 0 && size % K64 == 0 && first + size / K64 <= PAGES,
          "change outside the area");
    for (size_t i = first; i < first + size / K64; i++) {
        g_pages[i].protection = protection;
        if (type >= 0)
            g_pages[i].type = type;
    }
    return 0;
}
int sceKernelMprotect(const void *address, size_t size, int protection)
{
    return g_no_protect ? -1 : change(address, size, -1, protection);
}
int sceKernelMtypeprotect(const void *address, size_t size, int type, int protection)
{
    return g_no_retype ? -1 : change(address, size, type, protection);
}
size_t sceKernelGetDirectMemorySize(void) { return 1ull << 33; }
int sceKernelAllocateDirectMemory(int64_t start, int64_t end, size_t size, size_t align, int type,
                                  int64_t *physical)
{
    (void)start, (void)end;
    CHECK(align == K64 && type == 12 && size % K64 == 0);
    if ((int64_t)size > g_direct_left)
        return (int)0x80020023;
    g_direct_left -= (int64_t)size;
    g_direct_out++;
    *physical = 0x1000000;
    return 0;
}
int sceKernelMapDirectMemory(void **address, size_t size, int protection, int flags,
                             int64_t physical, size_t align)
{
    (void)flags;
    CHECK(protection == 0x33 && physical == 0x1000000);
    if (g_map_fails)
        return (int)0x8002000C;
    *address = aligned_alloc(align, size); /* from ASan: catches writes outside and use after free */
    return 0;
}
int sceKernelReleaseDirectMemory(int64_t physical, size_t size)
{
    CHECK(physical == 0x1000000);
    g_direct_left += (int64_t)size;
    g_direct_out--;
    return 0;
}
int sceKernelMunmap(void *address, size_t size)
{
    (void)size;
    free(address);
    return 0;
}
int sceKernelAvailableDirectMemorySize(int64_t start, int64_t end, size_t align, int64_t *physical,
                                       size_t *size)
{
    (void)start, (void)end, (void)align;
    *physical = 0, *size = (size_t)g_direct_left;
    return 0;
}
int scePthreadCreate(void **thread, const void *attributes, void *(*entry)(void *), void *arg,
                     const char *name)
{
    (void)thread, (void)attributes, (void)entry, (void)arg, (void)name;
    return -1;
}

/* ---- support ---- */

static void game_memory(void)
{
    uint8_t *raw = mmap(0, (PAGES + 3) * K64, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    g_area = (uint8_t *)(((uint64_t)raw + 2 * K64 - 1) & ~(K64 - 1));
    mprotect(g_area, PAGES * K64, PROT_READ | PROT_WRITE);
    for (size_t i = 0; i < PAGES; i++)
        g_pages[i].type = GAME_TYPE, g_pages[i].protection = GAME_PROTECTION, g_pages[i].mapped = 1;
    g_direct_left = 64 << 20;
    g_queries_left = 1000;
}
static int untouched(size_t from, size_t to) /* type and protection the game left */
{
    for (size_t i = from; i < to; i++)
        if (g_pages[i].type != GAME_TYPE || g_pages[i].protection != GAME_PROTECTION)
            return 0;
    return 1;
}
static int inside(const os_memory *m, size_t from, size_t to)
{
    uint8_t *at = m->address;
    return at >= g_area + from * K64 && at + m->size <= g_area + to * K64;
}

/* ---- cases ---- */

static void lend_and_use(void)
{
    os_memory m[4], extra;
    memset(g_area, 0xAA, PAGES * K64);
    os_memory_lend(g_area + 8 * K64, 16 * K64);
    CHECK(untouched(0, 8) && untouched(24, PAGES));
    for (size_t i = 8; i < 24; i++)
        CHECK(g_pages[i].type == 12 && (g_pages[i].protection & 0x33) == 0x33);
    const size_t sizes[] = {3 * K64, K64 + 1, 1, 10 * K64};
    for (int i = 0; i < 4; i++) {
        CHECK(!os_memory_get(&m[i], sizes[i]) && m[i].lent && inside(&m[i], 8, 24), "request %d", i);
        CHECK(m[i].size >= sizes[i] && m[i].size % K64 == 0);
        for (size_t b = 0; b < m[i].size; b += 997)
            CHECK(!((uint8_t *)m[i].address)[b], "did not come zeroed");
        memset(m[i].address, i + 1, m[i].size);
    }
    for (int i = 0; i < 4; i++) /* nobody on top of anybody */
        for (size_t b = 0; b < m[i].size; b += 997)
            CHECK(((uint8_t *)m[i].address)[b] == i + 1, "request %d overrun", i);
    for (size_t b = 0; b < 8 * K64; b += 997)
        CHECK(g_area[b] == 0xAA && g_area[24 * K64 + b] == 0xAA, "wrote outside what was borrowed");
    /* freed in the middle: the hole serves again, and only for what fits in it */
    void *hole = m[1].address;
    os_memory_free(&m[1]);
    CHECK(!m[1].address && !g_direct_out);
    CHECK(!os_memory_get(&extra, 3 * K64) && !extra.lent, "3 pages in a hole of 2");
    os_memory_free(&extra);
    CHECK(!os_memory_get(&extra, 2 * K64) && extra.address == hole);
    os_memory_free(&extra);
    os_memory_free(&extra); /* freeing again does nothing */
    os_memory_free(&m[0]), os_memory_free(&m[2]), os_memory_free(&m[3]);
    os_memory_unlend();
    CHECK(untouched(0, PAGES), "type or protection did not come back");
}

static void direct_memory(void)
{
    os_memory a, b, c;
    CHECK(!os_memory_get(&a, 5 * K64) && !a.lent && g_direct_out == 1); /* nothing borrowed */
    memset(a.address, 1, a.size);
    os_memory_lend(g_area, 4 * K64);
    CHECK(!os_memory_get(&b, 5 * K64) && !b.lent && g_direct_out == 2); /* does not fit in the loan */
    CHECK(!os_memory_get(&c, 4 * K64) && c.lent && g_direct_out == 2);
    os_memory_free(&a), os_memory_free(&b), os_memory_free(&c);
    CHECK(!g_direct_out && g_direct_left == 64 << 20);
    CHECK(os_memory_get(&a, 65 << 20) != 0 && !a.address && !a.lent); /* not in the system either */
    os_memory_free(&a);
    g_map_fails = 1;
    CHECK(os_memory_get(&a, 5 * K64) != 0 && !a.address && !g_direct_out, "leaked when mapping failed");
    os_memory_unlend();
    CHECK(untouched(0, PAGES));
    g_map_fails = 0;
    CHECK(!os_memory_get(&a, K64) && !a.lent); /* after giving it back, only from the system */
    os_memory_free(&a);
}

static void ragged(void)
{
    os_memory m;
    os_memory_lend(g_area + 100, 3 * K64); /* only whole pages count */
    CHECK(untouched(0, 1) && untouched(3, PAGES));
    CHECK(!os_memory_get(&m, 2 * K64) && m.lent && inside(&m, 1, 3));
    os_memory_free(&m);
    os_memory_unlend();
    os_memory_lend(g_area + 100, 1000);
    CHECK(!os_memory_get(&m, 1) && !m.lent);
    os_memory_free(&m);
    os_memory_lend(g_area, 0);
    CHECK(!os_memory_get(&m, 1) && !m.lent);
    os_memory_free(&m);
    CHECK(untouched(0, PAGES));
}

static void refusals(void)
{
    os_memory m;
    g_pages[6].type = 0; /* an area in pieces, with one that already serves and one unmapped */
    g_pages[2].type = 12, g_pages[2].protection = 0x33;
    os_memory_lend(g_area, 8 * K64);
    CHECK(!os_memory_get(&m, 8 * K64) && m.lent);
    os_memory_free(&m);
    os_memory_unlend();
    CHECK(g_pages[6].type == 0 && g_pages[2].type == 12 && g_pages[2].protection == 0x33);
    CHECK(untouched(0, 2) && untouched(3, 6) && untouched(7, PAGES));

    g_pages[5].mapped = 0;
    os_memory_lend(g_area, 8 * K64);
    CHECK(untouched(0, 2) && untouched(3, 5) && untouched(7, PAGES), "a changed stretch was left");
    CHECK(!os_memory_get(&m, K64) && !m.lent);
    os_memory_free(&m);
    g_pages[5].mapped = 1;

    g_no_retype = 1; /* without changing the type, the protection is enough */
    os_memory_lend(g_area + 7 * K64, 4 * K64);
    CHECK((g_pages[8].protection & 0x33) == 0x33 && g_pages[8].type == GAME_TYPE);
    os_memory_unlend();
    CHECK(untouched(7, PAGES));
    g_no_protect = 1;
    os_memory_lend(g_area + 7 * K64, 4 * K64);
    CHECK(!os_memory_get(&m, K64) && !m.lent, "lent without being able to write");
    os_memory_free(&m);
    g_no_retype = g_no_protect = 0;

    for (size_t i = 0; i < 40; i++) /* more stretches than the record holds */
        g_pages[20 + i].type = i % 2 ? 0 : GAME_TYPE;
    os_memory_lend(g_area + 20 * K64, 40 * K64);
    CHECK(!os_memory_get(&m, K64) && !m.lent);
    os_memory_free(&m);
    for (size_t i = 0; i < 40; i++)
        CHECK(g_pages[20 + i].type == (i % 2 ? 0 : GAME_TYPE), "stretch %zu did not come back", i);
}

/* The game asks for it back while the stream is still using it: freeing afterwards must not fail. */
static void return_while_used(void)
{
    os_memory m, next;
    os_memory_lend(g_area, 8 * K64);
    CHECK(!os_memory_get(&m, 4 * K64) && m.lent);
    os_memory_unlend();
    CHECK(untouched(0, PAGES));
    CHECK(!os_memory_get(&next, K64) && !next.lent); /* the area is not ours any more */
    os_memory_free(&next);
    os_memory_free(&m);
    CHECK(!m.address);
    os_memory_lend(g_area, 8 * K64);
    CHECK(!os_memory_get(&next, 8 * K64) && next.lent, "the area lent again came occupied");
}

/* As in teardown() with the GPU stuck: the old memory is only freed after another loan. */
static void free_after_new_loan(void)
{
    os_memory old, now, other;
    os_memory_lend(g_area, 8 * K64);
    CHECK(!os_memory_get(&old, 4 * K64) && old.lent);
    os_memory_unlend();
    os_memory_lend(g_area, 8 * K64);
    CHECK(!os_memory_get(&now, 4 * K64) && now.lent);
    os_memory_free(&old);
    CHECK(!os_memory_get(&other, 4 * K64));
    CHECK(other.address != now.address, "the same memory was handed to two owners");
}
static void free_after_moved_loan(void)
{
    os_memory old, now;
    os_memory_lend(g_area, 8 * K64);
    CHECK(!os_memory_get(&old, 4 * K64) && old.lent);
    os_memory_unlend();
    os_memory_lend(g_area + 9 * K64, 8 * K64); /* another address, higher up */
    CHECK(!os_memory_get(&now, K64) && now.lent);
    uint8_t *base = g_lent.base;
    size_t pages = g_lent.pages;
    os_memory_free(&old);
    CHECK(g_lent.base == base && g_lent.pages == pages, "the record of the loan was erased: %p, %zu",
          (void *)g_lent.base, g_lent.pages);
}

static void readable(void)
{
    g_pages[3].protection = 0x30; /* the GPU reads, the CPU does not */
    CHECK(os_memory_readable(g_area + 100, 6 * K64) == 1);
    CHECK(g_pages[3].protection == 0x31);
    CHECK(untouched(0, 3) && untouched(4, PAGES));
    g_pages[4].mapped = 0;
    CHECK(os_memory_readable(g_area, 4 * K64) == 1);
    CHECK(os_memory_readable(g_area, 4 * K64 + 1) == 0);
    g_pages[2].protection = 0, g_no_protect = 1;
    CHECK(os_memory_readable(g_area, 4 * K64) == 0);
}

static void own_functions(void)
{
    uint8_t a[64], b[64], wanted[64];
    srand(3);
    for (int n = 0; n < 20000; n++) {
        for (int i = 0; i < 64; i++)
            a[i] = b[i] = wanted[i] = (uint8_t)rand();
        size_t size = (size_t)rand() % 33, from = (size_t)rand() % 32, to = (size_t)rand() % 32;
        CHECK(own_memmove(a + to, a + from, size) == a + to);
        memmove(wanted + to, wanted + from, size);
        CHECK(!memcmp(a, wanted, 64), "memmove %zu %zu %zu", from, to, size);
        int sign = memcmp(a + to, b + to, size), own = own_memcmp(a + to, b + to, size);
        CHECK((sign > 0) == (own > 0) && (sign < 0) == (own < 0));
        own_memset(a + to, n, size), memset(wanted + to, n, size);
        own_memcpy(a + to, b, size), memcpy(wanted + to, b, size);
        CHECK(!memcmp(a, wanted, 64), "memset/memcpy");
    }
}

int main(void)
{
    game_memory();
    run_case("lend and use", lend_and_use);
    run_case("fall back to direct memory", direct_memory);
    run_case("misaligned or small area", ragged);
    run_case("mixed stretches and refusals from the system", refusals);
    run_case("give back while in use", return_while_used);
    run_case("free an old block after a new loan", free_after_new_loan);
    run_case("free an old block with the area elsewhere", free_after_moved_loan);
    run_case("a picture the CPU could not read", readable);
    run_case("own memcpy, memmove, memset and memcmp", own_functions);
    return finish("memory");
}
