/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Virtual controller through libScePad and libSceMbus. The order of the calls and the data format come from
 * OmniPad-PS5 (GPL-3.0, github.com/diegobarbosaa/OmniPad-PS5), without the part that enters the process of
 * the home screen. */
#include "controller.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <ps5/kernel.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/sysctl.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    uint32_t buttons;
    uint8_t stick[4], trigger[2], reserved0[2];
    float orientation[4], acceleration[3], angular_velocity[3];
    uint8_t touch[24];
    int32_t connected;
    uint64_t timestamp;
    uint8_t extension[16];
    uint8_t connected_count, reserved1[15];
} pad_report;
_Static_assert(offsetof(pad_report, connected) == 0x4C, "connected");
_Static_assert(offsetof(pad_report, timestamp) == 0x50, "timestamp");
_Static_assert(offsetof(pad_report, connected_count) == 0x68, "connected_count");
_Static_assert(sizeof(pad_report) == 0x78, "pad_report");

#define DUALSENSE 3
#define PENDING 0x803B0006u /* created; the system wants to know whose it is */

int sceUserServiceInitialize(void *params);
int sceUserServiceGetForegroundUser(int32_t *user);
uint64_t sceKernelGetProcessTime(void);

static int (*g_add)(void *, int);
static int (*g_insert)(int, const void *);
static int (*g_delete)(int);
static int (*g_bind)(uint64_t, int);
static int (*g_unplug)(uint64_t);
static int g_handles[2]; /* what the creation returned and the number of the device: the one that accepts */
static uint64_t g_device;
static int32_t g_user;
static void (*g_log)(const char *);

static void say(const char *format, long long a, long long b)
{
    char line[200];
    snprintf(line, sizeof(line), format, a, b);
    if (g_log)
        g_log(line);
}

static uint64_t now_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000;
}

static int load(void)
{
    if (g_add)
        return 0;
    void *pad = dlopen("libScePad.sprx", RTLD_NOW | RTLD_GLOBAL);
    void *bus = dlopen("libSceMbus.sprx", RTLD_NOW | RTLD_GLOBAL);
    int (*initialize)(void) = pad ? (int (*)(void))dlsym(pad, "scePadInit") : 0;
    int (*privilege)(int) = pad ? (int (*)(int))dlsym(pad, "scePadSetProcessPrivilege") : 0;
    if (!initialize || !privilege)
        return -1;
    g_insert = (int (*)(int, const void *))dlsym(pad, "scePadVirtualDeviceInsertData");
    g_delete = (int (*)(int))dlsym(pad, "scePadVirtualDeviceDeleteDevice");
    if (bus) {
        g_bind = (int (*)(uint64_t, int))dlsym(bus, "sceMbusBindDeviceWithUserId");
        g_unplug = (int (*)(uint64_t))dlsym(bus, "sceMbusDisconnectDevice");
    }
    sceUserServiceInitialize(0);
    say("controller: scePadInit 0x%llx, privilege 0x%llx", initialize(), privilege(1));
    g_add = (int (*)(void *, int))dlsym(pad, "scePadVirtualDeviceAddDevice");
    return g_add && g_insert && g_delete ? 0 : -1;
}

static int prepare(void)
{
    static int allowed;
    uint8_t all[16];
    memset(all, 0xFF, sizeof(all));
    /* Only the permissions: with another identity firmware 13.60 refuses (0x803b0001). */
    if (!allowed && kernel_set_ucred_caps(-1, all))
        say("controller: no permission from the system", 0, 0);
    allowed = 1;
    if (load()) {
        say("controller: functions of libScePad not found", 0, 0);
        return -1;
    }
    return 0;
}

/* ---- what the system did with the controllers ----
 *
 * The number of a device only shows up in the log of the kernel. The memory that log lives in is read whole
 * every time: /dev/klog and the server on port 3232 give each line to a single reader, and right after the
 * console starts that reader may be someone else. */

#define VIRTUAL_TYPE 22
#define NOBODY 0
#define DEVICES 32
typedef struct {
    uint64_t id;
    int32_t owner; /* NOBODY = the system is asking who uses it */
} bus_device;

