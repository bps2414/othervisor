/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Edge cases, fuzzing and concurrency tests for ps5/service/settings.c and ps5/service/https.c. */
#define FOLDER "data"
#include "../ps5/service/settings.c"
#include "../ps5/service/https.c"

#include "case.h"

#include <pthread.h>
#include <sys/stat.h>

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

int write_file(const char *path, const void *data, size_t size)
{
    char temporary[256];
    snprintf(temporary, sizeof(temporary), "%s.new.%lu", path, (unsigned long)pthread_self());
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

/* ---- settings.c boundary and fuzzing ---- */

static void settings_boundaries(void)
{
    unlink(CONFIG_FILE);
    CHECK(!strcmp(settings_level(), ""), "missing file should give empty level");
    CHECK(settings_first_time() == 1);
    CHECK(!strcmp(settings_level(), "recommended"), "got %s", settings_level());
    CHECK(settings_first_time() == 0, "second first_time should be a no-op");

    /* Near-LIMIT config without trailing newline must never overflow merged[]. */
    char huge[LIMIT];
    memset(huge, ';', sizeof(huge) - 2);
    huge[sizeof(huge) - 2] = '\0';
    CHECK(write_file(CONFIG_FILE, huge, sizeof(huge) - 2) == 0);
    /* Adding a key when no space remains must fail cleanly instead of overflowing. */
    CHECK(settings_merge("fps=60\n") == -1);

    /* Exact LIMIT-2 comment file with no trailing newline, empty merge stays within bounds. */
    memset(huge, ';', sizeof(huge) - 3);
    huge[sizeof(huge) - 3] = '\0';
    CHECK(write_file(CONFIG_FILE, huge, sizeof(huge) - 3) == 0);
    CHECK(settings_merge("") == 0);

    /* Old Portuguese names still rename and merge cleanly. */
    const char *old_ini = "qualidade=sim\nlargura=2560\naltura=1440\naudio=ambos\n";
    CHECK(write_file(CONFIG_FILE, old_ini, strlen(old_ini)) == 0);
    settings_update_names(CONFIG_FILE);
    char check_buf[512];
    CHECK(read_file(CONFIG_FILE, check_buf, sizeof(check_buf)) > 0);
    CHECK(strstr(check_buf, "quality=yes") && strstr(check_buf, "width=2560") &&
          strstr(check_buf, "audio=both"), "renamed=%s", check_buf);

    /* Random malformed inputs to settings_merge. */
    srand(11);
    static const char alpha[] = "abcdefghijklmnopqrstuvwxyz0123456789=;# \t\r\n";
    for (int n = 0; n < 300; n++) {
        char line[256];
        size_t len = (size_t)rand() % (sizeof(line) - 1);
        for (size_t i = 0; i < len; i++)
            line[i] = alpha[(size_t)rand() % (sizeof(alpha) - 1)];
        line[len] = '\0';
        if (n % 20 == 0)
            write_file(CONFIG_FILE, "video=1\nfps=60\n", 15);
        (void)settings_merge(line);
        char summary[512];
        (void)settings_summary(summary, sizeof(summary));
        (void)settings_level();
    }
    unlink(CONFIG_FILE);
}

static int g_settings_run;

static void *settings_worker(void *arg)
{
    int id = *(int *)arg;
    char summary[512];
    for (int i = 0; i < 60 && __atomic_load_n(&g_settings_run, __ATOMIC_ACQUIRE); i++) {
        switch ((id + i) % 5) {
        case 0: (void)settings_merge("fps=60\nbitrate=30000\n"); break;
        case 1: (void)settings_set_level((i & 1) ? "recommended" : "economy"); break;
        case 2: (void)settings_summary(summary, sizeof(summary)); break;
        case 3: (void)settings_level(); break;
        case 4: (void)settings_first_time(); break;
        }
    }
    return 0;
}

static void settings_concurrency(void)
{
    unlink(CONFIG_FILE);
    CHECK(settings_first_time() == 1);
    __atomic_store_n(&g_settings_run, 1, __ATOMIC_RELEASE);
    pthread_t th[4];
    int ids[4] = {0, 1, 2, 3};
    for (int i = 0; i < 4; i++)
        CHECK(pthread_create(&th[i], 0, settings_worker, &ids[i]) == 0);
    for (int i = 0; i < 4; i++)
        pthread_join(th[i], 0);
    __atomic_store_n(&g_settings_run, 0, __ATOMIC_RELEASE);
    char summary[512];
    CHECK(settings_summary(summary, sizeof(summary)) > 0);
    unlink(CONFIG_FILE);
}

/* ---- https.c DNS parser and HTTP helpers ---- */

static int run_dns(const unsigned char *buf, size_t size, struct in_addr *out, int max)
{
    unsigned char *exact = malloc(size ? size : 1);
    if (size)
        memcpy(exact, buf, size);
    int found = read_addresses(exact, size, out, max);
    free(exact);
    return found;
}

static void dns_edge_cases(void)
{
    struct in_addr out[4];

    /* Valid 1-question, 2-answer DNS reply with compression pointer + AAAA ignored + A accepted. */
    static const unsigned char valid[] = {
        0x12, 0x34, 0x81, 0x80, 0x00, 0x01, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00,
        /* Q: example.com A IN */
        7, 'e','x','a','m','p','l','e', 3, 'c','o','m', 0, 0x00, 0x01, 0x00, 0x01,
        /* A1: ptr -> 1.2.3.4 */
        0xc0, 0x0c, 0x00, 0x01, 0x00, 0x01, 0, 0, 0, 60, 0x00, 0x04, 1, 2, 3, 4,
        /* A2: AAAA (ignored) */
        0xc0, 0x0c, 0x00, 0x1c, 0x00, 0x01, 0, 0, 0, 60, 0x00, 0x10,
        0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,1,
        /* A3: ptr -> 5.6.7.8 */
        0xc0, 0x0c, 0x00, 0x01, 0x00, 0x01, 0, 0, 0, 60, 0x00, 0x04, 5, 6, 7, 8,
    };
    int n = run_dns(valid, sizeof(valid), out, 4);
    CHECK(n == 2 && out[0].s_addr == htonl(0x01020304u) && out[1].s_addr == htonl(0x05060708u),
          "got %d", n);
    /* Every truncated prefix must never over-read. */
    for (size_t cut = 0; cut < sizeof(valid); cut++)
        (void)run_dns(valid, cut, out, 4);

    /* qdcount=0 with 1 answer */
    static const unsigned char qd0[] = {
        0, 0, 0x81, 0x80, 0x00, 0x00, 0x00, 0x01, 0, 0, 0, 0,
        0, 0x00, 0x01, 0x00, 0x01, 0, 0, 0, 10, 0x00, 0x04, 10, 0, 0, 1,
    };
    CHECK(run_dns(qd0, sizeof(qd0), out, 4) == 1 && out[0].s_addr == htonl(0x0a000001u));

    /* qdcount=2 followed by 1 answer */
    static const unsigned char qd2[] = {
        0, 0, 0x81, 0x80, 0x00, 0x02, 0x00, 0x01, 0, 0, 0, 0,
        1, 'a', 0, 0x00, 0x01, 0x00, 0x01,
        1, 'b', 0, 0x00, 0x01, 0x00, 0x01,
        0xc0, 0x0c, 0x00, 0x01, 0x00, 0x01, 0, 0, 0, 10, 0x00, 0x04, 9, 9, 9, 9,
    };
    CHECK(run_dns(qd2, sizeof(qd2), out, 4) == 1 && out[0].s_addr == htonl(0x09090909u));

    /* Invalid reserved label types 0x40 / 0x80, truncated pointer 0xc0, non-IN class, RCODE!=0 */
    static const unsigned char bad_label[] = {
        0, 0, 0x81, 0x80, 0x00, 0x00, 0x00, 0x01, 0, 0, 0, 0,
        0x40, 0x01, 0, 0x00, 0x01, 0x00, 0x01, 0, 0, 0, 10, 0x00, 0x04, 1, 1, 1, 1,
    };
    CHECK(run_dns(bad_label, sizeof(bad_label), out, 4) == 0);

    static const unsigned char trunc_ptr[] = {
        0, 0, 0x81, 0x80, 0x00, 0x00, 0x00, 0x01, 0, 0, 0, 0, 0xc0,
    };
    CHECK(run_dns(trunc_ptr, sizeof(trunc_ptr), out, 4) == 0);

    static const unsigned char non_in[] = {
        0, 0, 0x81, 0x80, 0x00, 0x00, 0x00, 0x01, 0, 0, 0, 0,
        0, 0x00, 0x01, 0x00, 0x03, 0, 0, 0, 10, 0x00, 0x04, 1, 1, 1, 1,
    };
    CHECK(run_dns(non_in, sizeof(non_in), out, 4) == 0);

    static const unsigned char huge_counts[] = {
        0, 0, 0x81, 0x80, 0xff, 0xff, 0xff, 0xff, 0, 0, 0, 0, 0,
    };
    CHECK(run_dns(huge_counts, sizeof(huge_counts), out, 4) == 0);
}

static void dns_fuzz(void)
{
    const char *seed = getenv("OTHERVISOR_RANDOM");
    const int count = seed ? 200000 : 20000;
    srand(seed ? (unsigned)atoi(seed) : 13u);
    struct in_addr out[4];
    unsigned char buf[512];
    for (int n = 0; n < count; n++) {
        size_t size = (size_t)rand() % sizeof(buf);
        for (size_t i = 0; i < size; i++)
            buf[i] = (unsigned char)rand();
        if (size >= 12 && (rand() % 3)) {
            buf[3] &= 0xf0; /* RCODE = 0 so parser proceeds */
            buf[4] = 0;
            buf[5] = (unsigned char)(rand() % 4);
            buf[6] = 0;
            buf[7] = (unsigned char)(rand() % 8);
        }
        int found = run_dns(buf, size, out, 4);
        CHECK(found >= 0 && found <= 4, "found=%d", found);
    }
}

static int dummy_sink(void *ctx, const void *data, size_t size)
{
    (void)ctx, (void)data, (void)size;
    return 0;
}

static void http_helpers_and_urls(void)
{
    size_t val = 0;
    CHECK(parse_length("0\r\n", 1024, &val) == 0 && val == 0);
    CHECK(parse_length("1024 \r\n", 1024, &val) == 0 && val == 1024);
    CHECK(parse_length("1025\r\n", 1024, &val) == -1);
    CHECK(parse_length("-5\r\n", 1024, &val) == -1);
    CHECK(parse_length("10abc\r\n", 1024, &val) == -1);
    CHECK(parse_length("\r\n", 1024, &val) == -1);
    CHECK(parse_length("9999999999999999999999999999\r\n", 1024, &val) == -1);

    char raw[] = "HTTP/1.1 200 OK\r\nX:\0bad\r\n\r\nbody";
    char *end = find_header_end(raw, sizeof(raw) - 1);
    CHECK(end && memchr(raw, '\0', (size_t)(end - raw)) != 0);

    static const char *const bad_urls[] = {
        "", "http://example.com/", "https:///", "https://example.com",
        "https://127.0.0.1:0/", "https://127.0.0.1:65536/", "https://127.0.0.1:99999/",
        "https://127.0.0.1:abc/", "http://127.0.0.1:0/", "http://127.0.0.1:70000/",
    };
    for (size_t i = 0; i < sizeof(bad_urls) / sizeof(*bad_urls); i++)
        CHECK(https_get(bad_urls[i], dummy_sink, 0, 1024, 1) == -1, "accepted %s", bad_urls[i]);
}

int main(void)
{
    mkdir("data", 0777);
    run_case("settings boundaries and fuzz", settings_boundaries);
    run_case("settings concurrency", settings_concurrency);
    run_case("DNS parser edge cases", dns_edge_cases);
    run_case("DNS parser fuzz", dns_fuzz);
    run_case("HTTPS parser helpers and URL checks", http_helpers_and_urls);
    return finish("service fuzz");
}
