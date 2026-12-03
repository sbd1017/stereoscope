#pragma once
#include <stdbool.h>
#include <stddef.h>

#define DISCOVERY_PORT 8340

typedef struct {
    char host[64];
    int port;
    char name[64];
} Bridge;

// Start/stop the 3DS socket service.
int net_init(void);
void net_exit(void);

// Set to make any request in progress fail at once (used when leaving the app).
extern volatile bool net_abort;

// HTTP/1.0 GET http://host:port/path, in at most timeout_ms. On success returns 0 and sets *body/*len
// (free() the body). On failure returns -1 and writes a short reason to err.
int http_get(const char *host, int port, const char *path, int timeout_ms,
             unsigned char **body, size_t *len, char *err, size_t errlen);

// Ask the local network for Stereoscope bridges. Returns how many answered (up to max).
int discover(Bridge *found, int max);
