/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The updater of the service: which lists it believes, and what stays on the console when something goes
 * wrong. GitHub and the payload loader are imitated; the signatures are made by openssl and by
 * tools/package.py. The source is included whole, to reach what is inside it.
 *
 *     update KEYS     KEYS: folder with main.pem, reserve.pem, other.pem and both.pub (see run.py)
 */
#define UPDATE_LIST "https://test/update.txt"
#define UPDATE_FILES "https://test/v"
#define LIBRARY_FOLDER STREAM_FOLDER "/fakelib"
#define SERVICE_FOLDER STREAM_FOLDER "/service"
#define LOADER_PORT 19021
#define START_SECONDS 2
#include "../ps5/service/update.c"

#include "case.h"

#include <dirent.h>

/* ---- what is imitated ---- */

long read_file(const char *path, char *out, size_t size)
{
    FILE *file = fopen(path, "rb");
    if (!file) {
        *out = '\0';
        return -1;
    }
    size_t got = fread(out, 1, size - 1, file);
    fclose(file);
    out[got] = '\0';
    return (long)got;
}
int write_file(const char *path, const void *data, size_t size)
{
    FILE *file = fopen(path, "wb");
    if (!file)
        return -1;
    size_t done = fwrite(data, 1, size, file);
    return fclose(file) || done != size ? -1 : 0;
}

static int g_leaving, g_game;
int service_leaving(void) { return __atomic_load_n(&g_leaving, __ATOMIC_ACQUIRE); }
int service_game_open(void) { return g_game; }

/* What GitHub has: the list, and each file as "contents of NAME". */
static char g_list[8192];
static size_t g_list_size;
static int g_broken = -1;     /* this file is served changed */
static int g_cut = -1;        /* the download of this file stops half way, with an error */
static int g_short = -1;      /* this file is served shorter, without an error */

static void contents(size_t i, char *out, size_t size)
{
    snprintf(out, size, "new contents of %s", FILES[i].name);
}

int https_get(const char *url, int (*sink)(void *context, const void *data, size_t size), void *context,
              size_t limit, int seconds)
{
    (void)seconds;
    if (!strcmp(url, UPDATE_LIST))
        return g_list_size > limit ? -1 : sink(context, g_list, g_list_size);
    for (size_t i = 0; i < COUNT; i++) {
        const char *name = strrchr(url, '/') + 1;
        if (strcmp(name, FILES[i].name))
            continue;
        char data[128];
        contents(i, data, sizeof(data));
        size_t size = strlen(data);
        if ((int)i == g_broken)
            data[0] ^= 1;
        if ((int)i == g_cut) {
            sink(context, data, size / 2);
            return -1;
        }
        if ((int)i == g_short)
            size--;
        return size > limit ? -1 : sink(context, data, size);
    }
    return -1;
}

/* ---- tools ---- */

static const char *g_keys;

static void path_of(char *out, size_t size, const char *folder, const char *name)
{
    snprintf(out, size, "%s/%s", folder, name);
}

static int holds(const char *folder, const char *name, const char *wanted)
{
    char path[512], data[256];
    path_of(path, sizeof(path), folder, name);
    return read_file(path, data, sizeof(data)) >= 0 && !strcmp(data, wanted);
}

/* The console as it was before: every file of the PS5 in its place. */
static void install_old(void)
{
    char path[512], data[128];
    int made = system("rm -rf '" STREAM_FOLDER "' && mkdir -p '" LIBRARY_FOLDER "' '" SERVICE_FOLDER "'");
    CHECK(!made);
    for (size_t i = 0; i < APP_FILE; i++) {
        path_of(path, sizeof(path), FILES[i].folder, FILES[i].name);
        snprintf(data, sizeof(data), "old contents of %s", FILES[i].name);
        CHECK(!write_file(path, data, strlen(data)));
    }
}

/* 1 = all of the files of the PS5 are the old ones (when="old") or the new ones ("new"). */
static int all(const char *when)
{
    for (size_t i = 0; i < APP_FILE; i++) {
        char data[128];
        snprintf(data, sizeof(data), "%s contents of %s", when, FILES[i].name);
        if (!holds(FILES[i].folder, FILES[i].name, data))
            return 0;
    }
    return 1;
}

