/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A version is a text file with the hash and the size of each of its files:
 *
 *   version=0.2.0
 *   othervisor.elf=<sha256> <bytes>
 *   signature=<ECDSA P-256 over SHA-256 of all the bytes before this line, DER in hexadecimal>
 *
 * Nothing in it is used before the signature is checked against the keys in update_keys.pub. All the files
 * are downloaded and checked before the first one is replaced. The ones they replace stay in previous/, and
 * come back if the new service does not start. */
#include "update.h"

#include "https.h"
#include "settings.h"
#include "update_keys.h" /* made by build.py, from update_keys.pub */

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef STREAM_FOLDER
#define STREAM_FOLDER "/data/othervisor"
#endif
void vr_log(const char *fmt, ...); /* stream.h does not go together with the socket headers */

#ifndef UPDATE_LIST
#define UPDATE_LIST "https://raw.githubusercontent.com/bps2414/othervisor-releases/main/update.txt"
#define UPDATE_FILES "https://github.com/bps2414/othervisor-releases/releases/download/v"
#endif
#ifndef LIBRARY_FOLDER
#define LIBRARY_FOLDER "/data/shadowmount/fakelib"
#define SERVICE_FOLDER "/data/pldmgr/payloads/local/othervisor"
#endif
#ifndef LOADER_PORT
#define LOADER_PORT 9021
#endif

#define NEW STREAM_FOLDER "/update"
#define OLD STREAM_FOLDER "/previous"
#define APP NEW "/Othervisor.apk"
#define APP_VERSION NEW "/app.txt"
#define FIRST_CHECK 20        /* seconds after the service starts */
#define CHECK_EVERY (6 * 3600)
#define CHECK_AGAIN 60 /* after one that failed: the network may take a while when the console starts */
#define LARGEST (32u << 20)
#ifndef START_SECONDS
#define START_SECONDS 40
#endif

static const struct {
    const char *name, *folder; /* no folder: for the headset */
} FILES[] = {
    {"libSceHmd2.sprx", LIBRARY_FOLDER},          {"libSceVrTracker2.sprx", LIBRARY_FOLDER},
    {"libSceVrSetupDialog.sprx", LIBRARY_FOLDER}, {"libOthervisorStream.sprx", LIBRARY_FOLDER},
    {"othervisor.elf", SERVICE_FOLDER},           {"Othervisor.apk", 0},
};
#define COUNT (sizeof(FILES) / sizeof(*FILES))
#define APP_FILE (COUNT - 1)

typedef struct {
    char version[16];
    struct {
        unsigned char hash[32];
        size_t size;
    } file[COUNT];
} release;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_latest[16], g_app[16];
static const char *g_state = "idle", *g_error = "";
static const char *g_asked; /* what update_ask left */

static void set_state(const char *state, const char *error)
{
    pthread_mutex_lock(&g_lock);
    g_state = state;
    g_error = error;
    pthread_mutex_unlock(&g_lock);
    if (*error)
        vr_log("  update: failed, %s\n", error);
}

static int newer(const char *a, const char *b)
{
    int x[3] = {0}, y[3] = {0};
    sscanf(a, "%d.%d.%d", &x[0], &x[1], &x[2]);
    sscanf(b, "%d.%d.%d", &y[0], &y[1], &y[2]);
    for (int i = 0; i < 3; i++)
        if (x[i] != y[i])
            return x[i] > y[i];
    return 0;
}

/* ---- the list ---- */

typedef struct {
    char data[4096];
    size_t used;
} small_text;

static int keep_text(void *context, const void *data, size_t size)
{
    small_text *out = context;
    if (size >= sizeof(out->data) - out->used)
        return -1;
    memcpy(out->data + out->used, data, size);
    out->used += size;
    out->data[out->used] = '\0';
    return 0;
}

#define SIGNATURE "\nsignature="

/* 0 = the list is signed by one of our keys. Cuts the text where the signature starts, so that nothing after
 * what was signed is ever read; a list with anything after its signature is refused. */
