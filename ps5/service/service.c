/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The Othervisor service on the PS5: listens for headsets that announce themselves and serves the settings
 * page. It talks to the game only through files in /data/othervisor and notices on port 9778, and never
 * touches its process. This thread allocates nothing that grows with use; the PS5 screen on the headset and
 * the virtual controller are in screen.c.
 *
 *   headsets.txt   "ip id time name"   written here, read by the game
 *   paired.txt     "id name"           both write it
 *   request.txt    "id name"           written by the game: waiting to be allowed
 *   identity.txt   a random number, for a computer to know this console by
 *   view.txt       "outer nose up down"   what the last headset shows, in thousandths; read by the game
 *   state.txt      "key=value"         written by the game every 2 s
 *   config.ini and profiles/<title>.ini   written here */
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "../../protocol/stream_proto.h"
#include "settings.h"
#include "screen.h"
#include "update.h"
#include "embedded.h" /* made by build.py: the whole page */

extern const char othervisor_build[]; /* made by build.py */

#ifndef FOLDER
#define FOLDER "/data/othervisor"
#define OLD_FOLDER "/data/anyvr" /* the name of the project before */
#endif
#ifndef USER_FOLDER
#define USER_FOLDER "/user"
#endif
#define PORT 9780
#define SHORTCUT "OTHV00001"
#define SHORTCUT_FOLDER USER_FOLDER "/app/" SHORTCUT

/* ---- PS5 ---- */

#ifdef OTHERVISOR_HOST /* tests on the PC */
static void notify(const char *text)
{
    fprintf(stderr, "%s\n", text);
}
static int shortcut_register(void) { return getenv("OTHERVISOR_FAIL") ? 5 : 0; }
static int shortcut_remove(void) { return getenv("OTHERVISOR_FAIL") ? 5 : 0; }
#else
#include <ps5/kernel.h>
#include <sys/syscall.h>
int sceKernelSendNotificationRequest(int device, void *request, size_t size, int blocking);
int sceUserServiceInitialize(void *params);

static void notify(const char *text)
{
    static struct {
        char header[45];
        char message[3075];
    } request;
    snprintf(request.message, sizeof(request.message), "%s", text);
    sceKernelSendNotificationRequest(0, &request, sizeof(request), 0);
}
/* Looked up only when needed: a function missing from the firmware would keep the service from starting. */
static intptr_t installer(const char *name)
{
    uint32_t library;
    if (kernel_dynlib_handle(-1, "libSceAppInstUtil.sprx", &library))
        return 0;
    return kernel_dynlib_dlsym(-1, library, name);
}

#define ALREADY_STARTED 0x80B21161u
#define ALREADY_INSTALLED 0x80990002u
#define MISSING -1

static int installer_start(void)
{
    int (*initialize)(void) = (int (*)(void))installer("sceAppInstUtilInitialize");
    sceUserServiceInitialize(0);
    int result = initialize ? initialize() : MISSING;
    return (uint32_t)result == ALREADY_STARTED ? 0 : result;
}

static int shortcut_register(void)
{
    int (*one)(const char *, const char *, void *) =
        (int (*)(const char *, const char *, void *))installer("sceAppInstUtilAppInstallTitleDir");
    /* Firmware 13 only kept the one that reads all of /user/app again. */
    int (*all)(void *) = (int (*)(void *))installer("sceAppInstUtilAppInstallAll");
    int result = installer_start();
    if (result)
        return result;
    result = one ? one(SHORTCUT, USER_FOLDER "/app/", 0) : all ? all(0) : MISSING;
    return (uint32_t)result == ALREADY_INSTALLED ? 0 : result;
}

static int shortcut_remove(void)
{
    int (*remove_)(const char *) = (int (*)(const char *))installer("sceAppInstUtilAppUnInstall");
    int result = installer_start();
    return result ? result : remove_ ? remove_(SHORTCUT) : MISSING;
}
#endif

/* ---- files ---- */

long read_file(const char *path, char *out, size_t size)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        *out = '\0';
        return -1;
    }
    size_t total = 0;
    ssize_t got;
    while (total < size - 1 && (got = read(fd, out + total, size - 1 - total)) > 0)
        total += (size_t)got;
    close(fd);
    out[total] = '\0';
    return (long)total;
}

/* Replaced whole, at once: the game never reads half a file. */
int write_file(const char *path, const void *data, size_t size)
{
    char temporary[256];
    snprintf(temporary, sizeof(temporary), "%s.new", path);
    int fd = open(temporary, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0)
        return -1;
    ssize_t done = write(fd, data, size);
    if (close(fd) || done != (ssize_t)size || rename(temporary, path)) {
        unlink(temporary);
        return -1;
    }
    return 0;
}

/* ---- text that grows up to its limit ---- */

typedef struct {
    char *data;
    size_t size, used;
} text;

static void add(text *out, const char *format, ...) __attribute__((format(printf, 2, 3)));
static void add(text *out, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int wrote = vsnprintf(out->data + out->used, out->size - out->used, format, args);
    va_end(args);
    if (wrote > 0)
        out->used += (size_t)wrote < out->size - out->used ? (size_t)wrote : out->size - out->used - 1;
}