static void list_of(const char *version)
{
    size_t used = (size_t)snprintf(g_list, sizeof(g_list), "version=%s\n", version);
    for (size_t i = 0; i < COUNT; i++) {
        char data[128], hex[65];
        unsigned char hash[32];
        contents(i, data, sizeof(data));
        mbedtls_sha256((const unsigned char *)data, strlen(data), hash, 0);
        for (int k = 0; k < 32; k++)
            sprintf(hex + 2 * k, "%02x", hash[k]);
        used += (size_t)snprintf(g_list + used, sizeof(g_list) - used, "%s=%s %zu\n", FILES[i].name, hex,
                                 strlen(data));
    }
    g_list_size = used;
}

/* Signs g_list as tools/package.py does, which refuses a key the console does not have; with a
 * foreign one the same line is made with openssl alone. */
static void sign_list(const char *key)
{
    char command[1024], path[512], out[512];
    path_of(path, sizeof(path), g_keys, "list.txt");
    CHECK(!write_file(path, g_list, g_list_size));
    if (strcmp(key, "other"))
        snprintf(command, sizeof(command),
                 "python3 -c 'import os,sys,pathlib; sys.path.insert(0,os.environ[\"OTHERVISOR_ROOT\"]+\"/tools\"); import package; "
                 "p=pathlib.Path(sys.argv[1]); p.write_bytes(package.sign(p.read_bytes(), sys.argv[2], "
                 "package.update_keys(pathlib.Path(sys.argv[3]))))' '%s' '%s/%s.pem' '%s/both.pub'",
                 path, g_keys, key, g_keys);
    else
        snprintf(command, sizeof(command),
                 "printf 'signature=%%s\\n' \"$(openssl dgst -sha256 -sign '%s/other.pem' '%s' | od -An -tx1 | "
                 "tr -d ' \\n')\" >> '%s'", g_keys, path, path);
    CHECK(!system(command), "%s", key);
    path_of(out, sizeof(out), g_keys, "list.txt");
    long size = read_file(out, g_list, sizeof(g_list));
    CHECK(size > 0);
    g_list_size = size > 0 ? (size_t)size : 0;
}

static void published(const char *version, const char *key)
{
    list_of(version);
    sign_list(key);
}

/* 1 = the list is believed. */
static int believed(void)
{
    static release wanted;
    g_error = "";
    *g_latest = '\0';
    int ok = !look(&wanted);
    CHECK(ok == !strcmp(g_error, ""), "%d \"%s\"", ok, g_error);
    CHECK(ok == (*g_latest != '\0'), "a version of a list not believed was kept");
    return ok;
}

/* A loader that takes the new service; asks = 1: the new service then asks the old one to leave. */
static int g_asks, g_received_bytes;
static void *loader(void *arg)
{
    int listener = (int)(intptr_t)arg, fd = accept(listener, 0, 0);
    char data[4096];
    for (ssize_t got; fd >= 0 && (got = recv(fd, data, sizeof(data), 0)) > 0;)
        __atomic_fetch_add(&g_received_bytes, (int)got, __ATOMIC_RELEASE);
    if (g_asks)
        __atomic_store_n(&g_leaving, 1, __ATOMIC_RELEASE);
    if (fd >= 0)
        close(fd);
    close(listener);
    return 0;
}

static void start_loader(int asks)
{
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(LOADER_PORT)};
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int fd = socket(AF_INET, SOCK_STREAM, 0), on = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    CHECK(!bind(fd, (struct sockaddr *)&address, sizeof(address)) && !listen(fd, 1));
    g_asks = asks;
    pthread_t thread;
    pthread_create(&thread, 0, loader, (void *)(intptr_t)fd);
    pthread_detach(thread);
}

/* ---- which lists are believed ---- */

static void main_and_reserve(void)
{
    published("9.0.0", "main");
    CHECK(believed() && !strcmp(g_latest, "9.0.0"));
    published("9.0.1", "reserve");
    CHECK(believed() && !strcmp(g_latest, "9.0.1"));
}