static int check_signature(char *text, size_t size)
{
    char *line = strlen(text) == size ? strstr(text, SIGNATURE) : 0;
    if (!line)
        return -1;
    const char *hex = line + strlen(SIGNATURE);
    size_t digits = strspn(hex, "0123456789abcdef");
    unsigned char signature[80], hash[32];
    if (!digits || digits % 2 || digits / 2 > sizeof(signature) || strcmp(hex + digits, "\n"))
        return -1;
    for (size_t i = 0; i < digits / 2; i++) {
        unsigned byte;
        if (sscanf(hex + 2 * i, "%2x", &byte) != 1)
            return -1;
        signature[i] = (unsigned char)byte;
    }
    line[1] = '\0'; /* the signed part ends with its own line end */
    if (mbedtls_sha256((const unsigned char *)text, strlen(text), hash, 0))
        return -1;
    int result = -1;
    for (size_t i = 0; result && i < sizeof(update_keys) / sizeof(*update_keys); i++) {
        mbedtls_pk_context key;
        mbedtls_pk_init(&key);
        if (!mbedtls_pk_parse_public_key(&key, (const unsigned char *)update_keys[i], strlen(update_keys[i]) + 1) &&
            !mbedtls_pk_verify(&key, MBEDTLS_MD_SHA256, hash, sizeof(hash), signature, digits / 2))
            result = 0;
        mbedtls_pk_free(&key);
    }
    return result;
}

static int read_release(const char *text, release *out)
{
    memset(out, 0, sizeof(*out));
    const char *at = !strncmp(text, "version=", 8) ? text : strstr(text, "\nversion=");
    if (!at)
        return -1;
    at += *at == '\n' ? 9 : 8;
    size_t length = strspn(at, "0123456789.");
    if (!length || length >= sizeof(out->version) || (at[length] != '\n' && at[length] != '\r'))
        return -1;
    memcpy(out->version, at, length);
    for (size_t i = 0; i < COUNT; i++) {
        char key[48];
        snprintf(key, sizeof(key), "\n%s=", FILES[i].name);
        if (!(at = strstr(text, key)))
            return -1;
        at += strlen(key);
        for (int k = 0; k < 32; k++, at += 2) {
            unsigned byte;
            if (strspn(at, "0123456789abcdef") < 2 || sscanf(at, "%2x", &byte) != 1)
                return -1;
            out->file[i].hash[k] = (unsigned char)byte;
        }
        if (*at != ' ' || at[1] < '0' || at[1] > '9')
            return -1;
        char *end = 0;
        errno = 0;
        unsigned long bytes = strtoul(at + 1, &end, 10);
        if (errno || !end || end == at + 1 || (*end != '\n' && *end != '\r' && *end != '\0'))
            return -1;
        if (!bytes || bytes > LARGEST)
            return -1;
        out->file[i].size = (size_t)bytes;
    }
    return 0;
}

static int look(release *out)
{
    static small_text text;
    text.used = 0;
    set_state("checking", "");
    if (https_get(UPDATE_LIST, keep_text, &text, sizeof(text.data) - 1, 30)) {
        set_state("error", "network");
        return -1;
    }
    if (check_signature(text.data, text.used) || read_release(text.data, out)) {
        set_state("error", "file"); /* not a list of ours: nothing of it is used */
        return -1;
    }
    pthread_mutex_lock(&g_lock);
    strcpy(g_latest, out->version);
    pthread_mutex_unlock(&g_lock);
    return 0;
}

/* ---- files ---- */

typedef struct {
    int fd;
    size_t size;
    mbedtls_sha256_context hash;
} download;

static int keep_file(void *context, const void *data, size_t size)
{
    download *out = context;
    out->size += size;
    mbedtls_sha256_update(&out->hash, data, size);
    return write(out->fd, data, size) != (ssize_t)size;
}

/* 0, or what went wrong. */
static const char *fetch(const release *wanted, size_t i)
{
    char url[256], path[160];
    unsigned char hash[32];
    snprintf(url, sizeof(url), UPDATE_FILES "%s/%s", wanted->version, FILES[i].name);
    snprintf(path, sizeof(path), NEW "/%s", FILES[i].name);
    download out = {.fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0777)};
    if (out.fd < 0)
        return "disk";
    mbedtls_sha256_init(&out.hash);
    mbedtls_sha256_starts(&out.hash, 0);
    int failed = https_get(url, keep_file, &out, wanted->file[i].size, 120);
    mbedtls_sha256_finish(&out.hash, hash);
    mbedtls_sha256_free(&out.hash);
    int lost = fsync(out.fd) | close(out.fd);
    const char *error = failed ? "network" : lost ? "disk"
                        : out.size != wanted->file[i].size || memcmp(hash, wanted->file[i].hash, 32) ? "file" : 0;
    if (error)
        unlink(path);
    return error;
}

static int copy_file(const char *from, const char *to)
{
    static char data[65536];
    int in = open(from, O_RDONLY), out = in < 0 ? -1 : open(to, O_WRONLY | O_CREAT | O_TRUNC, 0777);
    ssize_t got = -1;
    while (out >= 0 && (got = read(in, data, sizeof(data))) > 0)
        if (write(out, data, (size_t)got) != got) {
            got = -1;
            break;
        }
    if (in >= 0)
        close(in);
    if (out >= 0 && (fsync(out) | close(out)))
        got = -1;
    return got ? -1 : 0;
}

