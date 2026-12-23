/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "https.h"

#include "authorities.h" /* made by build.py */

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <psa/crypto.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define CONNECT_MS 10000
#define DNS_MS 2000
#define HEAD_LIMIT 16384
#define REDIRECTS 5

void vr_log(const char *fmt, ...); /* stream.h does not go together with the socket headers */

typedef struct {
    int fd, secure;
    long long until; /* ms */
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context random;
    mbedtls_x509_crt authorities;
    mbedtls_ssl_config config;
    mbedtls_ssl_context tls;
} connection;

static long long now_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (long long)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static int wait_for(int fd, short what, long long until)
{
    long long left = until - now_ms();
    struct pollfd wait = {fd, what, 0};
    return left > 0 && poll(&wait, 1, (int)left) > 0;
}

static int bio_send(void *context, const unsigned char *data, size_t size)
{
    connection *c = context;
    ssize_t sent = send(c->fd, data, size, MSG_NOSIGNAL);
    if (sent >= 0)
        return (int)sent;
    return errno == EAGAIN || errno == EINTR ? MBEDTLS_ERR_SSL_WANT_WRITE : -1;
}

static int bio_receive(void *context, unsigned char *data, size_t size)
{
    connection *c = context;
    ssize_t got = recv(c->fd, data, size, 0);
    if (got >= 0)
        return (int)got;
    return errno == EAGAIN || errno == EINTR ? MBEDTLS_ERR_SSL_WANT_READ : -1;
}

/* 1 = try the call again, now that the socket is ready. */
static int again(connection *c, int result)
{
    if (result == MBEDTLS_ERR_SSL_WANT_READ)
        return wait_for(c->fd, POLLIN, c->until);
    if (result == MBEDTLS_ERR_SSL_WANT_WRITE)
        return wait_for(c->fd, POLLOUT, c->until);
#ifdef MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET
    if (result == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET)
        return now_ms() < c->until;
#endif
    return 0;
}

/* The addresses in the answer of a DNS server, at most max. */
static int read_addresses(const unsigned char *data, size_t size, struct in_addr *out, int max)
{
    size_t at = 12;
    int found = 0;
    if (size < at || (data[3] & 15))
        return 0;
    for (int left = 1 + (data[6] << 8 | data[7]), question = 1; left > 0 && found < max; left--, question = 0) {
        while (at < size && data[at] && data[at] < 0xc0)
            at += 1u + data[at];
        at += at < size && data[at] ? 2 : 1; /* a name ends with a zero or points to another */
        if (question) {
            at += 4;
            continue;
        }
        if (at + 10 > size)
            break;
        size_t length = (size_t)(data[at + 8] << 8 | data[at + 9]);
        int address = !data[at] && data[at + 1] == 1 && length == 4;
        at += 10;
        if (at + length > size)
            break;
        if (address)
            memcpy(&out[found++], data + at, 4);
        at += length;
    }
    return found;
}

/* Asks a public DNS server, without the system. A wrong answer does no harm: the certificate is checked. */
static int ask_server(uint32_t server, const char *host, struct in_addr *out, int max)
{
    unsigned char data[1500] = {0, 0, 1, 0, 0, 1}; /* one question, and the server may ask others */
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(53)};
    uint16_t id = (uint16_t)(now_ms() * 40503u >> 4);
    size_t used = 12;
    memcpy(data, &id, 2);
    for (const char *part = host; *part;) {
        size_t length = strcspn(part, ".");
        if (!length || length > 63 || used + length + 6 > 512)
            return 0;
        data[used++] = (unsigned char)length;
        memcpy(data + used, part, length);
        used += length;
        part += length + (part[length] == '.');
    }
    memcpy(data + used, "\0\0\1\0\1", 5); /* the end of the name, IPv4 address, internet */
    used += 5;
    address.sin_addr.s_addr = htonl(server);
    int fd = socket(AF_INET, SOCK_DGRAM, 0), found = 0;
    if (fd < 0)
        return 0;
    if (!connect(fd, (struct sockaddr *)&address, sizeof(address)) &&
        send(fd, data, used, MSG_NOSIGNAL) == (ssize_t)used && wait_for(fd, POLLIN, now_ms() + DNS_MS)) {
        ssize_t got = recv(fd, data, sizeof(data), 0);
        if (got > 12 && !memcmp(data, &id, 2))
            found = read_addresses(data, (size_t)got, out, max);
    }
    close(fd);
    return found;
}

