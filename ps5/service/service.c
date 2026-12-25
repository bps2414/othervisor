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
    if (!size)
        return -1;
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        *out = '\0';
        return -1;
    }
    size_t total = 0;
    while (total < size - 1) {
        ssize_t got = read(fd, out + total, size - 1 - total);
        if (got < 0 && errno == EINTR)
            continue;
        if (got <= 0)
            break;
        total += (size_t)got;
    }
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
    const unsigned char *at = data;
    size_t left = size;
    while (left) {
        ssize_t done = write(fd, at, left);
        if (done < 0 && errno == EINTR)
            continue;
        if (done <= 0) {
            close(fd);
            unlink(temporary);
            return -1;
        }
        at += done;
        left -= (size_t)done;
    }
    if (close(fd) || rename(temporary, path)) {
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
    int64_t now = time(0);
    g_headsets[slot].address = address;
    g_headsets[slot].device = join->device;
    g_headsets[slot].seen = now;
    int length = 0;
    for (; length < 32 && join->name[length]; length++)
        g_headsets[slot].name[length] =
            join->name[length] >= ' ' && join->name[length] < 127 ? join->name[length] : '?';
    g_headsets[slot].name[length] = '\0';

    char data[1024];
    text out = {data, sizeof(data), 0};
    for (int i = 0; i < HEADSETS; i++) {
        const unsigned char *ip = (const unsigned char *)&g_headsets[i].address;
        if (g_headsets[i].seen && now - g_headsets[i].seen < 300)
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
    for (int count = 0; count < 32; count++) {
        struct sockaddr_in from;
        socklen_t length = sizeof(from);
        ssize_t size = recvfrom(fd, &data, sizeof(data), MSG_DONTWAIT, (struct sockaddr *)&from, &length);
        if (size < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (size < (ssize_t)sizeof(avr_header) || data.header.magic != AVR_MAGIC ||
            data.header.version != AVR_VERSION || data.header.size != size)
            continue;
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
            screen_probe(&data.probe, from.sin_addr.s_addr);
        else if (IS(AVR_FIND, avr_header))
            found_by(fd, &from);
#undef IS
    }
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

static int g_quit;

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
        if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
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
    if (length > 0 && (size_t)length < sizeof(head) && !send_all(fd, head, (size_t)length) && size)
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
#define GUIDE_WAIT (12 * 3600) /* and the drawing of the controllers, for whoever puts the headset on next */
#define LIBRARIES "/data/shadowmount/fakelib/"
static time_t g_test_asked, g_test_done, g_guide_asked;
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
    if (!at)
        return 0;
    long long age = (long long)time(0) - atoll(at + 5);
    return age >= -60 && age < 10;
}

int service_leaving(void)
{
    return __atomic_load_n(&g_quit, __ATOMIC_ACQUIRE);
}

/* What the headset app needs, as "key=value" lines. Only the app itself (?app=1, and
 * the header, which no page of another site can send) takes the request. */
static void send_summary(int fd, const char *path, int ours)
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
    long long age = (long long)time(0) - written;
    if (game && age >= -60 && age < 10)
        sscanf(game, "title=%15[A-Z0-9]", title);
    if (valid_title(title))
        game_name(title, name, sizeof(name));
    int asked = g_test_asked && time(0) - g_test_asked < TEST_WAIT;
    int guide = g_guide_asked && time(0) - g_guide_asked < GUIDE_WAIT;
    add(&out, "title=%s\ngame=%s\nvr=%d\nlibraries=%d\ntest=%d\nguide=%d\n", title, name, screen_vr(),
        libraries_ready(), asked, guide);
    out.used += update_lines(out.data + out.used, out.size - out.used);
    if (ours && query(path, "app", value, sizeof(value)))
        g_test_asked = g_guide_asked = 0;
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
    if (file < 0 || fstat(file, &info) || !S_ISREG(info.st_mode) || info.st_size < 0) {
        if (file >= 0)
            close(file);
        reply_text(fd, 404, "no app");
        return;
    }
    size_t remaining = (size_t)info.st_size;
    int length = snprintf(data, sizeof(data),
                          "HTTP/1.1 200 OK\r\nContent-Type: application/vnd.android.package-archive\r\n"
                          "Content-Length: %zu\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
                          remaining);
    int lost = length <= 0 || (size_t)length >= sizeof(data) || send_all(fd, data, (size_t)length);
    while (!lost && remaining) {
        size_t chunk = remaining < sizeof(data) ? remaining : sizeof(data);
        ssize_t got = read(file, data, chunk);
        if (got < 0 && errno == EINTR)
            continue;
        if (got <= 0)
            break;
        lost = send_all(fd, data, (size_t)got);
        remaining -= (size_t)got;
    }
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
    if (!device)
        return 0;
    read_file(path, data, sizeof(data));
    for (char *line = strtok(data, "\n"); line; line = strtok(0, "\n")) {
        char *rest = 0;
        if (strtoull(line, &rest, 16) == device && rest != line &&
            (*rest == ' ' || *rest == '\0' || *rest == '\r')) {
            if (name)
                snprintf(name, size, "%s", *rest == ' ' ? rest + 1 : "");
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

#define CONFIG_LIMIT 16384

static int parse_hex_id(const char *value, uint64_t *out)
{
    size_t digits = strspn(value, "0123456789abcdefABCDEF");
    if (!digits || digits > 16 || value[digits] != '\0')
        return 0;
    uint64_t id = strtoull(value, 0, 16);
    if (!id)
        return 0;
    *out = id;
    return 1;
}

static void change(int fd, const char *path, const char *body, size_t size)
{
    char value[32], file[160];
    uint64_t id = 0;
    int result = -1;
    if (!strcmp(path, "/api/config") || !strncmp(path, "/api/config?", 12)) {
        if (size >= CONFIG_LIMIT) {
            reply_text(fd, 413, "too large");
            return;
        }
        result = write_file(FOLDER "/config.ini", body, size);
        settings_update_names(FOLDER "/config.ini");
        screen_reload();
    } else if (!strcmp(path, "/api/adjust")) {
        if (size >= CONFIG_LIMIT) {
            reply_text(fd, 413, "too large");
            return;
        }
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
    } else if (!strcmp(path, "/api/visit") || !strncmp(path, "/api/visit?", 11)) {
        /* For who is not used to it: the TV with nothing over the game, sound for everyone, and the headset shows the
         * controllers. The app asks with ?app=1 and shows them by itself. */
        settings_first_time(); /* or a file with only these three would pass for one already set up */
        result = settings_merge("tv=1\ntv_info=0\naudio=both\n");
        if (!result && !query(path, "app", value, sizeof(value)))
            g_guide_asked = time(0);
    } else if (!strcmp(path, "/api/result")) {
        snprintf(g_test_result, sizeof(g_test_result), "%s", body);
        g_test_done = time(0);
        result = 0;
    } else if (!strncmp(path, "/api/profile?", 13) || !strcmp(path, "/api/profile")) {
        if (size >= CONFIG_LIMIT) {
            reply_text(fd, 413, "too large");
            return;
        }
        if (!query(path, "title", value, sizeof(value)) || !valid_title(value)) {
            reply_text(fd, 400, "invalid title");
            return;
        }
        mkdir(FOLDER "/profiles", 0777);
        snprintf(file, sizeof(file), FOLDER "/profiles/%s.ini", value);
        result = size ? write_file(file, body, size) : unlink(file) && errno != ENOENT ? -1 : 0;
        settings_update_names(file);
    } else if (!strncmp(path, "/api/allow?", 11) || !strcmp(path, "/api/allow")) {
        if (!query(path, "id", value, sizeof(value)) || !parse_hex_id(value, &id)) {
            reply_text(fd, 400, "invalid id");
            return;
        }
        result = allow(id);
    } else if (!strncmp(path, "/api/deny?", 10) || !strcmp(path, "/api/deny")) {
        if (!query(path, "id", value, sizeof(value)) || !parse_hex_id(value, &id)) {
            reply_text(fd, 400, "invalid id");
            return;
        }
        result = take_line(FOLDER "/request.txt", id, 0, 0) ? 0 : -1;
    } else if (!strncmp(path, "/api/forget?", 12) || !strcmp(path, "/api/forget")) {
        if (!query(path, "id", value, sizeof(value)) || !parse_hex_id(value, &id)) {
            reply_text(fd, 400, "invalid id");
            return;
        }
        result = take_line(FOLDER "/paired.txt", id, 0, 0) ? 0 : -1;
    } else if (!strcmp(path, "/api/shortcut") || !strncmp(path, "/api/shortcut?", 14)) {
        result = query(path, "remove", value, sizeof(value)) ? drop_shortcut() : make_shortcut();
    } else if (!strcmp(path, "/api/update") || !strncmp(path, "/api/update?", 12)) {
        query(path, "only", value, sizeof(value)); /* check, app or nothing */
        update_ask(value);
        result = 0;
    } else if (!strcmp(path, "/api/quit")) {
        __atomic_store_n(&g_quit, 1, __ATOMIC_RELEASE);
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
            while (*line == ' ' || *line == '\t')
                line++;
            return line;
        }
    return 0;
}

static char *find_header_end(char *data, size_t size)
{
    for (size_t i = 0; i + 4 <= size; i++)
        if (data[i] == '\r' && data[i + 1] == '\n' && data[i + 2] == '\r' && data[i + 3] == '\n')
            return data + i;
    return 0;
}

/* 0 = absent or valid, 2 = valid syntax but larger than limit, -1 = invalid or conflicting. */
static int parse_content_length(const char *head, size_t limit, size_t *out)
{
    int seen = 0, oversized = 0;
    size_t value = 0;
    for (const char *line = strstr(head, "\r\n"); line; line = strstr(line + 2, "\r\n")) {
        if (strncasecmp(line + 2, "Content-Length", 14) || line[16] != ':')
            continue;
        const char *at = line + 17;
        while (*at == ' ' || *at == '\t')
            at++;
        if (*at < '0' || *at > '9')
            return -1;
        size_t current = 0;
        int too_big = 0;
        while (*at >= '0' && *at <= '9') {
            unsigned digit = (unsigned)(*at - '0');
            if (current > (limit - digit) / 10)
                too_big = 1;
            else
                current = current * 10 + digit;
            at++;
        }
        while (*at == ' ' || *at == '\t')
            at++;
        if (*at != '\0' && *at != '\r')
            return -1;
        if (seen && (oversized != too_big || (!too_big && current != value)))
            return -1;
        seen = 1;
        oversized = too_big;
        value = current;
    }
    if (oversized)
        return 2;
    *out = value;
    return 0;
}

/* 0 = ok, 400 = malformed, 414 = path too long. */
static int parse_request_line(const char *head, char *method, size_t method_size, char *path, size_t path_size)
{
    const char *eol = strstr(head, "\r\n");
    if (!eol)
        eol = head + strlen(head);
    const char *sp1 = memchr(head, ' ', (size_t)(eol - head));
    if (!sp1)
        return 400;
    size_t mlen = (size_t)(sp1 - head);
    if (!mlen || mlen >= method_size)
        return 400;
    for (size_t i = 0; i < mlen; i++)
        if (head[i] < 'A' || head[i] > 'Z')
            return 400;
    const char *pstart = sp1 + 1;
    const char *sp2 = memchr(pstart, ' ', (size_t)(eol - pstart));
    if (!sp2)
        return 400;
    size_t plen = (size_t)(sp2 - pstart);
    if (!plen || pstart[0] != '/')
        return 400;
    if (plen >= path_size)
        return 414;
    for (size_t i = 0; i < plen; i++) {
        unsigned char c = (unsigned char)pstart[i];
        if (c <= 0x20 || c >= 0x7f)
            return 400;
    }
    const char *ver = sp2 + 1;
    if ((size_t)(eol - ver) != 8 || strncmp(ver, "HTTP/1.", 7) || (ver[7] != '0' && ver[7] != '1'))
        return 400;
    memcpy(method, head, mlen);
    method[mlen] = '\0';
    memcpy(path, pstart, plen);
    path[plen] = '\0';
    return 0;
}

static int valid_host_end(const char *at)
{
    while (*at == ' ' || *at == '\t')
        at++;
    return *at == '\0' || *at == '\r';
}

static int valid_port(const char *at)
{
    size_t digits = strspn(at, "0123456789");
    if (!digits || digits > 5 || !valid_host_end(at + digits))
        return 0;
    unsigned long port = strtoul(at, 0, 10);
    return port >= 1 && port <= 65535;
}

/* Only by IP or localhost: an outside site that points its name here does not get in. */
static int local_host(const char *host)
{
    if (!host)
        return 1;
    if (!strncasecmp(host, "localhost", 9)) {
        if (valid_host_end(host + 9))
            return 1;
        return host[9] == ':' && valid_port(host + 10);
    }
    const char *at = host;
    for (int part = 0; part < 4; part++) {
        size_t digits = strspn(at, "0123456789");
        if (!digits || digits > 3 || strtoul(at, 0, 10) > 255)
            return 0;
        at += digits;
        if (part < 3) {
            if (*at != '.')
                return 0;
            at++;
        }
    }
    if (valid_host_end(at))
        return 1;
    return *at == ':' && valid_port(at + 1);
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
        if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
            continue;
        if (got <= 0)
            break;
        used += (size_t)got;
        data[used] = '\0';
        if (!body) {
            char *end = find_header_end(data, used);
            if (end) {
                if (memchr(data, '\0', (size_t)(end - data))) {
                    g_until = now_ms() + IDLE_MS;
                    reply_text(fd, 400, "invalid request");
                    return;
                }
                *end = '\0';
                body = end + 4;
                if (find_header(data, "Transfer-Encoding")) {
                    g_until = now_ms() + IDLE_MS;
                    reply_text(fd, 400, "invalid request");
                    return;
                }
                int length_ok = parse_content_length(data, REQUEST_LIMIT - (size_t)(body - data), &wanted);
                if (length_ok < 0) {
                    g_until = now_ms() + IDLE_MS;
                    reply_text(fd, 400, "invalid length");
                    return;
                }
                if (length_ok > 0) {
                    g_until = now_ms() + IDLE_MS;
                    reply_text(fd, 413, "too large");
                    return;
                }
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
    if (!body) {
        reply_text(fd, used >= REQUEST_LIMIT ? 413 : 400,
                   used >= REQUEST_LIMIT ? "too large" : "incomplete request");
        return;
    }
    if (used - (size_t)(body - data) < wanted) {
        reply_text(fd, 400, "incomplete request");
        return;
    }
    body[wanted] = '\0';
    int line_error = parse_request_line(data, method, sizeof(method), path, sizeof(path));
    if (line_error) {
        reply_text(fd, line_error, line_error == 414 ? "path too long" : "invalid request");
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
    } else if (!strcmp(path, "/api/summary") || !strncmp(path, "/api/summary?", 13)) {
        send_summary(fd, path, find_header(data, "X-Othervisor") || find_header(data, "X-AnyVR"));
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
    fcntl(fd, F_SETFL, O_NONBLOCK);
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
    char answer[128];
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return;
    /* The PS5 does not refuse a connection to a closed port, it ignores it: with no limit, that is 75 s. */
    fcntl(fd, F_SETFL, O_NONBLOCK);
    int result = connect(fd, (struct sockaddr *)&address, sizeof(address)), error = 0;
    if (result && errno == EINPROGRESS) {
        long long end = now_ms() + 1000;
        int ready = 0;
        for (long long left; (left = end - now_ms()) > 0;) {
            struct pollfd wait = {fd, POLLOUT, 0};
            ready = poll(&wait, 1, (int)left);
            if (ready >= 0 || errno != EINTR)
                break;
        }
        socklen_t length = sizeof(error);
        if (ready > 0 && !getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length))
            result = error;
    }
    if (!result) {
        g_radio = -1;
        g_until = now_ms() + IDLE_MS;
        if (!send_all(fd, request, sizeof(request) - 1)) {
            while (wait_client(fd, POLLIN)) {
                ssize_t got = recv(fd, answer, sizeof(answer), MSG_DONTWAIT);
                if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
                    continue;
                if (got <= 0)
                    break;
            }
        }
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
    while (!__atomic_load_n(&g_quit, __ATOMIC_ACQUIRE)) {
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
                g_radio = -1;
                shutdown(fd, SHUT_WR);
                close(fd);
            } else if (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK && errno != ECONNABORTED) {
                close(web);
                web = -1;
                sleep(1);
            }
        }
        for (int i = 0; i < 2; i++)
            if (wait[i].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                int *fd = i ? &radio : &web;
                if (*fd >= 0) {
                    close(*fd);
                    *fd = -1;
                }
            }
    }
    if (told)
        screen_stop();
    if (web >= 0)
        close(web);
    if (radio >= 0)
        close(radio);
    return 0;
}