static void add_json(text *out, const char *value, size_t length)
{
    add(out, "\"");
    for (size_t i = 0; i < length && value[i]; i++) {
        unsigned char c = (unsigned char)value[i];
        if (c == '"' || c == '\\')
            add(out, "\\%c", c);
        else if (c < 0x20)
            add(out, "\\u%04x", c);
        else
            add(out, "%c", c);
    }
    add(out, "\"");
}

/* ---- headsets on the network ---- */

#define HEADSETS 8
static struct {
    uint32_t address;
    uint64_t device;
    int64_t seen; /* seconds; 0 = free */
    char name[33];
} g_headsets[HEADSETS];

static void announced(const avr_join *join, uint32_t address)
{
    int slot = 0;
    for (int i = 0; i < HEADSETS; i++) {
        if (g_headsets[i].seen && g_headsets[i].device == join->device) {
            slot = i;
            break;
        }
        if (g_headsets[i].seen < g_headsets[slot].seen)
            slot = i;
    }
    g_headsets[slot].address = address;
    g_headsets[slot].device = join->device;
    g_headsets[slot].seen = time(0);
    int length = 0;
    for (; length < 32 && join->name[length]; length++)
        g_headsets[slot].name[length] =
            join->name[length] >= ' ' && join->name[length] < 127 ? join->name[length] : '?';
    g_headsets[slot].name[length] = '\0';

    char data[1024];
    text out = {data, sizeof(data), 0};
    for (int i = 0; i < HEADSETS; i++) {
        const unsigned char *ip = (const unsigned char *)&g_headsets[i].address;
        if (g_headsets[i].seen + 300 > time(0))
            add(&out, "%u.%u.%u.%u %llx %lld %s\n", ip[0], ip[1], ip[2], ip[3],
                (unsigned long long)g_headsets[i].device, (long long)g_headsets[i].seen,
                g_headsets[i].name);
    }
    write_file(FOLDER "/headsets.txt", data, out.used);
}

/* The game asks for the field of view when it starts, before any session. */
static void viewed(const avr_view *view)
{
    static int before[4];
    int now[4];
    char line[64];
    for (int i = 0; i < 4; i++) {
        if (!(view->tangents[i] > 0.5f && view->tangents[i] < 4.0f))
            return;
        now[i] = (int)(view->tangents[i] * 1000.0f + 0.5f);
    }
    if (!memcmp(now, before, sizeof(now)))
        return;
    int size = snprintf(line, sizeof(line), "%d %d %d %d\n", now[0], now[1], now[2], now[3]);
    if (!write_file(FOLDER "/view.txt", line, (size_t)size))
        memcpy(before, now, sizeof(now));
}

/* ---- a computer looking for the PS5 ---- */

static uint64_t identity(void)
{
    static uint64_t known;
    char line[32];
    if (known)
        return known;
    if (read_file(FOLDER "/identity.txt", line, sizeof(line)) > 0)
        known = strtoull(line, 0, 16);
    if (!known) {
        int fd = open("/dev/urandom", O_RDONLY);
        if (fd < 0 || read(fd, &known, sizeof(known)) != sizeof(known))
            known = 0;
        if (fd >= 0)
            close(fd);
        if (known)
            write_file(FOLDER "/identity.txt", line, (size_t)snprintf(line, sizeof(line), "%llx\n", (unsigned long long)known));
    }
    return known;
}

/* Only to the network at home: whoever is outside has no business here. */
static int nearby(uint32_t address)
{
    uint32_t ip = ntohl(address);
    return ip >> 24 == 10 || ip >> 24 == 127 || ip >> 20 == 0xAC1 || ip >> 16 == 0xC0A8 || ip >> 16 == 0xA9FE;
}

static void found_by(int fd, const struct sockaddr_in *who)
{
    avr_here here = {.header = {AVR_MAGIC, AVR_VERSION, AVR_HERE, sizeof(here), 0}, .identity = identity(), .web = PORT};
    if (!nearby(who->sin_addr.s_addr))
        return;
    snprintf(here.version, sizeof(here.version), "%s", OTHERVISOR_VERSION);
    snprintf(here.build, sizeof(here.build), "%s", othervisor_build);
    sendto(fd, &here, sizeof(here), MSG_DONTWAIT, (const struct sockaddr *)who, sizeof(*who));
}

static void receive_announce(int fd)
{
    union {
        avr_header header;
        avr_join join;
        avr_hub hub;
        avr_game game;
        avr_ask_probe probe;
        avr_view view;
    } data;
    struct sockaddr_in from;
    socklen_t length = sizeof(from);
    ssize_t size = recvfrom(fd, &data, sizeof(data), MSG_DONTWAIT, (struct sockaddr *)&from, &length);
    if (size < (ssize_t)sizeof(avr_header) || data.header.magic != AVR_MAGIC ||
        data.header.version != AVR_VERSION || data.header.size != size)
        return;
#define IS(kind, type_) (data.header.type == (kind) && size == (ssize_t)sizeof(type_))
    if (IS(AVR_ANNOUNCE, avr_join) && data.join.device)
        announced(&data.join, from.sin_addr.s_addr);
    else if (IS(AVR_GAME, avr_game) && from.sin_addr.s_addr == htonl(INADDR_LOOPBACK))
        screen_game(&data.game);
    else if (IS(AVR_VIEW, avr_view))
        viewed(&data.view);
    else if (IS(AVR_HUB, avr_hub))
        screen_hub(&data.hub);
    else if (IS(AVR_ASK_PROBE, avr_ask_probe))
        screen_probe(&data.probe, from.sin_addr.s_addr, fd);
    else if (IS(AVR_FIND, avr_header))
        found_by(fd, &from);
}

