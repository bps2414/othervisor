/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The bit of libkernel that the streaming modules use, on Linux, for the tests. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

const char othervisor_build[] = "test";
int host_loss; /* per thousand: packets the PS5 "sends" and that vanish */
uint64_t host_skew = 5000000000ull; /* the PS5 clock is not the headset's */

uint64_t sceKernelGetProcessTime(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000 + (uint64_t)t.tv_nsec / 1000 + host_skew;
}
int sceKernelDebugOutText(int channel, const char *text)
{
    (void)channel;
    if (getenv("OTHERVISOR_LOG"))
        fputs(text, stderr);
    return 0;
}
int scePthreadGetthreadid(void) { return 1; }
int sceKernelSendNotificationRequest(int a, void *b, size_t c, int d)
{
    (void)a, (void)b, (void)c, (void)d;
    return 0;
}
int sceKernelOpen(const char *path, int flags, int mode)
{
    return open(path, flags ? O_WRONLY | O_CREAT | O_TRUNC : O_RDONLY, mode);
}
int sceKernelClose(int fd) { return close(fd); }
long sceKernelRead(int fd, void *data, size_t size) { return read(fd, data, size); }
long sceKernelWrite(int fd, const void *data, size_t size) { return write(fd, data, size); }
int sceKernelUsleep(uint32_t us) { return usleep(us); }
int sceKernelGettimeofday(struct timeval *now) { return gettimeofday(now, 0); }
int scePthreadJoin(void *thread, void **result) { return pthread_join((pthread_t)thread, result); }

long os_read_file(const char *path, char *out, size_t size)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    long result = read(fd, out, size - 1);
    close(fd);
    out[result > 0 ? result : 0] = '\0';
    return result;
}
int os_write_file(const char *path, const void *data, size_t size)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0)
        return -1;
    long result = write(fd, data, size);
    close(fd);
    return result == (long)size ? 0 : -1;
}
uint64_t os_unix_time(void) { return (uint64_t)time(0); }
int os_thread(void **thread, void *(*entry)(void *), const char *name)
{
    (void)name;
    return pthread_create((pthread_t *)thread, 0, entry, 0);
}

/* stream_net.c is compiled with -Dsendto=host_sendto */
int64_t host_sendto(int fd, const void *data, size_t size, int flags, const void *to,
                    uint32_t length)
{
    static __thread unsigned seed = 7;
    int loss = __atomic_load_n(&host_loss, __ATOMIC_RELAXED);
    if (loss && rand_r(&seed) % 1000 < loss)
        return (int64_t)size;
    return sendto(fd, data, size, flags, to, length);
}

/* from stream_main.c and stream_venc.c */
void venc_size(uint32_t *width, uint32_t *height, uint32_t *codec)
{
    *width = 2560, *height = 1440, *codec = 1;
}
size_t stream_status(char *out, size_t size)
{
    (void)out, (void)size;
    return 0;
}
uint32_t stream_fps(void) { return 60; }
int net_may_call(void) { return 1; }
int host_marks;
void stream_mark(void) { host_marks++; }