static struct {
    bus_device devices[DEVICES]; /* virtual ones still connected, oldest first */
    int count;
    /* Other controllers of the same user. Games only read the first one, which is the real DualSense when it
     * is on. */
    uint64_t others[4];
    int asking; /* "Who is using this controller?" is on the screen */
} g_bus;

static uint64_t value_after(const char *line, const char *name)
{
    const char *at = strstr(line, name);
    return at ? strtoull(at + strlen(name), 0, 0) : 0;
}

/* The shell lists all controllers at each change, one per line, after a title. */
static void read_list_line(const char *line)
{
    if (strstr(line, "[DeviceId"))
        memset(g_bus.others, 0, sizeof(g_bus.others));
    const char *at = strstr(line, "[o][0x");
    if (!at || !strstr(at, "[DUALSENSE"))
        return;
    char *end;
    uint64_t device = strtoull(at + 4, &end, 16);
    if (strncmp(end, "][", 2) || (int32_t)strtoul(end + 2, 0, 16) != g_user || device == g_device)
        return;
    for (int i = 0; i < 4 && g_bus.others[i] != device; i++)
        if (!g_bus.others[i]) {
            g_bus.others[i] = device;
            break;
        }
}

static void read_bus_line(const char *line)
{
    const char *list = strstr(line, "[SceShellUI][Pss]");
    if (list) {
        read_list_line(list);
        return;
    }
    if (strstr(line, "OnFocusActiveSceneChanged")) {
        const char *to = strstr(line, "->");
        g_bus.asking = to && strstr(to, "PfLogin.UserSelectionScreen");
        return;
    }
    /* Two parts of the system write each event: "deviceId=0x1" and "[DeviceId:0x1]". */
    uint64_t id = value_after(line, "deviceId=");
    if (!id)
        id = value_after(line, "[DeviceId:");
    if (!id)
        return;
    int at = 0;
    while (at < g_bus.count && g_bus.devices[at].id != id)
        at++;
    int known = at < g_bus.count;
    if (strstr(line, "DEVICE_REMOVED")) {
        if (known)
            memmove(&g_bus.devices[at], &g_bus.devices[at + 1],
                    (size_t)(--g_bus.count - at) * sizeof(bus_device));
    } else if (strstr(line, "DEVICE_OWNER_CHANGED")) {
        uint64_t user = value_after(line, "userId=");
        if (!user)
            user = value_after(line, "[UserId:");
        if (known)
            g_bus.devices[at].owner = user == 0xFF || user == 0xFFFFFFFF ? NOBODY : (int32_t)user;
    } else if (strstr(line, "DEVICE_ADDED") && !known && at < DEVICES &&
               (value_after(line, "deviceType=") == VIRTUAL_TYPE ||
                value_after(line, "[subType:") == VIRTUAL_TYPE)) {
        g_bus.devices[g_bus.count++] = (bus_device){id, NOBODY};
    }
}

/* 0 = g_bus is up to date. */
static int read_bus(void)
{
    static char data[1 << 18];
    size_t size = sizeof(data) - 1;
    if (sysctlbyname("kern.msgbuf", data, &size, 0, 0))
        return -1;
    memset(&g_bus, 0, sizeof(g_bus));
    for (size_t i = 0; i < size; i++)
        if (!data[i])
            data[i] = '\n';
    data[size] = '\0';
    for (char *line = data, *end; (end = strchr(line, '\n')); line = end + 1) {
        *end = '\0';
        read_bus_line(line);
    }
    return 0;
}

static int connected(uint64_t id)
{
    for (int i = 0; i < g_bus.count; i++)
        if (g_bus.devices[i].id == id)
            return 1;
    return 0;
}

/* ---- the one of ours ---- */

/* Written down, so that the next run removes it if this one dies. */
#define NOTE_FILE "/data/othervisor/controller.txt"

static void remember(uint64_t id)
{
    if (!id) {
        unlink(NOTE_FILE);
        return;
    }
    int fd = open(NOTE_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0)
        return;
    char text[32];
    int length = snprintf(text, sizeof(text), "0x%llx\n", (unsigned long long)id);
    if (write(fd, text, (size_t)length) != length)
        say("controller: its number was not written down", 0, 0);
    close(fd);
}

