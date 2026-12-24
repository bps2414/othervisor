/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The log of the calls. It always goes to the klog and, if the sandbox of the game allows, to a file
 * too. Does not use libc: it runs inside module_start. */
#include "common.h"

#include <stdarg.h>

int sceKernelDebugOutText(int channel, const char *text);
int sceKernelOpen(const char *path, int flags, int mode);
long sceKernelRead(int fd, void *data, size_t size);
long sceKernelWrite(int fd, const void *data, size_t size);
int sceKernelClose(int fd);
uint64_t sceKernelGetProcessTime(void);
int sceKernelSendNotificationRequest(int device, void *request, size_t size, int blocking);
int scePthreadGetthreadid(void);
int getpid(void);

#define LOG_FLAGS (0x0001 | 0x0008 | 0x0200) /* WRONLY | APPEND | CREAT (FreeBSD) */
#define MAX_LINES 20000

static const char *g_module = "?";
static int g_fd = -1;
static uint32_t g_lines;
static char g_title[16];

typedef struct {
    char *at;
    char *end;
} text_out;

static void put(text_out *out, char c)
{
    if (out->at < out->end)
        *out->at++ = c;
}

static void put_text(text_out *out, const char *text)
{
    for (text = text ? text : "(null)"; *text; text++)
        put(out, *text);
}

static void put_number(text_out *out, uint64_t value, unsigned base)
{
    char digits[24];
    int count = 0;
    do {
        digits[count++] = "0123456789abcdef"[value % base];
        value /= base;
    } while (value);
    while (count)
        put(out, digits[--count]);
}

static void format(text_out *out, const char *fmt, va_list args)
{
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            put(out, *fmt);
            continue;
        }
        switch (*++fmt) {
        case 's':
            put_text(out, va_arg(args, const char *));
            break;
        case 'd': {
            int64_t value = va_arg(args, int);
            if (value < 0)
                put(out, '-');
            put_number(out, (uint64_t)(value < 0 ? -value : value), 10);
            break;
        }
        case 'u':
            put_number(out, va_arg(args, unsigned), 10);
            break;
        case 'x':
            put_number(out, va_arg(args, unsigned), 16);
            break;
        case 'X':
            put_number(out, va_arg(args, uint64_t), 16);
            break;
        default:
            return;
        }
    }
}

size_t vr_text(char *buffer, size_t size, const char *fmt, ...)
{
    text_out out = {buffer, buffer + size - 1};
    va_list args;
    va_start(args, fmt);
    format(&out, fmt, args);
    va_end(args);
    *out.at = '\0';
    return (size_t)(out.at - buffer);
}

void vr_log(const char *fmt, ...)
{
    if (__atomic_fetch_add(&g_lines, 1, __ATOMIC_RELAXED) >= MAX_LINES)
        return;

    char line[512];
    text_out out = {line, line + sizeof(line) - 2};
    put_text(&out, "[OTHERVISOR] ");
    put_text(&out, g_module);
    put(&out, ' ');
    put_number(&out, sceKernelGetProcessTime() / 1000, 10);
    put_text(&out, "ms t");
    put_number(&out, (uint32_t)scePthreadGetthreadid(), 10);
    put(&out, ' ');

    va_list args;
    va_start(args, fmt);
    format(&out, fmt, args);
    va_end(args);
    if (out.at[-1] != '\n')
        *out.at++ = '\n';
    *out.at = '\0';

    sceKernelDebugOutText(0, line);
    if (g_fd >= 0)
        sceKernelWrite(g_fd, line, (size_t)(out.at - line));
}

/* The first 4 times and then only at powers of 2: functions called on every frame must not flood the klog
 * or slow the game down. */
int vr_should_log(uint32_t *counter)
{
    uint32_t count = __atomic_add_fetch(counter, 1, __ATOMIC_RELAXED);
    return count <= 4 || (count & (count - 1)) == 0;
}

void vr_zero(void *dst, size_t size)
{
    for (volatile uint8_t *at = dst; size; size--)
        *at++ = 0;
}

uint64_t vr_time_us(void)
{
    return sceKernelGetProcessTime();
}

/* With no implementation behind it, a function gives a default answer. Said once for each, in a word that is easy
 * to look for: a game that misbehaves most likely needed one of them. */
__attribute__((used)) void vr_enter(vr_entry *entry, const uint64_t *regs, uint64_t caller)
{
    if (entry->is_default && !__atomic_load_n(&entry->count, __ATOMIC_RELAXED))
        vr_log("UNANSWERED %s %s\n", entry->lib, entry->name);
    if (!vr_should_log(&entry->count))
        return;
    vr_log("%s:%s #%u (%X, %X, %X, %X, %X, %X) from %X\n", entry->lib, entry->name,
           entry->count, regs[0], regs[1], regs[2], regs[3], regs[4], regs[5], caller);
}

static void read_title_id(char out[16])
{
    static char json[32768];
    static const char key[] = "\"titleId\"";
    vr_text(out, 16, "?");
    int fd = sceKernelOpen("/app0/sce_sys/param.json", 0, 0);
    if (fd < 0)
        return;
    long size = sceKernelRead(fd, json, sizeof(json) - 1);
    sceKernelClose(fd);
    for (long i = 0; i + (long)sizeof(key) < size; i++) {
        size_t matched = 0;
        while (key[matched] && json[i + (long)matched] == key[matched])
            matched++;
        if (key[matched])
            continue;
        const char *at = json + i + matched;
        while (*at && *at != '"')
            at++;
        int length = 0;
        for (at += *at == '"'; *at && *at != '"' && length < 15; at++)
            out[length++] = *at;
        out[length] = '\0';
        return;
    }
}

static void notify(const char *text)
{
    static struct {
        char header[45];
        char message[3075];
    } request;
    vr_text(request.message, sizeof(request.message), "%s", text);
    int result = sceKernelSendNotificationRequest(0, &request, sizeof(request), 0);
    if (result < 0)
        vr_log("on-screen notice refused: 0x%x\n", (uint32_t)result);
}

const char *vr_title(void)
{
    return g_title;
}

void vr_log_start(const char *module)
{
    static const char *const folders[] = {"/data/othervisor", "/temp0", "/download0"};
    char text[128];
    g_module = module;

    for (size_t i = 0; i < sizeof(folders) / sizeof(*folders) && g_fd < 0; i++) {
        vr_text(text, sizeof(text), "%s/%s.log", folders[i], module);
        g_fd = sceKernelOpen(text, LOG_FLAGS, 0666);
        vr_log("log in %s: %s0x%x\n", text, g_fd < 0 ? "error " : "fd ", (uint32_t)g_fd);
    }
}

void vr_module_start(const char *module)
{
    char *title = g_title, text[128];
    vr_log_start(module);
    read_title_id(title);
    vr_log("=== loaded: title=%s pid=%d build=%s\n", title, getpid(), othervisor_build);
    vr_text(text, sizeof(text), "Othervisor: %s loaded in %s", module, title);
    notify(text);
}