static int ask_system(const char *host, struct in_addr *out, int max)
{
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *list = 0;
    int found = 0, error = getaddrinfo(host, "443", &hints, &list);
    if (error) {
        vr_log("  https: the system did not find %s, error %d\n", host, error);
        return 0;
    }
    for (struct addrinfo *at = list; at && found < max; at = at->ai_next)
        out[found++] = ((struct sockaddr_in *)(void *)at->ai_addr)->sin_addr;
    freeaddrinfo(list);
    return found;
}

static int ask_public(const char *host, struct in_addr *out, int max)
{
    static const uint32_t servers[] = {0x01010101, 0x08080808, 0x01010101, 0x08080808};
    int found = 0;
    for (size_t i = 0; i < sizeof(servers) / sizeof(*servers) && !found; i++)
        found = ask_server(servers[i], host, out, max);
    if (!found)
        vr_log("  https: the public DNS servers did not find %s\n", host);
    return found;
}

/* The system may take 30 seconds to say that it did not find a name: after that, it is only asked when the
 * public servers do not answer. */
static int find_host(const char *host, struct in_addr *out, int max)
{
    static int system_failed;
    int found = system_failed ? ask_public(host, out, max) : ask_system(host, out, max);
    if (found)
        return found;
    system_failed = !system_failed;
    return system_failed ? ask_public(host, out, max) : ask_system(host, out, max);
}

static int connect_to(const char *host, const char *port, long long *until)
{
    struct in_addr found[4];
    long long before = now_ms();
    int count = find_host(host, found, 4), fd = -1, error = 0;
    *until += now_ms() - before; /* a slow DNS does not use up the time of the download */
    for (int i = 0; i < count && fd < 0; i++) {
        struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons((uint16_t)atoi(port)),
                                      .sin_addr = found[i]};
        fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0)
            break;
        fcntl(fd, F_SETFL, O_NONBLOCK);
        error = connect(fd, (struct sockaddr *)&address, sizeof(address)) ? errno : 0;
        socklen_t length = sizeof(error);
        long long limit = now_ms() + CONNECT_MS;
        if (error == EINPROGRESS && (!wait_for(fd, POLLOUT, limit < *until ? limit : *until) ||
                                     getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length)))
            error = ETIMEDOUT;
        if (error) {
            close(fd);
            fd = -1;
        }
    }
    if (count && fd < 0)
        vr_log("  https: no connection to %s, error %d\n", host, error);
    return fd;
}

static int start_tls(connection *c, const char *host)
{
    int result = psa_crypto_init();
    if (!result)
        result = mbedtls_ctr_drbg_seed(&c->random, mbedtls_entropy_func, &c->entropy, 0, 0);
    if (!result)
        result = mbedtls_x509_crt_parse(&c->authorities, authorities_pem, sizeof(authorities_pem)) < 0;
    if (!result)
        result = mbedtls_ssl_config_defaults(&c->config, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                             MBEDTLS_SSL_PRESET_DEFAULT);
    if (result)
        return -1;
    mbedtls_ssl_conf_authmode(&c->config, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&c->config, &c->authorities, 0);
    mbedtls_ssl_conf_rng(&c->config, mbedtls_ctr_drbg_random, &c->random);
    if (mbedtls_ssl_setup(&c->tls, &c->config) || mbedtls_ssl_set_hostname(&c->tls, host))
        return -1;
    mbedtls_ssl_set_bio(&c->tls, c, bio_send, bio_receive, 0);
    while ((result = mbedtls_ssl_handshake(&c->tls)))
        if (!again(c, result)) {
            vr_log("  https: no TLS with %s, error -0x%x, certificate 0x%x\n", host, (unsigned)-result,
                   (unsigned)mbedtls_ssl_get_verify_result(&c->tls));
            return -1;
        }
    return mbedtls_ssl_get_verify_result(&c->tls) ? -1 : 0;
}

static int write_all(connection *c, const char *data, size_t size)
{
    while (size) {
        int done = c->secure ? mbedtls_ssl_write(&c->tls, (const unsigned char *)data, size)
                             : bio_send(c, (const unsigned char *)data, size);
        if (done > 0) {
            data += done;
            size -= (size_t)done;
        } else if (!again(c, done)) {
            return -1;
        }
    }
    return 0;
}