/* ---- games ---- */

static int valid_title(const char *title)
{
    for (int i = 0; i < 9; i++)
        if (i < 4 ? !isupper((unsigned char)title[i]) : !isdigit((unsigned char)title[i]))
            return 0;
    return title[9] == '\0';
}

/* Moves the data of the versions called AnyVR to the new folder, once, with the new names inside. */
static void move_old_data(void)
{
    static const char *const names[][2] = {
        {"/pareados.txt", "/paired.txt"}, {"/pedido.txt", "/request.txt"}, {"/perfis", "/profiles"},
        {"/controle.txt", "/controller.txt"},
    };
    struct stat info;
    char from[160], to[160];
    /* It only takes the place of a folder that is missing or empty. */
    if (stat(FOLDER "/config.ini", &info) && !stat(OLD_FOLDER, &info) && rename(OLD_FOLDER, FOLDER))
        notify("Othervisor: " OLD_FOLDER " -> " FOLDER "?");
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++) {
        snprintf(from, sizeof(from), FOLDER "%s", names[i][0]);
        snprintf(to, sizeof(to), FOLDER "%s", names[i][1]);
        if (stat(to, &info) && !stat(from, &info))
            rename(from, to);
    }
    settings_update_names(FOLDER "/config.ini");
    DIR *folder = opendir(FOLDER "/profiles");
    for (struct dirent *entry; folder && (entry = readdir(folder));) {
        if (strlen(entry->d_name) != 13 || strcmp(entry->d_name + 9, ".ini"))
            continue;
        snprintf(from, sizeof(from), FOLDER "/profiles/%.13s", entry->d_name);
        settings_update_names(from);
    }
    if (folder)
        closedir(folder);
}

/* Name of the game in its param.json, in the default language of that file. */
static void game_name(const char *title, char *out, size_t size)
{
    static char json[65536];
    char path[160];
    snprintf(out, size, "%s", title);
    snprintf(path, sizeof(path), USER_FOLDER "/appmeta/%s/param.json", title);
    if (read_file(path, json, sizeof(json)) <= 0)
        return;
    const char *at = strstr(json, "\"defaultLanguage\"");
    char language[24] = "";
    if (at && sscanf(at, "\"defaultLanguage\" : \"%15[^\"]\"", language) != 1)
        sscanf(at, "\"defaultLanguage\": \"%15[^\"]\"", language);
    char key[32];
    snprintf(key, sizeof(key), "\"%s\"", language);
    const char *section = 0;
    /* The value of defaultLanguage is "xx-XX" too: the one followed by a colon counts. */
    for (const char *found = json; *language && (found = strstr(found, key)); found++) {
        const char *next = found + strlen(key);
        while (isspace((unsigned char)*next))
            next++;
        if (*next == ':') {
            section = next;
            break;
        }
    }
    const char *name = strstr(section ? section : json, "\"titleName\"");
    if (!name || !(name = strchr(name + 11, '"')))
        return;
    size_t used = 0;
    for (name++; *name && *name != '"' && used + 1 < size; name++)
        if (*name != '\\')
            out[used++] = *name;
    out[used] = '\0';
}

/* ---- answers ---- */

static volatile int g_quit;

/* One client at a time, on the thread that also hears the headsets: so no wait for a client is without
 * them, and every client has an end. */
#define IDLE_MS 2000     /* without a byte either way */
#define REQUEST_MS 5000  /* one that sends drop by drop does not hold the page */
#define ANSWER_MS 60000  /* the app, over a poor network */

static int g_radio = -1;  /* the socket of the announcements, while serving */
static long long g_until; /* ms: the end of the client of the moment */

static long long now_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (long long)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

/* 1 = the client is ready. 0 = it stopped, or its time is over. */
static int wait_client(int fd, short events)
{
    struct pollfd wait[2] = {{fd, events, 0}, {g_radio, POLLIN, 0}};
    long long idle = now_ms() + IDLE_MS, end = idle < g_until ? idle : g_until;
    for (long long left; (left = end - now_ms()) > 0;) {
        wait[0].revents = wait[1].revents = 0;
        if (poll(wait, 2, (int)left) < 0) {
            if (errno == EINTR)
                continue;
            return 0;
        }
        if (wait[1].revents & POLLIN)
            receive_announce(wait[1].fd);
        else if (wait[1].revents)
            wait[1].fd = -1; /* broken: the main loop opens it again */
        if (wait[0].revents)
            return 1;
    }
    return 0;
}

/* 0 = all of it went. */
static int send_all(int fd, const void *data, size_t size)
{
    const char *at = data;
    while (size) {
        if (!wait_client(fd, POLLOUT))
            return -1;
        ssize_t sent = send(fd, at, size, MSG_NOSIGNAL);
        if (sent < 0 && (errno == EAGAIN || errno == EINTR))
            continue;
        if (sent <= 0)
            return -1;
        at += sent;
        size -= (size_t)sent;
    }
    return 0;
}