/* Puts a copy beside the file and swaps them: an open game keeps the one it has. */
static int put(const char *from_folder, size_t i)
{
    char from[160], beside[160], to[160];
    snprintf(from, sizeof(from), "%s/%s", from_folder, FILES[i].name);
    snprintf(to, sizeof(to), "%s/%s", FILES[i].folder, FILES[i].name);
    /* Not in the folder of the libraries: ShadowMount+ gives games everything that is there. */
    snprintf(beside, sizeof(beside), STREAM_FOLDER "/%s.new", FILES[i].name);
    if (copy_file(from, beside) || chmod(beside, 0777) || rename(beside, to)) {
        unlink(beside);
        return -1;
    }
    return 0;
}

static int keep_current(void)
{
    char from[160], to[160];
    mkdir(OLD, 0777);
    for (size_t i = 0; i < APP_FILE; i++) {
        snprintf(from, sizeof(from), "%s/%s", FILES[i].folder, FILES[i].name);
        snprintf(to, sizeof(to), OLD "/%s", FILES[i].name);
        if (copy_file(from, to))
            return -1;
    }
    return 0;
}

static void bring_back(size_t count)
{
    for (size_t i = 0; i < count; i++)
        if (put(OLD, i))
            vr_log("  update: %s did not go back\n", FILES[i].name);
}

/* ---- the new service ---- */

static long long update_now_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (long long)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static int poll_until(int fd, short what, long long until)
{
    for (long long left; (left = until - update_now_ms()) > 0;) {
        struct pollfd wait = {fd, what, 0};
        int ready = poll(&wait, 1, (int)left);
        if (ready > 0)
            return 1;
        if (ready == 0 || errno != EINTR)
            return 0;
    }
    return 0;
}

static int send_to_loader(const char *path)
{
    static char data[65536];
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(LOADER_PORT)};
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int in = open(path, O_RDONLY), fd = in < 0 ? -1 : socket(AF_INET, SOCK_STREAM, 0), result = -1;
    if (fd >= 0) {
        /* The PS5 ignores a connection to a closed port, instead of refusing it. */
        fcntl(fd, F_SETFL, O_NONBLOCK);
        int error = connect(fd, (struct sockaddr *)&address, sizeof(address)) ? errno : 0;
        socklen_t length = sizeof(error);
        if (error == EINPROGRESS &&
            (!poll_until(fd, POLLOUT, update_now_ms() + 3000) ||
             getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length)))
            error = ETIMEDOUT;
        ssize_t got = -1;
        while (!error) {
            got = read(in, data, sizeof(data));
            if (got < 0 && errno == EINTR)
                continue;
            if (got <= 0)
                break;
            long long until = update_now_ms() + 5000;
            for (ssize_t sent = 0; sent < got;) {
                ssize_t done = send(fd, data + sent, (size_t)(got - sent), MSG_NOSIGNAL);
                if (done > 0) {
                    sent += done;
                    until = update_now_ms() + 5000;
                } else if (done < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
                    if (!poll_until(fd, POLLOUT, until)) {
                        error = ETIMEDOUT;
                        break;
                    }
                } else {
                    error = EIO;
                    break;
                }
            }
        }
        result = error || got ? -1 : 0;
        shutdown(fd, SHUT_WR);
        long long drain_until = update_now_ms() + 3000; /* closing too early may cut it short */
        while (!result && poll_until(fd, POLLIN, drain_until)) {
            ssize_t tail = recv(fd, data, sizeof(data), MSG_DONTWAIT);
            if (tail < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
                continue;
            if (tail <= 0)
                break;
        }
        close(fd);
    }
    if (in >= 0)
        close(in);
    return result;
}

/* ---- the work ---- */