/* Bytes read, 0 = the end, below 0 = an error. */
static int read_some(connection *c, void *data, size_t size)
{
    for (;;) {
        int got = c->secure ? mbedtls_ssl_read(&c->tls, data, size) : bio_receive(c, data, size);
        if (got == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
            return 0;
        if (got >= 0)
            return got;
        if (!again(c, got))
            return -1;
    }
}

static const char *header(const char *head, const char *name)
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

/* 0 = done, 1 = next holds where to go, -1 = failed. */
static int exchange(connection *c, const char *host, const char *path, char *next, size_t next_size,
                    int (*sink)(void *, const void *, size_t), void *context, size_t limit)
{
    static char data[HEAD_LIMIT + 1];
    int length = snprintf(data, sizeof(data),
                          "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: othervisor\r\nAccept: */*\r\n"
                          "Accept-Encoding: identity\r\nConnection: close\r\n\r\n", path, host);
    if (length <= 0 || (size_t)length >= sizeof(data) || write_all(c, data, (size_t)length))
        return -1;
    size_t used = 0;
    char *body = 0;
    while (!body) {
        int got = used < HEAD_LIMIT ? read_some(c, data + used, HEAD_LIMIT - used) : -1;
        if (got <= 0)
            return -1;
        used += (size_t)got;
        data[used] = '\0';
        body = strstr(data, "\r\n\r\n");
    }
    *body = '\0';
    body += 4;
    int status = 0;
    if (sscanf(data, "HTTP/1.%*d %d", &status) != 1)
        return -1;
    if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
        const char *to = header(data, "Location");
        size_t size = to ? strcspn(to, "\r\n") : 0;
        if (!size || size >= next_size)
            return -1;
        memcpy(next, to, size);
        next[size] = '\0';
        return 1;
    }
    if (status != 200 || header(data, "Transfer-Encoding")) {
        vr_log("  https: %s answered %d\n", host, status);
        return -1;
    }
    const char *told = header(data, "Content-Length");
    size_t expected = told ? strtoull(told, 0, 10) : 0, total = used - (size_t)(body - data);
    if (expected > limit || total > limit || (total && sink(context, body, total)))
        return -1;
    while (!told || total < expected) {
        int got = read_some(c, data, HEAD_LIMIT);
        if (got < 0)
            return -1;
        if (!got)
            break;
        total += (size_t)got;
        if (total > limit || sink(context, data, (size_t)got))
            return -1;
    }
    return told && total != expected ? -1 : 0;
}

int https_get(const char *url, int (*sink)(void *context, const void *data, size_t size), void *context,
              size_t limit, int seconds)
{
    char at[2048], next[2048];
    long long until = now_ms() + seconds * 1000ll;
    if (strlen(url) >= sizeof(at))
        return -1;
    strcpy(at, url);
    for (int hop = 0; hop <= REDIRECTS; hop++) {
        static connection c;
        char host[256], port[6] = "443";
        memset(&c, 0, sizeof(c));
        c.until = until;
        c.secure = !strncmp(at, "https://", 8);
        char *name = at + 8;
#ifdef OTHERVISOR_HOST /* the tests on the PC have no certificate */
        if (!c.secure && !strncmp(at, "http://127.0.0.1:", 17))
            name = at + 7;
        else
#endif
        if (!c.secure)
            return -1;
        size_t length = strcspn(name, "/:");
        if (!length || length >= sizeof(host))
            return -1;
        memcpy(host, name, length);
        host[length] = '\0';
        const char *path = name + length;
        if (*path == ':') {
            size_t digits = strspn(path + 1, "0123456789");
            if (!digits || digits >= sizeof(port))
                return -1;
            memcpy(port, path + 1, digits);
            port[digits] = '\0';
            path += 1 + digits;
        }
        if (*path != '/')
            return -1;
        c.fd = connect_to(host, port, &until);
        if (c.fd < 0)
            return -1;
        c.until = until;
        mbedtls_entropy_init(&c.entropy);
        mbedtls_ctr_drbg_init(&c.random);
        mbedtls_x509_crt_init(&c.authorities);
        mbedtls_ssl_config_init(&c.config);
        mbedtls_ssl_init(&c.tls);
        int result = c.secure && start_tls(&c, host)
                         ? -1 : exchange(&c, host, path, next, sizeof(next), sink, context, limit);
        mbedtls_ssl_free(&c.tls);
        mbedtls_ssl_config_free(&c.config);
        mbedtls_x509_crt_free(&c.authorities);
        mbedtls_ctr_drbg_free(&c.random);
        mbedtls_entropy_free(&c.entropy);
        close(c.fd);
        if (result <= 0)
            return result;
        strcpy(at, next);
    }
    return -1;
}
