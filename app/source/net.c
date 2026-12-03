#include "net.h"

#include <3ds.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define SOC_BUFFERSIZE 0x100000
#define MAX_BODY (4 * 1024 * 1024)

static u32 *soc_buf;
volatile bool net_abort;

int net_init(void) {
    soc_buf = memalign(0x1000, SOC_BUFFERSIZE);
    if (!soc_buf) return -1;
    if (R_FAILED(socInit(soc_buf, SOC_BUFFERSIZE))) {
        free(soc_buf);
        soc_buf = NULL;
        return -1;
    }
    return 0;
}

void net_exit(void) {
    if (!soc_buf) return;
    socExit();
    free(soc_buf);
    soc_buf = NULL;
}

static int resolve(const char *host, struct in_addr *out) {
    if (inet_aton(host, out)) return 0;
    struct hostent *he = gethostbyname(host);
    if (!he || !he->h_addr_list[0]) return -1;
    memcpy(out, he->h_addr_list[0], sizeof(*out));
    return 0;
}

static int wait_for(int fd, short events, u64 deadline) {
    // Short waits, so that leaving the app doesn't have to sit out a whole request.
    struct pollfd p = {.fd = fd, .events = events};
    int r = 0;
    for (u64 now = osGetTime(); r == 0 && now < deadline && !net_abort; now = osGetTime())
        r = poll(&p, 1, deadline - now < 200 ? (int)(deadline - now) : 200);
    return r > 0 ? 0 : -1;
}

static int connect_timeout(int fd, struct sockaddr_in *addr, u64 deadline) {
    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    int r = connect(fd, (struct sockaddr *)addr, sizeof(*addr));
    if (r < 0 && errno != EINPROGRESS) return -1;
    if (r < 0 && wait_for(fd, POLLOUT, deadline) < 0) return -1;
    fcntl(fd, F_SETFL, flags);
    return 0;
}

int http_get(const char *host, int port, const char *path, int timeout_ms,
             unsigned char **body, size_t *len, char *err, size_t errlen) {
    *body = NULL;
    *len = 0;
    // One deadline for the whole request, so a trickle of data can't stretch it.
    u64 deadline = osGetTime() + timeout_ms;
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(port)};
    if (resolve(host, &addr.sin_addr) < 0) {
        snprintf(err, errlen, "Can't find %s", host);
        return -1;
    }
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        snprintf(err, errlen, "No network (is Wi-Fi on?)");
        return -1;
    }
    if (connect_timeout(fd, &addr, deadline) < 0) {
        snprintf(err, errlen, "Can't reach %s:%d", host, port);
        close(fd);
        return -1;
    }

    char req[512];
    int n = snprintf(req, sizeof(req), "GET %s HTTP/1.0\r\nHost: %s:%d\r\nUser-Agent: Stereoscope-3DS/1\r\n\r\n",
                     path, host, port);
    if (send(fd, req, n, 0) != n) {
        snprintf(err, errlen, "Send failed");
        close(fd);
        return -1;
    }

    size_t cap = 64 * 1024, used = 0;
    unsigned char *buf = malloc(cap);
    for (;;) {
        if (wait_for(fd, POLLIN, deadline) < 0) {
            snprintf(err, errlen, "Bridge stopped answering");
            goto fail;
        }
        if (used == cap) {
            if (cap >= MAX_BODY) {
                snprintf(err, errlen, "Response too big");
                goto fail;
            }
            cap *= 2;
            unsigned char *nb = realloc(buf, cap);
            if (!nb) {
                snprintf(err, errlen, "Out of memory");
                goto fail;
            }
            buf = nb;
        }
        ssize_t got = recv(fd, buf + used, cap - used, 0);
        if (got < 0) {
            snprintf(err, errlen, "Connection dropped");
            goto fail;
        }
        if (got == 0) break;
        used += got;
    }
    close(fd);

    // Status line, then headers up to the blank line.
    int status = 0;
    if (used < 12 || sscanf((char *)buf, "HTTP/%*d.%*d %d", &status) != 1) {
        snprintf(err, errlen, "Not a Stereoscope bridge");
        free(buf);
        return -1;
    }
    unsigned char *start = NULL;
    for (size_t i = 0; i + 3 < used; i++) {
        if (memcmp(buf + i, "\r\n\r\n", 4) == 0) {
            start = buf + i + 4;
            break;
        }
    }
    if (!start || status != 200) {
        snprintf(err, errlen, "Bridge error %d", status);
        free(buf);
        return -1;
    }
    *len = used - (start - buf);
    memmove(buf, start, *len);
    *body = buf;
    return 0;

fail:
    close(fd);
    free(buf);
    return -1;
}

int discover(Bridge *found, int max) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return 0;
    // A real 3DS broadcasts without being asked. The Azahar emulator hands socket
    // options straight to the computer it runs on, which needs SO_BROADCAST (0x20 on
    // macOS and Windows); a 3DS rejects the unknown option and carries on.
    int one = 1;
    setsockopt(fd, SOL_SOCKET, 0x20, &one, sizeof(one));

    // Ask both the subnet's broadcast address and 255.255.255.255: some routers
    // drop one or the other.
    struct in_addr targets[2];
    int ntargets = 0;
    struct in_addr ip, mask, bcast;
    if (SOCU_GetIPInfo(&ip, &mask, &bcast) == 0 && bcast.s_addr) targets[ntargets++] = bcast;
    targets[ntargets++].s_addr = htonl(INADDR_BROADCAST);

    static const char question[] = "STEREOSCOPE?";
    int count = 0;
    u64 start = osGetTime(), last_send = 0;
    bool sent = false;
    while (osGetTime() - start < 1600 && count < max) {
        // Repeat the question a few times in case a packet is lost.
        if (!sent || osGetTime() - last_send >= 500) {
            for (int i = 0; i < ntargets; i++) {
                struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(DISCOVERY_PORT),
                                         .sin_addr = targets[i]};
                sendto(fd, question, sizeof(question) - 1, 0, (struct sockaddr *)&to, sizeof(to));
            }
            last_send = osGetTime();
            sent = true;
        }
        struct pollfd p = {.fd = fd, .events = POLLIN};
        if (poll(&p, 1, 100) <= 0) continue;

        char buf[128];
        struct sockaddr_in from;
        socklen_t fromlen = sizeof(from);
        ssize_t n = recvfrom(fd, buf, sizeof(buf) - 1, 0, (struct sockaddr *)&from, &fromlen);
        if (n <= 0) continue;
        buf[n] = 0;
        Bridge b = {0};
        if (sscanf(buf, "STEREOSCOPE %d %63[^\n]", &b.port, b.name) < 1) continue;
        snprintf(b.host, sizeof(b.host), "%s", inet_ntoa(from.sin_addr));
        bool seen = false;
        for (int i = 0; i < count; i++)
            if (!strcmp(found[i].host, b.host) && found[i].port == b.port) seen = true;
        if (!seen) found[count++] = b;
    }
    close(fd);
    return count;
}