static void unsigned_list(void)
{
    list_of("9.0.0");
    CHECK(!believed() && !strcmp(g_error, "file"));
}

static void wrong_key(void)
{
    published("9.0.0", "other");
    CHECK(!believed());
    CHECK(!strcmp(g_error, "file"));
}

static void altered(void)
{
    published("9.0.0", "main");
    char whole[sizeof(g_list)];
    size_t size = g_list_size;
    memcpy(whole, g_list, size);
    CHECK(believed());
    /* every byte of the list: the version, each name, hash and size, and the signature itself */
    for (size_t i = 0; i < size; i++) {
        memcpy(g_list, whole, size);
        g_list[i] ^= 1;
        CHECK(!believed(), "byte %zu changed to %02x", i, (unsigned char)g_list[i]);
    }
    for (size_t cut = 0; cut < size; cut += 7) {
        memcpy(g_list, whole, size);
        g_list_size = cut;
        CHECK(!believed(), "cut at %zu", cut);
    }
}

static void extra_content(void)
{
    static const char *const extras[] = {"\n", "x", "version=10.0.0\n", "othervisor.elf=00 1\n",
                                         "signature=00\n", "\r\n"};
    published("9.0.0", "main");
    size_t size = g_list_size;
    for (size_t i = 0; i < sizeof(extras) / sizeof(*extras); i++) {
        strcpy(g_list + size, extras[i]);
        g_list_size = size + strlen(extras[i]);
        CHECK(!believed(), "with %zu after the signature", i);
    }
    g_list[size] = '\0'; /* a zero would hide what comes after it from the text functions */
    memcpy(g_list + size + 1, "version=10.0.0\n", 15);
    g_list_size = size + 16;
    CHECK(!believed());
    g_list_size = size - 1; /* without the end of its line */
    CHECK(!believed());
}

/* 0.2.0 reads the list without knowing the signature: what it needs is still there. */
static void old_versions_read_it(void)
{
    published("0.2.2", "main");
    CHECK(g_list_size < 4095, "%zu bytes: more than they take", g_list_size);
    release wanted;
    g_list[g_list_size] = '\0';
    CHECK(!read_release(g_list, &wanted) && !strcmp(wanted.version, "0.2.2"));
    for (size_t i = 0; i < COUNT; i++)
        CHECK(wanted.file[i].size > 0);
}

static void keys_of_the_repository(void)
{
    static char text[4096];
    char path[512];
    path_of(path, sizeof(path), getenv("OTHERVISOR_ROOT"), "ps5/service/update_keys.pub");
    CHECK(read_file(path, text, sizeof(text)) > 0);
    int count = 0;
    for (char *at = text; (at = strstr(at, "-----BEGIN PUBLIC KEY-----")); count++) {
        char *end = strstr(at, "-----END PUBLIC KEY-----");
        CHECK(end);
        if (!end)
            return;
        end += strlen("-----END PUBLIC KEY-----");
        char pem[1024];
        snprintf(pem, sizeof(pem), "%.*s\n", (int)(end - at), at);
        mbedtls_pk_context key;
        mbedtls_pk_init(&key);
        CHECK(!mbedtls_pk_parse_public_key(&key, (const unsigned char *)pem, strlen(pem) + 1), "key %d", count);
        CHECK(mbedtls_pk_can_do(&key, MBEDTLS_PK_ECDSA) && mbedtls_pk_get_bitlen(&key) == 256, "key %d", count);
        mbedtls_pk_free(&key);
        at = end;
    }
    CHECK(count == 2, "%d keys", count);
}

/* ---- what stays on the console ---- */

static void whole_update(void)
{
    install_old();
    published("9.0.0", "main");
    start_loader(1);
    install("");
    CHECK(all("new"), "%s %s", g_state, g_error);
    CHECK(__atomic_load_n(&g_received_bytes, __ATOMIC_ACQUIRE) > 0 && !strcmp(g_app, "9.0.0"));
    CHECK(holds(OLD, "othervisor.elf", "old contents of othervisor.elf"), "the old one is not kept");
}

static void old_version(void)
{
    install_old();
    published("0.0.9", "main");
    install("");
    CHECK(all("old") && !strcmp(g_state, "idle") && !*g_error, "%s %s", g_state, g_error);
    struct stat info;
    CHECK(stat(NEW, &info), "something was downloaded");
}