static void install(const char *what)
{
    static release wanted;
    if (look(&wanted))
        return;
    if (!strcmp(what, "app") && !strcmp(g_app, OTHERVISOR_APP)) {
        set_state("idle", "");
        return;
    }
    int only_app = !strcmp(what, "app") && !newer(wanted.version, OTHERVISOR_VERSION);
    if (!strcmp(what, "check") || (!only_app && !newer(wanted.version, OTHERVISOR_VERSION))) {
        set_state("idle", "");
        return;
    }
    if (only_app && strcmp(wanted.version, OTHERVISOR_VERSION)) {
        set_state("error", "file"); /* this version is not the one published */
        return;
    }
    if (!only_app && service_game_open()) {
        set_state("error", "game");
        return;
    }
    set_state("downloading", "");
    vr_log("  update: getting %s\n", wanted.version);
    mkdir(NEW, 0777);
    pthread_mutex_lock(&g_lock);
    *g_app = '\0';
    pthread_mutex_unlock(&g_lock);
    unlink(APP_VERSION);
    for (size_t i = only_app ? APP_FILE : 0; i < COUNT; i++) {
        const char *error = fetch(&wanted, i);
        if (error) {
            vr_log("  update: %s\n", FILES[i].name);
            set_state("error", error);
            return;
        }
    }
    /* A new service compares this with the app it goes with, and fetches it again if it is another. */
    const char *app = only_app ? OTHERVISOR_APP : wanted.version;
    if (write_file(APP_VERSION, app, strlen(app))) {
        set_state("error", "disk");
        return;
    }
    pthread_mutex_lock(&g_lock);
    strcpy(g_app, app);
    pthread_mutex_unlock(&g_lock);
    if (only_app) {
        set_state("idle", "");
        return;
    }
    if (service_game_open()) { /* opened meanwhile */
        set_state("error", "game");
        return;
    }
    set_state("installing", "");
    if (keep_current()) {
        set_state("error", "disk");
        return;
    }
    for (size_t i = 0; i < APP_FILE; i++)
        if (put(NEW, i)) {
            bring_back(i);
            set_state("error", "disk");
            return;
        }
    vr_log("  update: %s in place, starting it\n", wanted.version);
    /* The new one asks this one to leave once it runs. */
    int sent = !send_to_loader(NEW "/othervisor.elf");
    for (time_t end = time(0) + START_SECONDS; sent && time(0) < end && !service_leaving();)
        usleep(100000);
    if (service_leaving())
        return;
    bring_back(APP_FILE);
    set_state("error", "start");
}

static void *update_thread(void *arg)
{
    (void)arg;
    time_t next = time(0) + FIRST_CHECK;
    while (!service_leaving()) {
        pthread_mutex_lock(&g_lock);
        const char *asked = g_asked;
        g_asked = 0;
        pthread_mutex_unlock(&g_lock);
        if (!asked && time(0) >= next)
            asked = "check";
        if (asked) {
            install(asked);
            pthread_mutex_lock(&g_lock);
            next = time(0) + (strcmp(g_error, "network") ? CHECK_EVERY : CHECK_AGAIN);
            pthread_mutex_unlock(&g_lock);
        }
        usleep(200000);
    }
    return 0;
}

void update_start(void)
{
    pthread_t thread;
    pthread_attr_t attributes;
    char text[16];
    if (read_file(APP_VERSION, text, sizeof(text)) > 0)
        strcpy(g_app, text);
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, 512 << 10); /* the TLS handshake uses a lot of it */
    if (!pthread_create(&thread, &attributes, update_thread, 0))
        pthread_detach(thread);
    pthread_attr_destroy(&attributes);
}

void update_ask(const char *what)
{
    pthread_mutex_lock(&g_lock);
    g_asked = !strcmp(what, "check") ? "check" : !strcmp(what, "app") ? "app" : "";
    if (strcmp(g_state, "downloading") && strcmp(g_state, "installing")) {
        g_state = "checking"; /* shown at once */
        g_error = "";
    }
    pthread_mutex_unlock(&g_lock);
}

static size_t show(char *out, size_t size, const char *format)
{
    pthread_mutex_lock(&g_lock);
    int length = snprintf(out, size, format, OTHERVISOR_VERSION, g_latest, g_state, g_error, g_app);
    pthread_mutex_unlock(&g_lock);
    return length < 0 ? 0 : (size_t)length < size ? (size_t)length : size - 1;
}

size_t update_json(char *out, size_t size)
{
    return show(out, size, "{\"version\":\"%s\",\"latest\":\"%s\",\"state\":\"%s\",\"error\":\"%s\",\"app\":\"%s\"}");
}

size_t update_lines(char *out, size_t size)
{
    /* The app compares "version" with its own. With nothing newer for the PS5, it gets the version of the app
     * that goes with this service, so that a version without a new app does not ask for one. */
    pthread_mutex_lock(&g_lock);
    int ps5 = newer(g_latest, OTHERVISOR_VERSION);
    int length = snprintf(out, size, "version=%s\nlatest=%s\nupdate=%s\nupdate_error=%s\napp_version=%s\n",
                          ps5 ? OTHERVISOR_VERSION : OTHERVISOR_APP, ps5 ? g_latest : OTHERVISOR_APP, g_state,
                          g_error, g_app);
    pthread_mutex_unlock(&g_lock);
    return length < 0 ? 0 : (size_t)length < size ? (size_t)length : size - 1;
}

const char *update_app(void)
{
    pthread_mutex_lock(&g_lock);
    int here = *g_app != '\0';
    pthread_mutex_unlock(&g_lock);
    return here ? APP : 0;
}
