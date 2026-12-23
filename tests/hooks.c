/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * hooks.c reading the files of a game: made-up executables, plain and signed, whole and damaged. The source
 * is included whole, to reach what is inside it. */
#include "../ps5/libraries/hooks.c"

#include "case.h"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

int64_t host_pread(int fd, void *data, size_t size, int64_t offset) __asm__("pread");

/* ---- what is imitated ---- */

static void *g_resolved; /* what the search by name finds */

long sceKernelPread(int fd, void *data, size_t size, int64_t offset) { return host_pread(fd, data, size, offset); }
/* The entries of Linux, written as the console does. */
int sceKernelGetdents(int fd, char *data, int size)
{
    char linux_[2048];
    long got = syscall(SYS_getdents64, fd, linux_, sizeof(linux_));
    int used = 0;
    for (long at = 0; at < got; at += *(uint16_t *)(linux_ + at + 16)) {
        const char *name = linux_ + at + 19;
        int length = (int)(8 + strlen(name) + 1 + 3) & ~3;
        CHECK(used + length <= size);
        memset(data + used, 0, (size_t)length);
        *(uint16_t *)(data + used + 4) = (uint16_t)length;
        data[used + 6] = linux_[at + 18];
        data[used + 7] = (char)strlen(name);
        strcpy(data + used + 8, name);
        used += length;
    }
    return got < 0 ? -1 : used;
}
int sceKernelMprotect(const void *address, size_t size, int protection)
{
    (void)address, (void)size, (void)protection;
    return 0;
}
void *sceKernelGetProcParam(void) { return 0; }
int sceKernelGetModuleList(int *list, size_t capacity, size_t *count)
{
    (void)capacity;
    list[0] = 1;
    *count = 1;
    return 0;
}
int sceKernelDlsym(int module, const char *name, void **address)
{
    (void)module, (void)name;
    *address = g_resolved;
    return 0;
}
int sceKernelGetModuleInfo(int module, void *info) { (void)module, (void)info; return -1; }
int vr_link_active(void) { return 0; }

/* ---- a made-up game ---- */

#define SELF_HEADER 0x400 /* what the signed one has before the same content */
#define DYNAMIC 0x100
#define STRINGS 0x200
#define SYMBOLS 0x300
#define RELOCS 0x400
#define SIZE 0x600

static uint8_t g_file[SELF_HEADER + SIZE];
static size_t g_length;
static uint64_t g_got[8]; /* where the game keeps the pointers it imports */

static void put16(size_t at, uint16_t value) { memcpy(g_file + at, &value, 2); }
static void put32(size_t at, uint32_t value) { memcpy(g_file + at, &value, 4); }
static void put64(size_t at, uint64_t value) { memcpy(g_file + at, &value, 8); }

/* Where the content of the ELF starts, in the signed one. */
static size_t g_content;

static void dynamic_entry(int index, uint64_t tag, uint64_t value)
{
    put64(g_content + DYNAMIC + (size_t)index * 16, tag);
    put64(g_content + DYNAMIC + (size_t)index * 16 + 8, value);
}

/* Three imports: the first two hooked functions and one that is not ours; then one that is not a jump slot. */
static void make(int is_self)
{
    memset(g_file, 0, sizeof(g_file));
    g_content = is_self ? SELF_HEADER : 0;
    g_length = g_content + SIZE;
    size_t elf = 0;
    if (is_self) {
        put32(0, 0xEEF51454);
        put16(0x18, 1);
        put64(0x20, 0x800); /* data, not protected, of the first segment of the ELF */
        put64(0x28, SELF_HEADER);
        elf = 0x40;
    }
    put32(elf, 0x464C457F);
    put64(elf + 0x20, 0x40); /* the segments follow */
    put16(elf + 0x38, 2);
    size_t load = elf + 0x40, dynamic = load + sizeof(elf_phdr);
    put32(load, PT_LOAD);
    put32(load + 4, 5);
    put64(load + 32, SIZE); /* filesz */
    put64(load + 40, SIZE); /* memsz: the code of the module */
    put32(dynamic, PT_DYNAMIC);
    put64(dynamic + 16, DYNAMIC);
    put64(dynamic + 32, 8 * 16);

    const char *nids[3] = {g_table[0].nid, g_table[1].nid, "AAAAAAAAAAA"};
    size_t at = 1;
    for (int i = 0; i < 3; i++) {
        put32(g_content + SYMBOLS + (size_t)(i + 1) * 24, (uint32_t)at);
        at += (size_t)snprintf((char *)g_file + g_content + STRINGS + at, 32, "%s#A#B", nids[i]) + 1;
    }
    for (int i = 0; i < 4; i++) {
        size_t reloc = g_content + RELOCS + (size_t)i * 24;
        put64(reloc, (uint64_t)i * 8);
        put64(reloc + 8, (uint64_t)(i < 3 ? i + 1 : 1) << 32 | (i < 3 ? R_X86_64_JUMP_SLOT : 1));
    }
    dynamic_entry(0, DT_STRTAB, STRINGS);
    dynamic_entry(1, DT_STRSZ, at);
    dynamic_entry(2, DT_SYMTAB, SYMBOLS);
    dynamic_entry(3, DT_SCE_SYMTABSZ, 4 * 24);
    dynamic_entry(4, DT_JMPREL, RELOCS);
    dynamic_entry(5, DT_PLTRELSZ, 4 * 24);
    for (int i = 0; i < 8; i++)
        g_got[i] = 0x1000u + (uint64_t)i * 0x100; /* the originals, outside the module */
}

