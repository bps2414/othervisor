/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * What the streaming uses from libkernel, plus the helpers libc would give. */
#pragma once

#include "common.h"

typedef struct {
    int64_t tv_sec;
    int64_t tv_usec;
} os_time;

/* OTHERVISOR_HOST: the same sources built on Linux, only for the tests. */
#ifdef OTHERVISOR_HOST
enum { OS_INET_SIZE = 2, OS_INET = 0, OS_SOCKET = 1, OS_BROADCAST = 6, OS_SEND_BUFFER = 7,
       OS_RECEIVE_BUFFER = 8, OS_RECEIVE_TIMEOUT = 20, OS_SEND_TIMEOUT = 21, OS_NO_WAIT = 0x40,
       OS_IP = 0, OS_SERVICE = 1 };
#else
enum { OS_INET_SIZE = 16, OS_INET = 2, OS_SOCKET = 0xFFFF, OS_BROADCAST = 0x20,
       OS_SEND_BUFFER = 0x1001, OS_RECEIVE_BUFFER = 0x1002, OS_SEND_TIMEOUT = 0x1005,
       OS_RECEIVE_TIMEOUT = 0x1006, OS_NO_WAIT = 0x80, OS_IP = 0, OS_SERVICE = 3 };
#endif

typedef struct {
    uint8_t size, family;
    uint16_t port;    /* network order */
    uint32_t address; /* network order */
    uint8_t zero[8];
} os_address;
_Static_assert(sizeof(os_address) == 16, "sockaddr_in");

int sceKernelOpen(const char *path, int flags, int mode);
int sceKernelClose(int fd);
long sceKernelRead(int fd, void *data, size_t size);
long sceKernelWrite(int fd, const void *data, size_t size);
int sceKernelUsleep(uint32_t microseconds);
int sceKernelGettimeofday(os_time *now);
size_t sceKernelGetDirectMemorySize(void);
int sceKernelAllocateDirectMemory(int64_t start, int64_t end, size_t size, size_t align, int type,
                                  int64_t *physical);
int sceKernelMapDirectMemory(void **address, size_t size, int protection, int flags,
                             int64_t physical, size_t align);
int sceKernelReleaseDirectMemory(int64_t physical, size_t size);
int sceKernelMunmap(void *address, size_t size);
int sceKernelMprotect(const void *address, size_t size, int protection);
int sceKernelMtypeprotect(const void *address, size_t size, int type, int protection);
int sceKernelAvailableDirectMemorySize(int64_t start, int64_t end, size_t align, int64_t *physical,
                                       size_t *size);
typedef struct {
    uint64_t start, end;
    int64_t physical;
    int protection, type;
    uint32_t flags;
    char name[36];
} os_mapping; /* the same size libSceVenc and libSceAgc pass */
_Static_assert(sizeof(os_mapping) == 0x48, "os_mapping");
int sceKernelVirtualQuery(const void *address, int flags, os_mapping *out, size_t size);
int sceKernelLoadStartModule(const char *path, size_t args, const void *argp, uint32_t flags,
                             void *option, int *result);
const char *sceKernelGetFsSandboxRandomWord(void);
int scePthreadCreate(void **thread, const void *attributes, void *(*entry)(void *), void *arg,
                     const char *name);
int scePthreadJoin(void *thread, void **result);
int sceKernelCreateSema(void **sema, const char *name, uint32_t attributes, int start, int max,
                        const void *option);
int sceKernelWaitSema(void *sema, int need, uint32_t *timeout_us);
int sceKernelSignalSema(void *sema, int count);
int getpid(void);

int *__error(void);
int socket(int domain, int type, int protocol);
int close(int fd);
int setsockopt(int fd, int level, int name, const void *value, uint32_t size);
int64_t sendto(int fd, const void *data, size_t size, int flags, const void *to, uint32_t length);
int64_t recvfrom(int fd, void *data, size_t size, int flags, void *from, uint32_t *length);

#define OS_READ 0x0000
#define OS_WRITE_NEW 0x0601 /* WRONLY | CREAT | TRUNC */

/* The compiler may emit calls to these four even without a libc. */
void *memcpy(void *restrict to, const void *restrict from, size_t size);
void *memmove(void *to, const void *from, size_t size);
void *memset(void *to, int value, size_t size);
int memcmp(const void *a, const void *b, size_t size);

/* The whole file, up to size - 1 bytes, ended with a zero. -1 = did not open. */
long os_read_file(const char *path, char *out, size_t size);
int os_write_file(const char *path, const void *data, size_t size);
uint64_t os_unix_time(void); /* seconds */
int os_thread(void **thread, void *(*entry)(void *), const char *name);

typedef struct {
    void *address;
    size_t size;
    int64_t physical;
    int lent; /* number of the loan; 0 = from the system */
} os_memory;

/* Memory the game reserved and does not use: Village leaves nothing free in the system. Good until
 * os_memory_unlend, which puts the type and the protection back as they were. */
void os_memory_lend(void *address, size_t size);
void os_memory_unlend(void);

/* Direct memory both the CPU and the GPU see: the lent one first, then the system's. 0 = ok. */
int os_memory_get(os_memory *memory, size_t size);
int os_memory_borrow(os_memory *memory, size_t size); /* only from what the game lent */
size_t os_memory_left(void); /* the largest piece the system still has */
void os_memory_free(os_memory *memory);
/* 1 = the CPU can read the whole range; asks for the permission if it is missing. */
/* 1 = mapped and readable as it is. Says and changes nothing: for addresses that may be anything. */
int os_memory_peek(const void *address, size_t size);
int os_memory_readable(const void *address, size_t size);