static void reply(int fd, int code, const char *type, const void *data, size_t size, int cache)
{
    char head[400];
    int length = snprintf(head, sizeof(head),
                          "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                          "Cache-Control: %s\r\nX-Content-Type-Options: nosniff\r\n"
                          "X-Frame-Options: DENY\r\nConnection: close\r\n\r\n",
                          code, code == 200 ? "OK" : "Error", type, size,
                          cache ? "max-age=86400" : "no-store");
    send_all(fd, head, (size_t)length);
    send_all(fd, data, size);
}

static void reply_text(int fd, int code, const char *message)
{
    reply(fd, code, "text/plain; charset=utf-8", message, strlen(message), 0);
}

/* Copies the value of ?name=, up to the first character that is not a letter, a number or _ . */
static int query(const char *path, const char *name, char *out, size_t size)
{
    const char *at = strchr(path, '?');
    size_t length = strlen(name), used = 0;
    *out = '\0';
    while (at) {
        at++;
        if (!strncmp(at, name, length) && at[length] == '=') {
            for (at += length + 1; isalnum((unsigned char)*at) || *at == '_'; at++)
                if (used + 1 < size)
                    out[used++] = *at;
            out[used] = '\0';
            return used > 0;
        }
        at = strchr(at, '&');
    }
    return 0;
}

static void add_lines(text *out, const char *path)
{
    char data[4096];
    read_file(path, data, sizeof(data));
    int first = 1;
    for (char *line = strtok(data, "\n"); line; line = strtok(0, "\n")) {
        char *name = strchr(line, ' ');
        size_t length = name ? (size_t)(name - line) : strlen(line);
        if (!length)
            continue;
        add(out, "%s{\"id\":", first ? "" : ",");
        add_json(out, line, length);
        add(out, ",\"name\":");
        add_json(out, name ? name + 1 : "", 64);
        add(out, "}");
        first = 0;
    }
}

/* ---- "Test and set up" ----
 *
 * The headset does the measuring. The page leaves a request here, the app picks it up in its next
 * summary and hands back the result as text. */
#define TEST_WAIT 20 /* seconds a request stays valid */
#define LIBRARIES "/data/shadowmount/fakelib/"
static time_t g_test_asked, g_test_done;
static char g_test_result[1024];

static int libraries_ready(void)
{
    static const char *const files[] = {"libSceHmd2.sprx", "libSceVrTracker2.sprx",
                                        "libSceVrSetupDialog.sprx", "libOthervisorStream.sprx"};
    struct stat info;
    char path[96];
    for (size_t i = 0; i < sizeof(files) / sizeof(*files); i++) {
        snprintf(path, sizeof(path), LIBRARIES "%s", files[i]);
        if (stat(path, &info))
            return 0;
    }
    return 1;
}

/* A VR game is open: its files are not to be replaced now. */
int service_game_open(void)
{
    char state[4096];
    if (screen_vr())
        return 1;
    read_file(FOLDER "/state.txt", state, sizeof(state));
    const char *at = strstr(state, "time=");
    return at && time(0) - atoll(at + 5) < 10;
}

int service_leaving(void)
{
    return g_quit;
}

/* What the headset app needs, as "key=value" lines. Only the app itself (?app=1) takes the request. */
static void send_summary(int fd, const char *path)
{
    static char data[4096];
    char state[4096], title[16] = "", name[160] = "", value[8];
    text out = {data, sizeof(data), 0};
    long long written = 0;
    out.used = settings_summary(data, sizeof(data));
    read_file(FOLDER "/state.txt", state, sizeof(state));
    const char *at = strstr(state, "time="), *game = strstr(state, "title=");
    if (at)
        written = atoll(at + 5);
    if (game && time(0) - written < 10)
        sscanf(game, "title=%15[A-Z0-9]", title);
    if (valid_title(title))
        game_name(title, name, sizeof(name));
    int asked = g_test_asked && time(0) - g_test_asked < TEST_WAIT;
    add(&out, "title=%s\ngame=%s\nvr=%d\nlibraries=%d\ntest=%d\n", title, name, screen_vr(),
        libraries_ready(), asked);
    out.used += update_lines(out.data + out.used, out.size - out.used);
    if (asked && query(path, "app", value, sizeof(value)))
        g_test_asked = 0;
    reply_text(fd, 200, data);
}

