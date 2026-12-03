#include "loader.h"

#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_WANTS 32
#define MAX_RESULTS 8
// The bridge only serves what is ready, so anything slower than this is a lost connection.
#define TIMEOUT_MS 4000

static Thread thread;
static LightLock lock;
static LightEvent wake;
static volatile bool quit;

static Bridge bridge;
static Job wants[MAX_WANTS];
static int nwants;
static Job busy;
static Loaded results[MAX_RESULTS];
static int nresults;

bool job_same(const Job *a, const Job *b) {
    return a->kind == b->kind && a->index == b->index && !strcmp(a->id, b->id);
}

static int get(const Bridge *b, const char *path, int timeout_ms, unsigned char **body, size_t *len,
               Loaded *r) {
    return http_get(b->host, b->port, path, timeout_ms, body, len, r->err, sizeof(r->err));
}

static int get_jpeg(const Bridge *b, const char *path, Image *im, Loaded *r) {
    unsigned char *body;
    size_t len;
    // Wi-Fi loses a connection now and then: try once more before giving up.
    if (get(b, path, TIMEOUT_MS, &body, &len, r) && (quit || get(b, path, TIMEOUT_MS, &body, &len, r)))
        return -1;
    int rc = jpeg_decode(body, len, im);
    free(body);
    if (rc) snprintf(r->err, sizeof(r->err), "Couldn't read a photo");
    return rc;
}

static void do_list(const Bridge *b, Loaded *r) {
    char path[64];
    snprintf(path, sizeof(path), "/v1/list?offset=%d&limit=%d", r->job.index, LIST_PAGE);
    unsigned char *body;
    size_t len;
    if (get(b, path, TIMEOUT_MS, &body, &len, r)) return;
    char *text = realloc(body, len + 1);
    text[len] = 0;
    r->items = calloc(LIST_PAGE, sizeof(Item));
    char *save, *line = strtok_r(text, "\n", &save);
    if (!line || sscanf(line, "total %d %63[^\n]", &r->total, r->name) < 1) {
        snprintf(r->err, sizeof(r->err), "That isn't a Stereoscope bridge");
    } else {
        while ((line = strtok_r(NULL, "\n", &save)) && r->count < LIST_PAGE) {
            Item *it = &r->items[r->count];
            int w, h, at = 0;
            if (sscanf(line, "%15[^\t]\t%11[^\t]\t%d\t%d\t%n", it->id, it->kind, &w, &h, &at) >= 4 && at) {
                snprintf(it->name, sizeof(it->name), "%s", line + at);
                r->count++;
            }
        }
        r->ok = true;
    }
    free(text);
}

static void run(Loaded *r, const Bridge *b) {
    char path[64];
    switch (r->job.kind) {
    case JOB_FIND:
        r->nbridges = discover(r->bridges, 4);
        r->ok = true;
        break;
    case JOB_LIST:
        do_list(b, r);
        break;
    case JOB_THUMB:
        snprintf(path, sizeof(path), "/v1/photo/%.15s/thumb.jpg", r->job.id);
        r->ok = get_jpeg(b, path, &r->img[0], r) == 0;
        break;
    case JOB_EYES:
        snprintf(path, sizeof(path), "/v1/photo/%.15s/left.jpg", r->job.id);
        if (get_jpeg(b, path, &r->img[0], r)) break;
        snprintf(path, sizeof(path), "/v1/photo/%.15s/right.jpg", r->job.id);
        if (get_jpeg(b, path, &r->img[1], r)) {
            image_free(&r->img[0]);
            break;
        }
        r->ok = true;
        break;
    default:
        break;
    }
}

static void worker(void *arg) {
    (void)arg;
    while (!quit) {
        Job job = {0};
        Bridge b;
        LightLock_Lock(&lock);
        if (nwants > 0 && nresults < MAX_RESULTS) {
            job = wants[0];
            memmove(wants, wants + 1, (nwants - 1) * sizeof(Job));
            nwants--;
            busy = job;
        }
        b = bridge;
        LightLock_Unlock(&lock);
        if (job.kind == JOB_NONE) {
            LightEvent_WaitTimeout(&wake, 100 * 1000000LL);
            continue;
        }
        Loaded r = {.job = job};
        run(&r, &b);
        LightLock_Lock(&lock);
        results[nresults++] = r;
        busy = (Job){0};
        LightLock_Unlock(&lock);
    }
}

void loader_start(void) {
    LightLock_Init(&lock);
    LightEvent_Init(&wake, RESET_ONESHOT);
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    // Lower priority than the UI (a higher number), so drawing always comes first.
    thread = threadCreate(worker, NULL, 64 * 1024, prio + 1, -2, false);
}

void loader_stop(void) {
    quit = true;
    net_abort = true;
    LightEvent_Signal(&wake);
    if (thread) {
        threadJoin(thread, 3000000000ULL);
        threadFree(thread);
        thread = NULL;
    }
    Loaded r;
    while (loader_take(&r)) loader_free_result(&r);
}

void loader_set_bridge(const Bridge *b) {
    LightLock_Lock(&lock);
    bridge = *b;
    nwants = 0;
    LightLock_Unlock(&lock);
}

void loader_want(const Job *jobs, int n) {
    if (n > MAX_WANTS) n = MAX_WANTS;
    LightLock_Lock(&lock);
    nwants = 0;
    for (int i = 0; i < n; i++)
        if (!job_same(&jobs[i], &busy)) wants[nwants++] = jobs[i];
    LightLock_Unlock(&lock);
    if (n) LightEvent_Signal(&wake);
}

bool loader_is_busy_with(const Job *j) {
    LightLock_Lock(&lock);
    bool b = job_same(j, &busy);
    LightLock_Unlock(&lock);
    return b;
}

bool loader_take(Loaded *out) {
    LightLock_Lock(&lock);
    bool got = nresults > 0;
    if (got) {
        *out = results[0];
        memmove(results, results + 1, (nresults - 1) * sizeof(Loaded));
        nresults--;
    }
    LightLock_Unlock(&lock);
    return got;
}

void loader_free_result(Loaded *r) {
    free(r->items);
    image_free(&r->img[0]);
    image_free(&r->img[1]);
    memset(r, 0, sizeof(*r));
}