static uint64_t remembered(void)
{
    char text[32] = "";
    int fd = open(NOTE_FILE, O_RDONLY);
    if (fd < 0)
        return 0;
    ssize_t got = read(fd, text, sizeof(text) - 1);
    close(fd);
    return got > 0 ? strtoull(text, 0, 0) : 0;
}

static void remove_device(uint64_t id)
{
    int unplugged = g_unplug ? g_unplug(id) : -1;
    int deleted = id <= 0x7FFFFFFF ? g_delete((int)id) : -1;
    char line[120];
    snprintf(line, sizeof(line), "controller: 0x%llx removed, answers 0x%x 0x%x", (unsigned long long)id,
             (unsigned)unplugged, (unsigned)deleted);
    if (g_log)
        g_log(line);
}

/* Someone logged in, and the same one for a while. */
#define SETTLED_MS 5000
static int user_ready(void)
{
    static int32_t last;
    static uint64_t since;
    int32_t user = 0;
    if (sceUserServiceGetForegroundUser(&user) || user <= 0)
        user = 0;
    if (user != last) {
        last = user;
        since = now_ms();
    }
    g_user = user;
    return user && now_ms() - since >= SETTLED_MS;
}

/* Binding the device to the user does not close the "Who is using this controller?" window. */
static void close_question(int tenths)
{
    for (int i = 0; i < tenths && !read_bus() && !g_bus.asking; i++)
        usleep(100000);
    for (int attempt = 1; g_bus.asking && attempt <= 4; attempt++) {
        control_state state = {.stick = {128, 128, 128, 128}};
        for (int i = 0; i < 300; i++) {
            /* The window takes almost a second to accept buttons. */
            state.buttons = i >= 225 && i < 250 ? CONTROL_CIRCLE : 0;
            control_send(&state);
            usleep(4000);
        }
        for (int i = 0; i < 10 && !read_bus() && g_bus.asking; i++)
            usleep(100000);
        say(g_bus.asking ? "controller: user question still open, attempt %lld"
                         : "controller: user question closed, attempt %lld", attempt, 0);
    }
}

static uint64_t g_before[DEVICES]; /* virtual controllers that were there before ours */
static int g_before_count;
static int g_waiting; /* ours was created and its number has not shown up yet */

static void find_ours(int tries)
{
    for (; tries > 0 && !g_device; tries--) {
        if (!read_bus())
            for (int i = 0; i < g_bus.count; i++) {
                int old = 0;
                for (int k = 0; k < g_before_count; k++)
                    old |= g_before[k] == g_bus.devices[i].id;
                if (!old)
                    g_device = g_bus.devices[i].id;
            }
        if (!g_device)
            usleep(100000);
    }
}

int control_clean(void (*log)(const char *line))
{
    g_log = log;
    if (prepare())
        return -1;
    if (!user_ready() || read_bus())
        return CONTROL_WAIT;
    bus_device found[DEVICES];
    int count = g_bus.count;
    uint64_t left = remembered();
    memcpy(found, g_bus.devices, sizeof(found));
    for (int i = 0; i < count; i++)
        if (found[i].owner == NOBODY || found[i].id == left)
            remove_device(found[i].id);
    remember(0);
    if (count)
        sleep(1);
    read_bus();
    say("controller: %lld virtual ones left, user question open: %lld", g_bus.count, g_bus.asking);
    return 0;
}

int control_asking(void)
{
    return !read_bus() && g_bus.asking;
}