static void send_state(int fd)
{
    static char json[65536], data[32768];
    text out = {json, sizeof(json), 0};
    char name[160], title[16] = "";
    add(&out, "{\"now\":%lld,\"state\":{", (long long)time(0));
    read_file(FOLDER "/state.txt", data, 4096);
    int first = 1;
    for (char *line = strtok(data, "\n"); line; line = strtok(0, "\n")) {
        char *value = strchr(line, '=');
        if (!value)
            continue;
        *value++ = '\0';
        add(&out, first ? "" : ",");
        add_json(&out, line, 40);
        add(&out, ":");
        add_json(&out, value, 80);
        if (!strcmp(line, "title"))
            snprintf(title, sizeof(title), "%s", value);
        first = 0;
    }
    add(&out, "},\"game\":");
    if (valid_title(title)) {
        game_name(title, name, sizeof(name));
        add(&out, "{\"title\":\"%s\",\"name\":", title);
        add_json(&out, name, sizeof(name));
        add(&out, "}");
    } else {
        add(&out, "null");
    }
    add(&out, ",\"headsets\":[");
    first = 1;
    for (int i = 0; i < HEADSETS; i++) {
        const unsigned char *ip = (const unsigned char *)&g_headsets[i].address;
        if (!g_headsets[i].seen)
            continue;
        add(&out, "%s{\"ip\":\"%u.%u.%u.%u\",\"id\":\"%llx\",\"seen\":%lld,\"name\":",
            first ? "" : ",", ip[0], ip[1], ip[2], ip[3], (unsigned long long)g_headsets[i].device,
            (long long)g_headsets[i].seen);
        add_json(&out, g_headsets[i].name, 32);
        add(&out, "}");
        first = 0;
    }
    add(&out, "],\"paired\":[");
    add_lines(&out, FOLDER "/paired.txt");
    add(&out, "],\"requests\":[");
    add_lines(&out, FOLDER "/request.txt");
    add(&out, "],\"profiles\":[");
    first = 1;
    DIR *folder = opendir(FOLDER "/profiles");
    for (struct dirent *entry; folder && (entry = readdir(folder));) {
        char file[16];
        if (strlen(entry->d_name) != 13 || strcmp(entry->d_name + 9, ".ini"))
            continue;
        snprintf(file, sizeof(file), "%.9s", entry->d_name);
        if (!valid_title(file))
            continue;
        game_name(file, name, sizeof(name));
        add(&out, "%s{\"title\":\"%s\",\"name\":", first ? "" : ",", file);
        add_json(&out, name, sizeof(name));
        add(&out, "}");
        first = 0;
    }
    if (folder)
        closedir(folder);
    struct stat info;
    struct statvfs disk = {0};
    statvfs(FOLDER, &disk);
    add(&out, "],\"identity\":\"%llx\",\"build\":\"%s\",\"free_mb\":%llu,\"web\":%d,\"shortcut\":%s,\"screen\":",
        (unsigned long long)identity(), othervisor_build,
        (unsigned long long)disk.f_bavail * (disk.f_frsize ? disk.f_frsize : disk.f_bsize) >> 20, PORT,
        stat(SHORTCUT_FOLDER "/sce_sys/param.json", &info) ? "false" : "true");
    out.used += screen_status(out.data + out.used, out.size - out.used);
    add(&out, ",\"update\":");
    out.used += update_json(out.data + out.used, out.size - out.used);
    add(&out, ",\"level\":\"%s\",\"libraries\":%s,\"test\":{\"time\":%lld,\"text\":",
        settings_level(), libraries_ready() ? "true" : "false", (long long)g_test_done);
    add_json(&out, g_test_result, sizeof(g_test_result));
    add(&out, "},\"config\":");
    if (read_file(FOLDER "/config.ini", data, 16384) < 0)
        add(&out, "null");
    else
        add_json(&out, data, sizeof(data));
    add(&out, "}");
    reply(fd, 200, "application/json; charset=utf-8", json, out.used, 0);
}

static void send_log(int fd, const char *path)
{
    static char data[65536];
    static const char *const names[] = {"libSceHmd2", "libOthervisorStream", "libSceVrTracker2", "othervisor"};
    char wanted[32], file[160];
    query(path, "name", wanted, sizeof(wanted));
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++) {
        if (strcmp(wanted, names[i]))
            continue;
        snprintf(file, sizeof(file), FOLDER "/%s.log", names[i]);
        int log = open(file, O_RDONLY);
        off_t end = log >= 0 ? lseek(log, 0, SEEK_END) : 0;
        if (log >= 0)
            lseek(log, end > (off_t)sizeof(data) ? end - (off_t)sizeof(data) : 0, SEEK_SET);
        ssize_t size = log >= 0 ? read(log, data, sizeof(data)) : 0;
        if (log >= 0)
            close(log);
        reply(fd, 200, "text/plain; charset=utf-8", data, size > 0 ? (size_t)size : 0, 0);
        return;
    }
    reply_text(fd, 404, "unknown log");
}

static void send_cover(int fd, const char *path)
{
    static char data[2 << 20];
    char title[16], file[160];
    if (!query(path, "title", title, sizeof(title)) || !valid_title(title)) {
        reply_text(fd, 400, "invalid title");
        return;
    }
    snprintf(file, sizeof(file), USER_FOLDER "/appmeta/%s/icon0.png", title);
    long size = read_file(file, data, sizeof(data));
    if (size > 0)
        reply(fd, 200, "image/png", data, (size_t)size, 1);
    else
        reply_text(fd, 404, "no cover");
}