static int install_made(size_t length)
{
    char path[] = "/tmp/othervisor-hooks-XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0 && write(fd, g_file, length) == (long)length);
    close(fd);
    int result = install_file(path, (uint64_t)g_got);
    unlink(path);
    return result;
}

static void patched_as_they_should(void)
{
    CHECK(g_slot_count == 2, "%zu", g_slot_count);
    for (int i = 0; i < 2; i++) {
        CHECK(g_got[i] == (uint64_t)g_table[i].hook, "import %d not replaced", i);
        CHECK(*g_table[i].original == (void *)(0x1000u + (uintptr_t)i * 0x100), "original %d", i);
    }
    CHECK(g_got[2] == 0x1200 && g_got[3] == 0x1300, "another import changed");
}

static void nothing_patched(const char *why, size_t length)
{
    CHECK(!g_slot_count, "%s (%zu bytes): %zu slots", why, length, g_slot_count);
    for (int i = 0; i < 4; i++)
        CHECK(g_got[i] == 0x1000u + (uint64_t)i * 0x100, "%s: import %d changed", why, i);
}

/* ---- cases ---- */

static void plain(void)
{
    make(0);
    CHECK(install_made(g_length));
    patched_as_they_should();
    vr_hooks_remove();
    CHECK(g_got[0] == 0x1000 && g_got[1] == 0x1100, "not put back");
}

/* The tables of a large game: only what is needed of them is read. */
static void large_tables(void)
{
    make(0);
    dynamic_entry(1, DT_STRSZ, 0x900000);
    dynamic_entry(3, DT_SCE_SYMTABSZ, 0x600000);
    CHECK(install_made(g_length));
    patched_as_they_should();
}

/* The second function is not called through a jump: the game keeps its address. */
static void kept_address(void)
{
    make(0);
    dynamic_entry(5, DT_PLTRELSZ, 24);
    dynamic_entry(6, DT_RELA, RELOCS + 24);
    dynamic_entry(7, DT_RELASZ, 3 * 24);
    put64(RELOCS + 24 + 8, 2ull << 32 | R_X86_64_GLOB_DAT);
    CHECK(install_made(g_length));
    patched_as_they_should();
}

static void signed_file(void)
{
    make(1);
    CHECK(install_made(g_length));
    patched_as_they_should();
}

static void signed_as_ps4(void)
{
    make(1);
    put32(0, 0x1D3D154F);
    CHECK(install_made(g_length));
    patched_as_they_should();
}

/* The short jump of the first import was changed; the one of the second is as the linker wrote it. */
static void skipped(const uint8_t first[6], uint32_t pushed, int mended)
{
    static uint8_t memory[SIZE] __attribute__((aligned(PAGE)));
    enum { JUMP = 0x540, SLOT = 0x500 };
    make(0);
    for (int i = 0; i < 2; i++) {
        size_t jump = JUMP + (size_t)i * 16, slot = SLOT + (size_t)i * 8;
        put64(RELOCS + (size_t)i * 24, slot);
        put64(slot, jump + 6);
        g_file[jump] = 0xFF;
        g_file[jump + 1] = 0x25;
        put32(jump + 2, (uint32_t)(slot - jump - 6));
        g_file[jump + 6] = 0x68;
        put32(jump + 7, (uint32_t)i);
    }
    memcpy(g_file + JUMP, first, 6);
    put32(JUMP + 7, pushed);
    memcpy(memory, g_file, SIZE);
    *(uint64_t *)(memory + SLOT) = 0x1000;
    *(uint64_t *)(memory + SLOT + 8) = 0x1100;
    char path[] = "/tmp/othervisor-hooks-XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0 && write(fd, g_file, g_length) == (long)g_length);
    close(fd);
    CHECK(install_file(path, (uint64_t)memory));
    unlink(path);
    if (mended) {
        CHECK(memory[JUMP] == 0xFF && memory[JUMP + 1] == 0x25 && memory[JUMP + 6] == 0x68);
        CHECK(*(int32_t *)(memory + JUMP + 2) == SLOT - JUMP - 6, "%d", *(int32_t *)(memory + JUMP + 2));
    } else {
        CHECK(!memcmp(memory + JUMP, g_file + JUMP, 16), "changed something that is not a jump");
    }
    CHECK(!memcmp(memory + JUMP + 16, g_file + JUMP + 16, 16), "one that was right changed");
}