int control_open(void (*log)(const char *line))
{
    struct {
        int32_t size, user;
        int32_t reserved[6];
    } param = {.size = sizeof(param), .user = 1};
    g_log = log;
    if (g_device)
        return 0;
    if (prepare())
        return -1;
    if (!g_waiting) {
        if (!user_ready() || read_bus())
            return CONTROL_WAIT;
        g_before_count = g_bus.count;
        for (int i = 0; i < g_bus.count; i++)
            g_before[i] = g_bus.devices[i].id;
        int result = g_add(&param, DUALSENSE);
        say("controller: created 0x%llx, %lld before it", (uint32_t)result, g_before_count);
        if (result < 0 && (uint32_t)result != PENDING)
            return result;
        g_handles[1] = result > 0 ? result : 0;
        g_waiting = 1;
    }
    find_ours(30);
    if (!g_device) { /* never another one: this one is there, with nobody to answer for it */
        static uint32_t told;
        if (told++ % 10 == 0)
            say("controller: its number has not shown up yet", 0, 0);
        return CONTROL_WAIT;
    }
    g_waiting = 0;
    remember(g_device);
    g_handles[0] = g_device <= 0x7FFFFFFF ? (int)g_device : 0;
    int bound = g_bind ? g_bind(g_device, g_user) : -1;
    say("controller: device 0x%llx, owner 0x%llx", (long long)g_device, g_user);
    if (bound) {
        say("controller: the owner was refused, 0x%llx", (uint32_t)bound, 0);
        control_close();
        return -1;
    }
    close_question(25); /* it may take 2.5 s to show up */
    return 0;
}

int control_send(const control_state *state)
{
    pad_report report = {.buttons = state->buttons, .orientation = {0, 0, 0, 1},
                         .acceleration = {0, 1, 0}, .connected = 1, .connected_count = 1,
                         .timestamp = sceKernelGetProcessTime()};
    memcpy(report.stick, state->stick, sizeof(report.stick));
    memcpy(report.trigger, state->trigger, sizeof(report.trigger));
    int result = -1;
    for (int i = 0; i < 2 && result; i++) {
        if (!g_handles[i])
            continue;
        result = g_insert(g_handles[i], &report);
        if (!result && i) { /* next time, straight to the one that worked */
            int works = g_handles[1];
            g_handles[1] = g_handles[0];
            g_handles[0] = works;
        }
    }
    static int last = 1;
    if (result != last)
        say("controller: data to 0x%llx, answer 0x%llx", g_handles[0], (uint32_t)result);
    last = result;
    return result;
}

/* Another profile was chosen on the console: the device still belongs to the one before, and the system throws
 * away all it sends. With nobody logged in (the screen that asks who is playing) it stays as it is, so that it
 * can answer. */
#define FOLLOW_MS 250
#define FOLLOW_SETTLED_MS 1000
int control_follow(void)
{
    static uint64_t checked, since;
    static int32_t seen;
    uint64_t now = now_ms();
    if (!g_device || now - checked < FOLLOW_MS)
        return 0;
    checked = now;
    int32_t user = 0;
    if (sceUserServiceGetForegroundUser(&user) || user <= 0)
        user = 0;
    if (user != seen) {
        seen = user;
        since = now;
    }
    if (now - since < FOLLOW_SETTLED_MS || user == g_user)
        return 0;
    g_user = user; /* 0 too: whoever comes back, even the same one, gets the device again */
    if (!user)
        return 0;
    control_state rest = {.stick = {128, 128, 128, 128}};
    control_send(&rest); /* nothing stays pressed for the new owner */
    int bound = g_bind ? g_bind(g_device, user) : -1;
    say("controller: the profile changed, owner 0x%llx, answer 0x%llx", (uint32_t)user, (uint32_t)bound);
    if (bound)
        return -1;
    close_question(10);
    return 0;
}

void control_alone(void)
{
    if (!g_user || read_bus())
        return;
    for (int i = 0; i < 4 && g_unplug; i++)
        if (g_bus.others[i])
            say("controller: DualSense 0x%llx turned off, answer 0x%llx", (long long)g_bus.others[i],
                (uint32_t)g_unplug(g_bus.others[i]));
}

void control_close(void)
{
    if (g_waiting)
        find_ours(20); /* without its number it would stay behind */
    if (g_waiting && !g_device)
        say("controller: left behind, its number never showed up", 0, 0);
    if (g_device) {
        remove_device(g_device);
        for (int i = 0; i < 10 && !read_bus() && connected(g_device); i++)
            usleep(100000);
        if (!connected(g_device))
            remember(0);
    }
    for (int i = 0; i < 2; i++)
        if (g_handles[i] && g_handles[i] != (int)g_device)
            g_delete(g_handles[i]);
    g_device = 0;
    g_waiting = 0;
    g_handles[0] = g_handles[1] = 0;
}
