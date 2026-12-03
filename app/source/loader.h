#pragma once
// Background loading. The UI thread says what it wants, most important first; a worker
// thread fetches and decodes it from the bridge, so the screen never waits on Wi-Fi.

#include <stdbool.h>

#include "jpeg.h"
#include "net.h"

#define LIST_PAGE 100

typedef struct {
    char id[16];
    char kind[12];
    char name[96];
} Item;

typedef enum { JOB_NONE, JOB_FIND, JOB_LIST, JOB_THUMB, JOB_EYES } JobKind;

typedef struct {
    JobKind kind;
    int index;   // photo index (LIST: first index of the page)
    char id[16]; // photo id for THUMB / EYES
} Job;

typedef struct {
    Job job;
    bool ok;
    char err[64];
    Bridge bridges[4];  // FIND
    int nbridges;
    int total, count;   // LIST
    char name[64];      // LIST: the bridge's own name
    Item *items;        // LIST: count items, free() when done
    Image img[2];       // THUMB: img[0]; EYES: left, right
} Loaded;

void loader_start(void);
void loader_stop(void);
void loader_set_bridge(const Bridge *b);
// Replace the wish list. Jobs already being fetched are skipped by the worker.
void loader_want(const Job *jobs, int n);
bool loader_is_busy_with(const Job *j);
// Take one finished result, if any. Returns false when there is none.
bool loader_take(Loaded *out);
void loader_free_result(Loaded *r);
bool job_same(const Job *a, const Job *b);