static void skipped_function(void)
{
    static const uint8_t jump[6] = {0xE9, 0x77, 0, 0, 0, 0x90}, answer[6] = {0xB8, 1, 0, 2, 0x80, 0xC3},
                         zero[6] = {0x31, 0xC0, 0xC3, 0x90, 0x90, 0x90};
    skipped(jump, 0, 1);
    skipped(answer, 0, 1);
    skipped(zero, 0, 1);
    skipped(answer, 7, 0); /* the number of another import: this is not its jump */
}

static void protected_segment(void)
{
    make(1);
    put64(0x20, 0x800 | 2);
    CHECK(install_made(g_length));
    nothing_patched("protected", g_length);
}

static void not_resolved_yet(void)
{
    make(0);
    g_got[0] = (uint64_t)g_got + 16; /* still pointing into the module */
    g_resolved = 0;
    CHECK(install_made(g_length));
    CHECK(g_got[0] == (uint64_t)g_got + 16 && g_got[1] == (uint64_t)g_table[1].hook);
    g_resolved = (void *)0x2000;
    vr_hooks_finish(); /* its library is loaded now */
    CHECK(g_got[0] == (uint64_t)g_table[0].hook && *g_table[0].original == (void *)0x2000);
}

static void cut_short(void)
{
    for (int is_self = 0; is_self < 2; is_self++) {
        make(is_self);
        size_t needed = g_content + RELOCS;
        for (size_t length = 0; length < needed; length += 16) {
            install_made(length);
            nothing_patched(is_self ? "signed, cut" : "cut", length);
        }
    }
}

static void damaged(void)
{
    struct {
        const char *what;
        size_t at;
        uint64_t value;
        int width;
    } const changes[] = {
        {"magic", 0, 0x12345678, 4},
        {"too many segments", 0x38, 0xFFFF, 2},
        {"segments past the header", 0x20, 0x3000, 8},
        {"huge dynamic table", 0x40 + sizeof(elf_phdr) + 32, 1u << 30, 8},
        {"dynamic table not in the file", 0x40 + sizeof(elf_phdr) + 16, 1u << 30, 8},
        {"strings not in the file", DYNAMIC + 0 * 16 + 8, 1u << 30, 8},
        {"relocations not in the file", DYNAMIC + 4 * 16 + 8, 1u << 30, 8},
        {"no symbol size", DYNAMIC + 3 * 16 + 8, 0, 8},
    };
    for (size_t i = 0; i < sizeof(changes) / sizeof(*changes); i++) {
        make(0);
        memcpy(g_file + changes[i].at, &changes[i].value, (size_t)changes[i].width);
        install_made(g_length);
        nothing_patched(changes[i].what, g_length);
    }
    make(0); /* names and symbols outside their tables are skipped */
    put32(SYMBOLS + 24, 0x7FFFFFFF);
    put64(RELOCS + 24 + 8, (uint64_t)1000 << 32 | R_X86_64_JUMP_SLOT);
    install_made(g_length);
    nothing_patched("outside the tables", g_length);
}

/* An engine that keeps its plugins where nobody expected. */
static void plugin_anywhere(void)
{
    char root[64] = "/tmp/othervisor-game-XXXXXX", path[PATH], wanted[PATH];
    CHECK(mkdtemp(root) != 0);
    strcat(root, "/");
    static const char *const folders[] = {"data", "engine", "engine/binaries", "engine/binaries/vr.prx.d"};
    for (int i = 0; i < 4; i++) {
        snprintf(path, sizeof(path), "%s%s", root, folders[i]);
        CHECK(!mkdir(path, 0700));
    }
    snprintf(wanted, sizeof(wanted), "%sengine/binaries/vr.prx", root);
    CHECK(!find_file(root, "vr.prx", path), "found before it was there");
    FILE *file = fopen(wanted, "w");
    CHECK(file && !fclose(file));
    CHECK(find_file(root, "vr.prx", path) && !strcmp(path, wanted), "%s", path);
    CHECK(!find_file(root, "vr.pr", path) && !find_file("/nowhere/", "vr.prx", path));
    unlink(wanted);
    for (int i = 4; i--;) {
        snprintf(path, sizeof(path), "%s%s", root, folders[i]);
        rmdir(path);
    }
    rmdir(root);
}

static void missing_file(void)
{
    CHECK(!install_file("/nowhere/eboot.bin", 0));
}

int main(void)
{
    run_case("a plain executable", plain);
    run_case("tables larger than the memory for them", large_tables);
    run_case("an address kept by the game", kept_address);
    run_case("a signed executable", signed_file);
    run_case("signed with the header of a PS4", signed_as_ps4);
    run_case("a function this copy skips", skipped_function);
    run_case("a protected segment is left alone", protected_segment);
    run_case("an import resolved later", not_resolved_yet);
    run_case("files cut short", cut_short);
    run_case("damaged files", damaged);
    run_case("a file that is not there", missing_file);
    run_case("a plugin in any folder", plugin_anywhere);
    return finish("hooks");
}