static void not_signed_nothing_changes(void)
{
    install_old();
    list_of("9.0.0");
    install("");
    struct stat info;
    CHECK(all("old") && !strcmp(g_error, "file") && stat(NEW, &info), "%s %s", g_state, g_error);
}

static void download_goes_wrong(void)
{
    struct { int *which; const char *error; } wrongs[] = {
        {&g_broken, "file"}, {&g_cut, "network"}, {&g_short, "file"}};
    published("9.0.0", "main");
    for (size_t w = 0; w < 3; w++)
        for (size_t i = 0; i < COUNT; i++) {
            install_old();
            *wrongs[w].which = (int)i;
            install("");
            CHECK(all("old") && !strcmp(g_error, wrongs[w].error), "file %zu: %s %s", i, g_state, g_error);
            *wrongs[w].which = -1;
        }
}

static void swap_fails_half_way(void)
{
    published("9.0.0", "main");
    for (size_t i = 0; i < APP_FILE; i++) {
        install_old();
        char path[512]; /* a folder where the copy beside the file goes: that file cannot be put */
        snprintf(path, sizeof(path), STREAM_FOLDER "/%s.new", FILES[i].name);
        CHECK(!mkdir(path, 0777));
        install("");
        CHECK(all("old") && !strcmp(g_error, "disk"), "file %zu: %s %s", i, g_state, g_error);
    }
}

static void no_loader(void)
{
    install_old();
    published("9.0.0", "main");
    install("");
    CHECK(all("old") && !strcmp(g_error, "start"), "%s %s", g_state, g_error);
}

static void new_service_does_not_start(void)
{
    install_old();
    published("9.0.0", "main");
    start_loader(0);
    install("");
    CHECK(__atomic_load_n(&g_received_bytes, __ATOMIC_ACQUIRE) > 0, "the new one was not sent");
    CHECK(all("old") && !strcmp(g_error, "start"), "%s %s", g_state, g_error);
}

static void game_open(void)
{
    install_old();
    published("9.0.0", "main");
    g_game = 1;
    install("");
    CHECK(all("old") && !strcmp(g_error, "game"), "%s %s", g_state, g_error);
}

static void malformed_release_sizes(void)
{
    static const char *const bad_sizes[] = {"0", "-10", "100abc", "999999999999999999999999", " 100", ""};
    for (size_t b = 0; b < sizeof(bad_sizes) / sizeof(*bad_sizes); b++) {
        char text[2048];
        size_t used = (size_t)snprintf(text, sizeof(text), "version=9.9.9\n");
        for (size_t i = 0; i < COUNT; i++) {
            const char *sz = i == 0 ? bad_sizes[b] : "123";
            used += (size_t)snprintf(text + used, sizeof(text) - used,
                                     "%s=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef %s\n",
                                     FILES[i].name, sz);
        }
        release parsed;
        CHECK(read_release(text, &parsed) == -1, "accepted malformed size '%s'", bad_sizes[b]);
    }
}

int main(int argc, char **argv)
{
    static const struct { const char *name; void (*test)(void); } cases[] = {
        {"signed by the main key, and by the reserve", main_and_reserve},
        {"without a signature", unsigned_list},
        {"signed by another key", wrong_key},
        {"any byte changed, or cut short", altered},
        {"something after the signature", extra_content},
        {"0.2.0 can read it", old_versions_read_it},
        {"the two keys of the repository", keys_of_the_repository},
        {"a whole update", whole_update},
        {"a signed older version", old_version},
        {"an unsigned list changes nothing", not_signed_nothing_changes},
        {"a download broken, cut or short", download_goes_wrong},
        {"the swap fails half way", swap_fails_half_way},
        {"no payload loader", no_loader},
        {"the new service does not start", new_service_does_not_start},
        {"a game is open", game_open},
        {"malformed release file sizes", malformed_release_sizes},
    };
    if (argc != 2)
        return 2;
    g_keys = argv[1];
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++)
        run_case(cases[i].name, cases[i].test);
    return finish("update");
}