/* The app of this version, for the headset to install. */
static void send_app(int fd)
{
    static char data[65536];
    struct stat info;
    const char *path = update_app();
    int file = path ? open(path, O_RDONLY) : -1;
    if (file < 0 || fstat(file, &info)) {
        if (file >= 0)
            close(file);
        reply_text(fd, 404, "no app");
        return;
    }
    int length = snprintf(data, sizeof(data),
                          "HTTP/1.1 200 OK\r\nContent-Type: application/vnd.android.package-archive\r\n"
                          "Content-Length: %lld\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
                          (long long)info.st_size);
    int lost = send_all(fd, data, (size_t)length);
    for (ssize_t got; !lost && (got = read(file, data, sizeof(data))) > 0;)
        lost = send_all(fd, data, (size_t)got);
    close(file);
}

/* ---- changes ---- */

/* Takes the wanted line out of a file of "id name" lines, and gives its name. */
static int take_line(const char *path, uint64_t device, char *name, size_t size)
{
    char data[4096], kept[4096];
    text out = {kept, sizeof(kept), 0};
    int found = 0;
    *kept = '\0';
    read_file(path, data, sizeof(data));
    for (char *line = strtok(data, "\n"); line; line = strtok(0, "\n")) {
        char *rest = 0;
        if (strtoull(line, &rest, 16) == device && rest != line) {
            if (name)
                snprintf(name, size, "%s", *rest == ' ' ? rest + 1 : rest);
            found = 1;
        } else if (*line) {
            add(&out, "%s\n", line);
        }
    }
    if (found && out.used)
        write_file(path, kept, out.used);
    else if (found)
        unlink(path);
    return found;
}

static int allow(uint64_t device)
{
    char data[4096], name[64] = "";
    if (!take_line(FOLDER "/request.txt", device, name, sizeof(name)))
        return -1;
    take_line(FOLDER "/paired.txt", device, 0, 0); /* never twice */
    text out = {data, sizeof(data), 0};
    long size = read_file(FOLDER "/paired.txt", data, sizeof(data) - 128);
    out.used = size > 0 ? (size_t)size : 0;
    if (out.used && data[out.used - 1] != '\n')
        add(&out, "\n");
    add(&out, "%llx %s\n", (unsigned long long)device, name);
    return write_file(FOLDER "/paired.txt", data, out.used);
}

static void delete_shortcut_files(void)
{
    unlink(SHORTCUT_FOLDER "/sce_sys/param.json");
    unlink(SHORTCUT_FOLDER "/sce_sys/icon0.png");
    rmdir(SHORTCUT_FOLDER "/sce_sys");
    rmdir(SHORTCUT_FOLDER);
}

static int make_shortcut(void)
{
    static const char json[] =
        "{\n  \"titleId\": \"" SHORTCUT "\",\n  \"applicationCategoryType\": 65536,\n"
        "  \"deeplinkUri\": \"http://127.0.0.1:9780/\",\n  \"localizedParameters\": {\n"
        "    \"defaultLanguage\": \"en-US\",\n    \"en-US\": {\"titleName\": \"Othervisor\"}\n  }\n}\n";
    struct stat info;
    int existed = !stat(SHORTCUT_FOLDER "/sce_sys/param.json", &info), result;
    mkdir(SHORTCUT_FOLDER, 0777);
    mkdir(SHORTCUT_FOLDER "/sce_sys", 0777);
    if (write_file(SHORTCUT_FOLDER "/sce_sys/param.json", json, sizeof(json) - 1) ||
        write_file(SHORTCUT_FOLDER "/sce_sys/icon0.png", icon_png, icon_png_size))
        result = errno ? errno : -1;
    else
        result = shortcut_register();
    if (result && !existed) /* not registered: with the files there, the page would say it exists */
        delete_shortcut_files();
    return result;
}

static int drop_shortcut(void)
{
    int result = shortcut_remove();
    if (!result) /* with the icon still on the screen, the files stay for another try */
        delete_shortcut_files();
    return result;
}

static void change(int fd, const char *path, const char *body, size_t size)
{
    char value[32], file[160];
    int result = -1;
    if (!strncmp(path, "/api/config", 11)) {
        result = write_file(FOLDER "/config.ini", body, size);
        settings_update_names(FOLDER "/config.ini");
        screen_reload();
    } else if (!strcmp(path, "/api/adjust")) {
        result = settings_merge(body);
        screen_reload();
    } else if (!strncmp(path, "/api/level?", 11)) {
        if (query(path, "name", value, sizeof(value)))
            result = settings_set_level(value);
        screen_reload();
    } else if (!strcmp(path, "/api/setup")) { /* the installer: does nothing with a config.ini */
        settings_first_time();
        screen_reload();
        result = *settings_level() ? 0 : -1;
    } else if (!strcmp(path, "/api/test")) {
        g_test_asked = time(0);
        result = 0;
    } else if (!strcmp(path, "/api/result")) {
        snprintf(g_test_result, sizeof(g_test_result), "%s", body);
        g_test_done = time(0);
        result = 0;
    } else if (!strncmp(path, "/api/profile", 12)) {
        if (!query(path, "title", value, sizeof(value)) || !valid_title(value)) {
            reply_text(fd, 400, "invalid title");
            return;
        }
        mkdir(FOLDER "/profiles", 0777);
        snprintf(file, sizeof(file), FOLDER "/profiles/%s.ini", value);
        result = size ? write_file(file, body, size) : unlink(file) && errno != ENOENT ? -1 : 0;
        settings_update_names(file);
    } else if (!strncmp(path, "/api/allow", 10)) {
        if (query(path, "id", value, sizeof(value)))
            result = allow(strtoull(value, 0, 16));
    } else if (!strncmp(path, "/api/deny", 9)) {
        if (query(path, "id", value, sizeof(value)))
            result = take_line(FOLDER "/request.txt", strtoull(value, 0, 16), 0, 0) ? 0 : -1;
    } else if (!strncmp(path, "/api/forget", 11)) {
        if (query(path, "id", value, sizeof(value)))
            result = take_line(FOLDER "/paired.txt", strtoull(value, 0, 16), 0, 0) ? 0 : -1;
    } else if (!strncmp(path, "/api/shortcut", 13)) {
        result = query(path, "remove", value, sizeof(value)) ? drop_shortcut() : make_shortcut();
    } else if (!strncmp(path, "/api/update", 11)) {
        query(path, "only", value, sizeof(value)); /* check, app or nothing */
        update_ask(value);
        result = 0;
    } else if (!strcmp(path, "/api/quit")) {
        g_quit = 1;
        result = 0;
    } else if (!strcmp(path, "/api/open")) {
        screen_page_open();
        result = 0;
    } else {
        reply_text(fd, 404, "not found");
        return;
    }
    snprintf(value, sizeof(value), "0x%x", (unsigned)result);
    reply_text(fd, result ? 500 : 200, result ? value : "ok");
}

/* ---- requests ---- */

#define REQUEST_LIMIT 32768

/* The addresses had other names in the versions called AnyVR: those still work. */
static void rename_route(char *path, size_t size)
{
    static const char *const routes[][2] = {
        {"estado", "state"}, {"sair", "quit"}, {"atalho?remover=", "shortcut?remove="},
        {"atalho", "shortcut"}, {"inicio", "setup"}, {"ajustar", "adjust"}, {"nivel?nome=", "level?name="},
        {"testar", "test"}, {"resultado", "result"}, {"perfil?titulo=", "profile?title="},
        {"autorizar", "allow"}, {"recusar", "deny"}, {"esquecer", "forget"}, {"aberta", "open"},
        {"resumo", "summary"}, {"log?nome=", "log?name="}, {"capa?titulo=", "cover?title="},
    };
    char rest[256];
    for (size_t i = 0; !strncmp(path, "/api/", 5) && i < sizeof(routes) / sizeof(*routes); i++) {
        size_t length = strlen(routes[i][0]);
        if (strncmp(path + 5, routes[i][0], length))
            continue;
        snprintf(rest, sizeof(rest), "%s", path + 5 + length);
        snprintf(path + 5, size - 5, "%s%s", routes[i][1], rest);
        return;
    }
}

/* The header, whatever its case. */
static const char *find_header(const char *head, const char *name)
{
    size_t length = strlen(name);
    for (const char *line = strstr(head, "\r\n"); line; line = strstr(line + 2, "\r\n"))
        if (!strncasecmp(line + 2, name, length) && line[2 + length] == ':') {
            line += 3 + length;
            while (*line == ' ')
                line++;
            return line;
        }
    return 0;
}

/* Only by IP or localhost: an outside site that points its name here does not get in. */
static int local_host(const char *host)
{
    if (!host)
        return 1;
    if (!strncmp(host, "localhost", 9))
        return host[9] == '\0' || host[9] == ':' || host[9] == '\r';
    size_t length = strspn(host, "0123456789.:");
    return length && (host[length] == '\0' || host[length] == '\r');
}

static void serve(int fd)
{
    static char data[REQUEST_LIMIT + 1];
    fcntl(fd, F_SETFL, O_NONBLOCK); /* all the waiting is in wait_client */
    size_t used = 0, wanted = 0;
    char *body = 0;
    g_until = now_ms() + REQUEST_MS;
    while (used < REQUEST_LIMIT && wait_client(fd, POLLIN)) {
        ssize_t got = recv(fd, data + used, REQUEST_LIMIT - used, 0);
        if (got < 0 && (errno == EAGAIN || errno == EINTR))
            continue;
        if (got <= 0)
            break;
        used += (size_t)got;
        data[used] = '\0';
        if (!body && (body = strstr(data, "\r\n\r\n"))) {
            *body = '\0';
            body += 4;
            const char *length = find_header(data, "Content-Length");
            wanted = length ? strtoul(length, 0, 10) : 0;
            if (wanted > REQUEST_LIMIT - (size_t)(body - data)) {
                g_until = now_ms() + IDLE_MS;
                reply_text(fd, 413, "too large");
                return;
            }
        }
        if (body && used - (size_t)(body - data) >= wanted)
            break;
    }
    char method[8], path[256];
    long long answer = ANSWER_MS;
#ifdef OTHERVISOR_HOST /* the tests do not wait a minute */
    if (getenv("OTHERVISOR_ANSWER_MS"))
        answer = atoll(getenv("OTHERVISOR_ANSWER_MS"));
#endif
    g_until = now_ms() + answer;
    if (!body || used - (size_t)(body - data) < wanted ||
        sscanf(data, "%7s %255s", method, path) != 2) {
        reply_text(fd, 400, "incomplete request");
        return;
    }
    rename_route(path, sizeof(path));
    if (!local_host(find_header(data, "Host"))) {
        reply_text(fd, 403, "invalid address");
    } else if (!strcmp(method, "POST")) {
        /* Another site open in the browser cannot send this header. */
        if (!find_header(data, "X-Othervisor") && !find_header(data, "X-AnyVR"))
            reply_text(fd, 403, "X-Othervisor is missing");
        else
            change(fd, path, body, wanted);
    } else if (strcmp(method, "GET")) {
        reply_text(fd, 405, "only GET and POST");
    } else if (!strcmp(path, "/")) {
        reply(fd, 200, "text/html; charset=utf-8", page_html, page_html_size, 0);
    } else if (!strcmp(path, "/api/state")) {
        send_state(fd);
    } else if (!strncmp(path, "/api/summary", 12)) {
        send_summary(fd, path);
    } else if (!strncmp(path, "/api/profile?", 13)) {
        static char profile[16384];
        char title[16], file[160];
        if (!query(path, "title", title, sizeof(title)) || !valid_title(title)) {
            reply_text(fd, 400, "invalid title");
            return;
        }
        snprintf(file, sizeof(file), FOLDER "/profiles/%s.ini", title);
        read_file(file, profile, sizeof(profile));
        reply_text(fd, 200, profile);
    } else if (!strcmp(path, "/api/app")) {
        send_app(fd);
    } else if (!strncmp(path, "/api/log?", 9)) {
        send_log(fd, path);
    } else if (!strncmp(path, "/api/cover?", 11)) {
        send_cover(fd, path);
    } else {
        reply_text(fd, 404, "not found");
    }
}

/* ---- sockets ---- */

static int open_socket(int type, int port)
{
    int fd = socket(AF_INET, type, 0), on = 1;
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
    if (fd < 0)
        return -1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    if (bind(fd, (struct sockaddr *)&address, sizeof(address)) ||
        (type == SOCK_STREAM && listen(fd, 8))) {
        close(fd);
        return -1;
    }
    return fd;
}

/* A version already running gives its place. In the old names, which every version understands. */
static void ask_old_to_quit(void)
{
    static const char request[] = "POST /api/sair HTTP/1.1\r\nHost: 127.0.0.1\r\nX-AnyVR: 1\r\n\r\n";
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(PORT)};
    struct timeval limit = {2, 0};
    char answer[128];
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
    /* The PS5 does not refuse a connection to a closed port, it ignores it: with no limit, that is 75 s. */
    fcntl(fd, F_SETFL, O_NONBLOCK);
    int result = connect(fd, (struct sockaddr *)&address, sizeof(address)), error = 0;
    socklen_t length = sizeof(error);
    struct pollfd wait = {fd, POLLOUT, 0};
    if (result && errno == EINPROGRESS && poll(&wait, 1, 1000) > 0 &&
        !getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length))
        result = error;
    fcntl(fd, F_SETFL, 0);
    if (!result) {
        g_until = now_ms() + IDLE_MS;
        send_all(fd, request, sizeof(request) - 1);
        while (recv(fd, answer, sizeof(answer), 0) > 0)
            ;
    }
    close(fd);
}

int main(void)
{
#ifndef OTHERVISOR_HOST
    syscall(SYS_thr_set_name, -1, "othervisor.elf");
#endif
    signal(SIGPIPE, SIG_IGN);
    umask(0); /* the game runs as another user and writes to the folder too */

    int web = -1, radio = -1, told = 0, failures = 0;
    while (!g_quit) {
        /* Rest mode takes the sockets down: they are opened again when they fail. */
        if (web < 0)
            web = open_socket(SOCK_STREAM, PORT);
        if (radio < 0)
            radio = open_socket(SOCK_DGRAM, AVR_PORT_DAEMON);
        if (web < 0 || radio < 0) {
            if (failures % 5 == 0)
                ask_old_to_quit();
            if (++failures == 30)
                notify("Othervisor: 9780/9778?");
            sleep(1);
            continue;
        }
        if (!told) {
            /* Only with the ports ours: the old version is gone. */
            notify("Othervisor: http://127.0.0.1:9780");
            told = 1;
            move_old_data();
            mkdir(FOLDER, 0777);
            screen_start();
            update_start();
        }
        struct pollfd wait[2] = {{web, POLLIN, 0}, {radio, POLLIN, 0}};
        int ready = poll(wait, 2, 1000);
        if (ready < 0 && errno != EINTR)
            sleep(1);
        if (ready <= 0)
            continue;
        if (wait[1].revents & POLLIN)
            receive_announce(radio);
        if (wait[0].revents & POLLIN) {
            int fd = accept(web, 0, 0);
            if (fd >= 0) {
                g_radio = radio;
                serve(fd);
                shutdown(fd, SHUT_WR);
                close(fd);
            } else if (errno != EINTR && errno != EAGAIN && errno != ECONNABORTED) {
                close(web);
                web = -1;
                sleep(1);
            }
        }
        for (int i = 0; i < 2; i++)
            if (wait[i].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                int *fd = i ? &radio : &web;
                close(*fd);
                *fd = -1;
            }
    }
    if (told)
        screen_stop();
    close(web);
    close(radio);
    return 0;
}
