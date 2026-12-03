// Stereoscope: browse stereo photos from a Stereoscope bridge and view them in 3D.
//
// Top screen: the photo, nothing else. Bottom screen: a filmstrip of photos, the depth
// control and a grid of the whole library. Everything is fetched in the background
// (loader.c), so the screens never wait on the network.

#include <3ds.h>
#include <citro2d.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "loader.h"
#include "net.h"
#include "pic.h"

#define CONFIG_DIR "sdmc:/config/stereoscope"
// Settings used to be here, but the Homebrew Launcher lists every folder in /3ds, and
// one with the same name as the app looks like the app.
#define OLD_CONFIG_DIR "sdmc:/3ds/stereoscope"
#define CONFIG_FILE CONFIG_DIR "/bridge.txt"
#define DEFAULT_PORT 8340

#define C_BG C2D_Color32(13, 14, 17, 255)
#define C_PANEL C2D_Color32(24, 26, 31, 255)
#define C_LINE C2D_Color32(38, 41, 48, 255)
#define C_TEXT C2D_Color32(238, 238, 242, 255)
#define C_DIM C2D_Color32(128, 132, 144, 255)
#define C_ACCENT C2D_Color32(255, 196, 64, 255)
#define C_GOOD C2D_Color32(110, 210, 140, 255)
#define C_ERROR C2D_Color32(255, 120, 108, 255)
#define C_BLACK C2D_Color32(0, 0, 0, 255)

// Filmstrip: the current photo large in the middle, its neighbours small and dim.
#define CARD_W 164
#define CARD_H 123
#define SIDE_W 104
#define SIDE_H 78
#define STRIP_Y 92
#define STRIP_STEP 128
#define SIDE_ALPHA 0.32f
// Depth slider.
#define SLIDER_X0 60
#define SLIDER_X1 236
#define SLIDER_Y 222
#define MAX_SHIFT 40
// Grid.
#define GRID_COLS 4
#define GRID_ROWS 3
#define GRID_PER (GRID_COLS * GRID_ROWS)
#define GRID_W 70
#define GRID_H 52
#define GRID_GAP 8
#define GRID_Y 30
#define GRID_ROW 62

#define FADE_FRAMES 10
#define NTHUMBS 32
#define NEYES 4
#define CHECK_MS 15000
#define CORNER 8  // radius drawn into corners.rgba

typedef enum { S_FINDING, S_NOBRIDGE, S_READY } State;

typedef struct {
    int index;  // -1 when empty
    Pic pic;
} ThumbSlot;

typedef struct {
    int index;
    Pic pic[2];
} EyeSlot;

static C3D_RenderTarget *top_left, *top_right, *bottom;
static C2D_TextBuf textbuf;
static C2D_Font f_small, f_body, f_label, f_title, f_name, f_hero;
static Pic rings, corners;

static State state;
static Bridge bridge;
static bool find_asked;
static Bridge typed;  // an address typed on the keyboard, applied at the next frame
static bool have_typed;
static int list_failures;

static int total = -1;  // photos on the bridge; -1 until the first list arrives
static Item *items;
static bool *have_page;

static int cur;       // the photo being looked at
static float slide;   // filmstrip animation offset, in cards
static bool grid_open;
static int grid_sel;

static int shift;     // extra separation between the eyes, in pixels
static bool swapped;
static int depth_show;  // frames left to show the depth value

static ThumbSlot thumbs[NTHUMBS];
static EyeSlot eyes[NEYES];
static int shown = -1, fading = -1, fade;

static char problem[96];
static u64 retry_at;
static u64 check_at;  // when to look for photos added or removed
static int waiting;  // frames the current photo has been missing from the top screen
static u32 frame;

// Touch tracking.
static enum { T_NONE, T_STRIP, T_SLIDER, T_OTHER } touch_kind;
static int touch_x0, touch_y0, touch_x, touch_y;
static float slide_at_touch;

static u64 now_ms(void) { return osGetTime(); }
static float lerp(float a, float b, float t) { return a + (b - a) * t; }
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// ---- configuration ---------------------------------------------------------

static bool parse_address(const char *s, Bridge *b) {
    char h[64];
    int p = DEFAULT_PORT;
    memset(b, 0, sizeof(*b));
    if (sscanf(s, " %63[^: \r\n]:%d", h, &p) < 1) return false;
    snprintf(b->host, sizeof(b->host), "%s", h);
    b->port = p;
    // An optional name follows the address.
    const char *sp = strchr(s, ' ');
    while (sp && *sp == ' ') sp++;
    snprintf(b->name, sizeof(b->name), "%s", sp && *sp ? sp : h);
    b->name[strcspn(b->name, "\r\n")] = 0;
    return true;
}

static bool read_config(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return false;
    char line[160] = "";
    fgets(line, sizeof(line), f);
    fclose(f);
    return parse_address(line, &bridge);
}

static bool save_config(void) {
    mkdir("sdmc:/config", 0777);
    mkdir(CONFIG_DIR, 0777);
    FILE *f = fopen(CONFIG_FILE, "w");
    if (!f) return false;
    bool ok = fprintf(f, "%s:%d %s\n", bridge.host, bridge.port, bridge.name) > 0;
    return fclose(f) == 0 && ok;
}

static bool load_config(void) {
    bool have = read_config(CONFIG_FILE);
    if (!have && read_config(OLD_CONFIG_DIR "/bridge.txt")) {
        have = true;
        if (!save_config()) return true;  // keep the old copy until the new one is safe
    }
    if (have) {
        remove(OLD_CONFIG_DIR "/bridge.txt");
        rmdir(OLD_CONFIG_DIR);  // only goes if it's empty
    }
    return have;
}

// ---- library and caches ----------------------------------------------------

// Frees textures, so only call it between C3D_FrameBegin and drawing, or at exit.
static void forget_library(void) {
    for (int i = 0; i < NTHUMBS; i++) {
        pic_free(&thumbs[i].pic);
        thumbs[i].index = -1;
    }
    for (int i = 0; i < NEYES; i++) {
        pic_free(&eyes[i].pic[0]);
        pic_free(&eyes[i].pic[1]);
        eyes[i].index = -1;
    }
    free(items);
    free(have_page);
    items = NULL;
    have_page = NULL;
    total = -1;
    cur = grid_sel = 0;
    slide = 0;
    shown = fading = -1;
    grid_open = false;
    problem[0] = 0;
    list_failures = 0;
    check_at = 0;
}

static void use_bridge(const Bridge *b) {
    forget_library();
    bridge = *b;
    loader_set_bridge(&bridge);
    save_config();
    state = S_READY;
}

static void start_search(void) {
    state = S_FINDING;
    find_asked = false;
}

static bool have_item(int i) {
    return items && i >= 0 && i < total && have_page[i / LIST_PAGE];
}

static Pic *thumb_of(int i) {
    for (int k = 0; k < NTHUMBS; k++)
        if (thumbs[k].index == i && thumbs[k].pic.ok) return &thumbs[k].pic;
    return NULL;
}

static EyeSlot *eyes_of(int i) {
    for (int k = 0; k < NEYES; k++)
        if (eyes[k].index == i && eyes[k].pic[0].ok) return &eyes[k];
    return NULL;
}

// Where the user is looking: the grid page, or the filmstrip.
static int focus(void) {
    return grid_open ? grid_sel / GRID_PER * GRID_PER + GRID_PER / 2 : cur;
}

static void store_thumb(int index, const Image *im) {
    int slot = -1, worst = -1;
    for (int k = 0; k < NTHUMBS && slot < 0; k++)
        if (thumbs[k].index < 0) slot = k;
    if (slot < 0) {  // full: drop the one furthest from where the user is
        for (int k = 0; k < NTHUMBS; k++) {
            int d = abs(thumbs[k].index - focus());
            if (d > worst) worst = d, slot = k;
        }
        pic_free(&thumbs[slot].pic);
    }
    thumbs[slot].index = pic_load(&thumbs[slot].pic, im) == 0 ? index : -1;
}

static bool eyes_needed(int i) {
    return i == shown || i == fading || abs(i - cur) <= 1;
}

static void store_eyes(int index, const Image im[2]) {
    int slot = -1;
    for (int k = 0; k < NEYES && slot < 0; k++)
        if (eyes[k].index < 0 || !eyes_needed(eyes[k].index)) slot = k;
    if (slot < 0) return;  // every slot is in use; it will be asked for again
    pic_free(&eyes[slot].pic[0]);
    pic_free(&eyes[slot].pic[1]);
    eyes[slot].index = -1;
    if (pic_load(&eyes[slot].pic[0], &im[0]) == 0 && pic_load(&eyes[slot].pic[1], &im[1]) == 0)
        eyes[slot].index = index;
    else {
        pic_free(&eyes[slot].pic[0]);
        pic_free(&eyes[slot].pic[1]);
    }
}

static bool list_differs(const Loaded *r) {
    if (r->total != total) return true;
    if (!have_page[0]) return false;
    for (int k = 0; k < r->count && k < total; k++)
        if (strcmp(items[k].id, r->items[k].id)) return true;
    return false;
}

// Where the photo at old index i is in the new first page, or -1.
static int moved_to(const Loaded *r, int i) {
    if (!have_item(i)) return -1;
    for (int k = 0; k < r->count && k < r->total; k++)
        if (!strcmp(items[i].id, r->items[k].id)) return k;
    return -1;
}

// The bridge has new or removed photos: take its new first page, and stay on the photo
// being looked at. Frees textures, like forget_library.
static void change_library(const Loaded *r) {
    int to = moved_to(r, cur), sel = moved_to(r, grid_sel), grew = r->total - total;
    bool later = cur >= LIST_PAGE;
    int new_shown = moved_to(r, shown), new_fading = moved_to(r, fading);
    for (int k = 0; k < NTHUMBS; k++) {
        thumbs[k].index = moved_to(r, thumbs[k].index);
        if (thumbs[k].index < 0) pic_free(&thumbs[k].pic);
    }
    for (int k = 0; k < NEYES; k++) {
        eyes[k].index = moved_to(r, eyes[k].index);
        if (eyes[k].index < 0) {
            pic_free(&eyes[k].pic[0]);
            pic_free(&eyes[k].pic[1]);
        }
    }
    shown = new_shown;
    fading = new_fading;
    free(items);
    free(have_page);
    total = r->total;
    items = calloc(total > 0 ? total : 1, sizeof(Item));
    have_page = calloc(total / LIST_PAGE + 1, sizeof(bool));
    for (int k = 0; k < r->count && k < total; k++) items[k] = r->items[k];
    have_page[0] = true;
    int last = total > 0 ? total - 1 : 0;
    // Past the first page the new place isn't known yet; new photos push it along.
    cur = clampi(to >= 0 ? to : later ? cur + grew : cur, 0, last);
    grid_sel = clampi(sel >= 0 ? sel : grid_sel >= LIST_PAGE ? grid_sel + grew : grid_sel, 0, last);
    if (total == 0) grid_open = false;
}

static void take_list(const Loaded *r) {
    // Older saved settings only have the address; learn the bridge's name from it.
    if (r->name[0] && strcmp(r->name, bridge.name)) {
        snprintf(bridge.name, sizeof(bridge.name), "%s", r->name);
        save_config();
    }
    if (r->job.index == 0) check_at = now_ms() + CHECK_MS;
    if (total < 0) {
        total = r->total;
        items = calloc(total > 0 ? total : 1, sizeof(Item));
        have_page = calloc(total / LIST_PAGE + 1, sizeof(bool));
    } else if (r->job.index != 0 && r->total != total) {
        check_at = 0;  // the library changed: look at the first page again
        return;
    } else if (r->job.index == 0 && list_differs(r)) {
        change_library(r);
        return;
    }
    for (int k = 0; k < r->count && r->job.index + k < total; k++) items[r->job.index + k] = r->items[k];
    have_page[r->job.index / LIST_PAGE] = true;
}

static void handle_results(void) {
    if (have_typed) {
        have_typed = false;
        use_bridge(&typed);
    }
    Loaded r;
    while (loader_take(&r)) {
        switch (r.job.kind) {
        case JOB_FIND:
            if (state == S_FINDING) {
                if (r.nbridges == 0) {
                    state = S_NOBRIDGE;
                } else {
                    // Sorted, so that each search with several bridges moves on to the next.
                    for (int i = 1; i < r.nbridges; i++)
                        for (int j = i; j > 0 && strcmp(r.bridges[j - 1].host, r.bridges[j].host) > 0; j--) {
                            Bridge t = r.bridges[j];
                            r.bridges[j] = r.bridges[j - 1];
                            r.bridges[j - 1] = t;
                        }
                    int pick = 0;
                    for (int i = 0; i < r.nbridges; i++)
                        if (!strcmp(r.bridges[i].host, bridge.host) && r.bridges[i].port == bridge.port)
                            pick = (i + 1) % r.nbridges;
                    use_bridge(&r.bridges[pick]);
                }
            }
            break;
        case JOB_LIST:
            if (r.ok) {
                take_list(&r);
                list_failures = 0;
            }
            break;
        case JOB_THUMB:
            if (r.ok && r.job.index < total && !strcmp(items[r.job.index].id, r.job.id))
                store_thumb(r.job.index, &r.img[0]);
            break;
        case JOB_EYES:
            if (r.ok && r.job.index < total && !strcmp(items[r.job.index].id, r.job.id))
                store_eyes(r.job.index, r.img);
            break;
        default:
            break;
        }
        if (r.ok && r.job.kind != JOB_FIND) problem[0] = 0;
        if (!r.ok && r.job.kind != JOB_FIND && state == S_READY) {
            snprintf(problem, sizeof(problem), "Can't reach %s. Trying again\xE2\x80\xA6", bridge.name);
            retry_at = now_ms() + 1000;
            // A picture that fails may have been removed from the bridge.
            if (r.job.kind != JOB_LIST) check_at = 0;
            else check_at = now_ms() + 2000;
            // A saved bridge that never answers has probably moved: look for it.
            if (r.job.kind == JOB_LIST && total < 0 && ++list_failures >= 2) start_search();
        }
        loader_free_result(&r);
    }
}

static void ask_for_what_is_needed(void) {
    Job jobs[32];
    int n = 0;
#define WANT(k, i)                                                              \
    do {                                                                        \
        Job j = {.kind = (k), .index = (i)};                                    \
        if ((k) == JOB_THUMB || (k) == JOB_EYES) memcpy(j.id, items[i].id, 16); \
        if (n < 32 && !loader_is_busy_with(&j)) jobs[n++] = j;                  \
    } while (0)

    if (state == S_FINDING) {
        if (!find_asked) {
            WANT(JOB_FIND, 0);
            find_asked = true;
        }
    } else if (state == S_READY && now_ms() >= retry_at) {
        if (total < 0) {
            WANT(JOB_LIST, 0);
        } else if (total == 0) {
            if (now_ms() >= check_at) WANT(JOB_LIST, 0);
        } else {
            // A due check goes first: with the library changed, the rest may be gone.
            if (now_ms() >= check_at && touch_kind == T_NONE) WANT(JOB_LIST, 0);
            if (!have_item(cur)) WANT(JOB_LIST, cur / LIST_PAGE * LIST_PAGE);
            if (have_item(cur) && !eyes_of(cur)) WANT(JOB_EYES, cur);
            if (grid_open) {
                int start = grid_sel / GRID_PER * GRID_PER;
                for (int i = start; i < start + GRID_PER && i < total; i++) {
                    if (!have_item(i)) WANT(JOB_LIST, i / LIST_PAGE * LIST_PAGE);
                    else if (!thumb_of(i)) WANT(JOB_THUMB, i);
                }
            }
            for (int d = 0; d <= 2; d++)
                for (int s = -1; s <= 1; s += 2) {
                    int i = cur + d * s;
                    if (i < 0 || i >= total || (d == 0 && s > 0)) continue;
                    if (!have_item(i)) WANT(JOB_LIST, i / LIST_PAGE * LIST_PAGE);
                    else if (!thumb_of(i)) WANT(JOB_THUMB, i);
                }
            for (int s = 1; s >= -1; s -= 2)
                if (have_item(cur + s) && !eyes_of(cur + s)) WANT(JOB_EYES, cur + s);
        }
    }
#undef WANT
    // The same page can be asked for more than once above; the worker just skips repeats.
    loader_want(jobs, n);
}

// ---- drawing helpers ---------------------------------------------------------

// citro2d sizes every font as if it were the 30-pixel system font; this scale draws
// ours at the pixel size they were built at (tools/make_assets.py), so they stay sharp.
static float native(C2D_Font font) {
    return font ? C2D_FontGetInfo(font)->tglp->cellHeight / 30.0f : 0.5f;
}

static void text(C2D_Font font, const char *s, float x, float ymid, u32 color, u32 align) {
    C2D_Text t;
    C2D_TextFontParse(&t, font, textbuf, s);
    C2D_TextOptimize(&t);
    float k = native(font), w, h;
    C2D_TextGetDimensions(&t, k, k, &w, &h);
    C2D_DrawText(&t, C2D_WithColor | align, x, roundf(ymid - h / 2), 0.5f, k, k, color);
}

static float text_width(C2D_Font font, const char *s) {
    C2D_Text t;
    C2D_TextFontParse(&t, font, textbuf, s);
    float k = native(font), w, h;
    C2D_TextGetDimensions(&t, k, k, &w, &h);
    return w;
}

// Copy s into out, shortened with an ellipsis so it fits in max_w pixels.
static void fit(char *out, size_t outlen, C2D_Font font, const char *s, float max_w) {
    snprintf(out, outlen, "%s", s);
    if (text_width(font, out) <= max_w) return;
    size_t n = strlen(out);
    while (n > 0) {
        do n--; while (n > 0 && (out[n] & 0xC0) == 0x80);  // keep UTF-8 characters whole
        snprintf(out + n, outlen - n, "\xE2\x80\xA6");
        if (text_width(font, out) <= max_w) return;
    }
}

static void rect(float x, float y, float w, float h, u32 c) {
    C2D_DrawRectSolid(x, y, 0.5f, w, h, c);
}

static void rrect(float x, float y, float w, float h, float r, u32 c) {
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    rect(x + r, y, w - 2 * r, h, c);
    rect(x, y + r, r, h - 2 * r, c);
    rect(x + w - r, y + r, r, h - 2 * r, c);
    C2D_DrawCircleSolid(x + r, y + r, 0.5f, r, c);
    C2D_DrawCircleSolid(x + w - r, y + r, 0.5f, r, c);
    C2D_DrawCircleSolid(x + r, y + h - r, 0.5f, r, c);
    C2D_DrawCircleSolid(x + w - r, y + h - r, 0.5f, r, c);
}

// Cover the four corners of a w x h box with the colour behind it, rounding it off.
static void round_corners(float x, float y, float w, float h, float r, u32 behind) {
    C2D_ImageTint tint;
    C2D_PlainImageTint(&tint, behind, 1.0f);
    Tex3DS_SubTexture sub;
    float s = r / CORNER;
    C2D_DrawImageAt(pic_part(&corners, &sub, 0, 0, CORNER, CORNER), x, y, 0.5f, &tint, s, s);
    C2D_DrawImageAt(pic_part(&corners, &sub, CORNER, 0, CORNER, CORNER), x + w - r, y, 0.5f, &tint, s, s);
    C2D_DrawImageAt(pic_part(&corners, &sub, 0, CORNER, CORNER, CORNER), x, y + h - r, 0.5f, &tint, s, s);
    C2D_DrawImageAt(pic_part(&corners, &sub, CORNER, CORNER, CORNER, CORNER), x + w - r, y + h - r, 0.5f,
                    &tint, s, s);
}

// A photo thumbnail scaled into a rounded box, or a blank panel while it loads.
static void card(int index, float x, float y, float w, float h, float r, float alpha, u32 behind) {
    Pic *p = thumb_of(index);
    if (p) {
        C2D_ImageTint tint;
        C2D_AlphaImageTint(&tint, alpha);
        C2D_DrawImageAt(pic_image(p), x, y, 0.5f, &tint, w / p->sub.width, h / p->sub.height);
    } else {
        rect(x, y, w, h, C_PANEL);
    }
    round_corners(x, y, w, h, r, behind);
}

static const char *kind_label(const char *kind) {
    if (!strcmp(kind, "spatial")) return "Spatial photo";
    if (!strcmp(kind, "mpo")) return "3D camera";
    if (!strcmp(kind, "sbs")) return "Side by side";
    return "3D photo";
}

// ---- screens -----------------------------------------------------------------

static void draw_eyes(int e) {
    float a = fade >= FADE_FRAMES ? 1.0f : fade / (float)FADE_FRAMES;
    int list[2] = {fading, shown};
    for (int k = 0; k < 2; k++) {
        EyeSlot *s = list[k] >= 0 ? eyes_of(list[k]) : NULL;
        if (!s) continue;
        const Pic *p = &s->pic[e ^ swapped];
        // Each eye moves half the shift apart (positive = further into the screen).
        float dx = (e == 0 ? -shift : shift) / 2.0f;
        C2D_ImageTint tint;
        C2D_AlphaImageTint(&tint, k == 0 ? 1.0f : a);
        C2D_DrawImageAt(pic_image(p), (400 - p->sub.width) / 2.0f + dx, (240 - p->sub.height) / 2.0f, 0.5f,
                        &tint, 1, 1);
    }
}

static void spinner(float x, float y) {
    for (int k = 0; k < 8; k++) {
        float a = k / 8.0f * 2 * M_PI;
        int v = 60 + 195 * ((k + frame / 5) % 8) / 7;
        C2D_DrawCircleSolid(x + cosf(a) * 14, y + sinf(a) * 14, 0.5f, 2.5f, C2D_Color32(v, v, v, 255));
    }
}

// Over the previous photo, while the chosen one is still on its way.
static void draw_waiting(void) {
    rect(0, 0, 400, 240, C2D_Color32(0, 0, 0, 170));
    spinner(200, 104);
    char line[96];
    fit(line, sizeof(line), f_name, items[cur].name, 340);
    text(f_name, line, 200, 140, C_TEXT, C2D_AlignCenter);
    text(f_small, problem[0] ? problem : "Loading\xE2\x80\xA6", 200, 158, problem[0] ? C_ERROR : C_DIM, C2D_AlignCenter);
}

static void draw_brand(void) {
    C2D_DrawImageAt(pic_image(&rings), 172, 58, 0.5f, NULL, 1, 1);
    text(f_hero, "Stereoscope", 200, 136, C_TEXT, C2D_AlignCenter);
    char line[96];
    if (state == S_FINDING) snprintf(line, sizeof(line), "Getting ready\xE2\x80\xA6");
    else if (state == S_NOBRIDGE) snprintf(line, sizeof(line), "No photo bridge yet");
    else if (total == 0) snprintf(line, sizeof(line), "No 3D photos on %s yet", bridge.name);
    else snprintf(line, sizeof(line), "Loading\xE2\x80\xA6");
    char fitted[96];
    fit(fitted, sizeof(fitted), f_body, line, 360);
    text(f_body, fitted, 200, 162, C_DIM, C2D_AlignCenter);
}

static void draw_top(int e) {
    if (state == S_READY && shown >= 0) {
        draw_eyes(e);
        // A quick load just cross-fades; only a slow one needs explaining.
        if (waiting > 20 && have_item(cur)) draw_waiting();
    } else {
        draw_brand();
    }
}

static void draw_header(void) {
    u32 dot = problem[0] ? C_ERROR : total < 0 ? C_ACCENT : C_GOOD;
    C2D_DrawCircleSolid(14.5f, 13.5f, 0.5f, 2.5f, dot);
    char name[64];
    fit(name, sizeof(name), f_small, bridge.name, 240);
    text(f_small, name, 23, 14, C_DIM, 0);
    for (int gx = 0; gx < 2; gx++)  // grid button
        for (int gy = 0; gy < 2; gy++) rrect(292 + gx * 8, 8 + gy * 8, 6, 6, 1, C_DIM);
}

static void draw_strip(void) {
    // Far cards first, so the current one is drawn on top.
    for (int pass = 0; pass < 2; pass++)
        for (int i = cur - 2; i <= cur + 2; i++) {
            if (i < 0 || i >= total) continue;
            float p = (i - cur) + slide, t = fminf(fabsf(p), 1.0f);
            if (fabsf(p) > 1.8f || (pass == 0) != (fabsf(p) >= 0.5f)) continue;
            float w = lerp(CARD_W, SIDE_W, t), h = lerp(CARD_H, SIDE_H, t);
            float x = 160 + p * STRIP_STEP - w / 2, y = STRIP_Y - h / 2;
            card(i, x, y, w, h, lerp(9, 7, t), lerp(1.0f, SIDE_ALPHA, t), C_BG);
        }
    if (!have_item(cur)) return;
    char name[96];
    fit(name, sizeof(name), f_name, items[cur].name, 300);
    text(f_name, name, 160, 170, C_TEXT, C2D_AlignCenter);
    char meta[96];
    if (problem[0]) {
        fit(meta, sizeof(meta), f_small, problem, 300);
        text(f_small, meta, 160, 187, C_ERROR, C2D_AlignCenter);
    } else {
        snprintf(meta, sizeof(meta), "%s  \xC2\xB7  %d of %d", kind_label(items[cur].kind), cur + 1, total);
        text(f_small, meta, 160, 187, C_DIM, C2D_AlignCenter);
    }
}

static void draw_depth(void) {
    bool active = depth_show > 0 || touch_kind == T_SLIDER;
    rect(0, 204, 320, 1, C_LINE);
    text(f_small, "Depth", 14, SLIDER_Y, active ? C_TEXT : C_DIM, 0);
    int mid = (SLIDER_X0 + SLIDER_X1) / 2, kx = mid + shift * 2;
    u32 col = active ? C_ACCENT : C_TEXT;
    rrect(SLIDER_X0, SLIDER_Y - 2, SLIDER_X1 - SLIDER_X0, 4, 2, C_LINE);
    rect(mid, SLIDER_Y - 5, 1, 10, C_DIM);
    if (shift) rrect(kx < mid ? kx : mid, SLIDER_Y - 2, abs(kx - mid), 4, 2, col);
    C2D_DrawCircleSolid(kx, SLIDER_Y, 0.5f, 6, col);
    if (active) {
        char v[8];
        snprintf(v, sizeof(v), "%+d", shift);
        float tw = text_width(f_label, v);
        rrect(kx - tw / 2 - 6, SLIDER_Y - 24, tw + 12, 14, 7, C_ACCENT);
        text(f_label, v, kx, SLIDER_Y - 17, C_BG, C2D_AlignCenter);
    }
    rrect(252, 211, 54, 22, 11, swapped ? C_ACCENT : C_PANEL);
    text(f_small, "Swap", 279, 222, swapped ? C_BG : C_DIM, C2D_AlignCenter);
}

static void draw_grid(void) {
    text(f_title, "All photos", 14, 14, C_TEXT, 0);
    char count[16];
    snprintf(count, sizeof(count), "%d", total);
    text(f_small, count, 306, 14, C_DIM, C2D_AlignRight);
    int start = grid_sel / GRID_PER * GRID_PER;
    int x0 = (320 - (GRID_COLS * GRID_W + (GRID_COLS - 1) * GRID_GAP)) / 2;
    for (int n = 0; n < GRID_PER && start + n < total; n++) {
        int x = x0 + n % GRID_COLS * (GRID_W + GRID_GAP), y = GRID_Y + n / GRID_COLS * GRID_ROW;
        bool sel = start + n == grid_sel;
        if (sel) {
            rrect(x - 3, y - 3, GRID_W + 6, GRID_H + 6, 9, C_ACCENT);
        }
        card(start + n, x, y, GRID_W, GRID_H, 6, sel ? 1.0f : 0.85f, sel ? C_ACCENT : C_BG);
    }
    int pages = (total + GRID_PER - 1) / GRID_PER;
    char foot[64];
    if (pages > 1) snprintf(foot, sizeof(foot), "Page %d of %d  \xC2\xB7  B to go back", start / GRID_PER + 1, pages);
    else snprintf(foot, sizeof(foot), "Tap a photo  \xC2\xB7  B to go back");
    text(f_small, foot, 160, 228, C_DIM, C2D_AlignCenter);
}

static void draw_finding(void) {
    spinner(160, 98);
    text(f_title, "Looking for your photo bridge", 160, 136, C_TEXT, C2D_AlignCenter);
    text(f_small, "on this Wi-Fi network\xE2\x80\xA6", 160, 154, C_DIM, C2D_AlignCenter);
}

static void draw_nobridge(void) {
    text(f_name, "No bridge found", 160, 84, C_TEXT, C2D_AlignCenter);
    text(f_small, "Is the bridge running, and is this 3DS", 160, 106, C_DIM, C2D_AlignCenter);
    text(f_small, "on the same Wi-Fi as it?", 160, 121, C_DIM, C2D_AlignCenter);
    rrect(40, 150, 116, 28, 14, C_ACCENT);
    text(f_label, "Search again", 98, 164, C_BG, C2D_AlignCenter);
    rrect(164, 150, 116, 28, 14, C_PANEL);
    text(f_body, "Type address", 222, 164, C_TEXT, C2D_AlignCenter);
    text(f_small, "A  search again    Y  type address", 160, 222, C_DIM, C2D_AlignCenter);
}

static void draw_empty(void) {
    text(f_name, "No 3D photos yet", 160, 92, C_TEXT, C2D_AlignCenter);
    text(f_small, "Add spatial, MPO or side-by-side photos", 160, 116, C_DIM, C2D_AlignCenter);
    text(f_small, "to the bridge's photo folder.", 160, 131, C_DIM, C2D_AlignCenter);
}

static void draw_bottom(void) {
    if (state == S_FINDING) return draw_finding();
    if (state == S_NOBRIDGE) return draw_nobridge();
    if (grid_open) return draw_grid();
    draw_header();
    if (total == 0) return draw_empty();
    if (total < 0) {
        text(f_small, problem[0] ? problem : "Connecting\xE2\x80\xA6", 160, 100, problem[0] ? C_ERROR : C_DIM,
             C2D_AlignCenter);
        return;
    }
    draw_strip();
    draw_depth();
}

// ---- input -------------------------------------------------------------------

static void go(int d) {
    int next = clampi(cur + d, 0, total - 1);
    slide += next - cur;
    cur = next;
}

static void ask_address(void) {
    SwkbdState kb;
    char buf[80];
    swkbdInit(&kb, SWKBD_TYPE_NORMAL, 2, sizeof(buf) - 1);
    swkbdSetHintText(&kb, "Bridge address, e.g. 192.168.1.20:8340");
    swkbdSetValidation(&kb, SWKBD_NOTEMPTY_NOTBLANK, 0, 0);
    if (swkbdInputText(&kb, buf, sizeof(buf)) == SWKBD_BUTTON_CONFIRM && parse_address(buf, &typed))
        have_typed = true;
}

static bool in(int x, int y, int x0, int y0, int w, int h) {
    return x >= x0 && x < x0 + w && y >= y0 && y < y0 + h;
}

static void input(void) {
    u32 down = hidKeysDown(), held = hidKeysHeld(), up = hidKeysUp();
    touchPosition t;
    hidTouchRead(&t);

    if (state == S_NOBRIDGE) {
        if ((down & KEY_A) || ((down & KEY_TOUCH) && in(t.px, t.py, 40, 150, 116, 28))) start_search();
        if ((down & KEY_Y) || ((down & KEY_TOUCH) && in(t.px, t.py, 164, 150, 116, 28))) ask_address();
        return;
    }
    if (state != S_READY) return;
    if (down & KEY_SELECT) return start_search();
    if (total <= 0) return;

    if (grid_open) {
        int start = grid_sel / GRID_PER * GRID_PER;
        if (down & KEY_DRIGHT) grid_sel++;
        if (down & KEY_DLEFT) grid_sel--;
        if (down & KEY_DDOWN) grid_sel += GRID_COLS;
        if (down & KEY_DUP) grid_sel -= GRID_COLS;
        if (down & KEY_R) grid_sel += GRID_PER;
        if (down & KEY_L) grid_sel -= GRID_PER;
        grid_sel = clampi(grid_sel, 0, total - 1);
        int x0 = (320 - (GRID_COLS * GRID_W + (GRID_COLS - 1) * GRID_GAP)) / 2;
        if (down & KEY_TOUCH) {
            int c = (t.px - x0) / (GRID_W + GRID_GAP), r = (t.py - GRID_Y) / GRID_ROW;
            int i = start + r * GRID_COLS + c;
            if (t.px >= x0 && t.py >= GRID_Y && c < GRID_COLS && r < GRID_ROWS && i < total) {
                grid_sel = i;
                down |= KEY_A;
            }
        }
        if (down & KEY_A) {
            cur = grid_sel;
            slide = 0;
            grid_open = false;
        }
        if (down & KEY_B) grid_open = false;
        return;
    }

    if (down & (KEY_R | KEY_DRIGHT)) go(1);
    if (down & (KEY_L | KEY_DLEFT)) go(-1);
    if (down & KEY_DDOWN) {
        grid_open = true;
        grid_sel = cur;
    }
    if (down & KEY_X) swapped = !swapped;
    if (down & KEY_Y) {
        shift = 0;
        depth_show = 45;
    }

    // Circle Pad left/right: depth.
    circlePosition cp;
    hidCircleRead(&cp);
    if (abs(cp.dx) > 60 && frame % 2 == 0) {
        shift = clampi(shift + (cp.dx > 0 ? 1 : -1), -MAX_SHIFT, MAX_SHIFT);
        depth_show = 45;
    }
    if (depth_show > 0) depth_show--;

    // Touch: swipe the filmstrip, drag the slider, or tap a button.
    if (down & KEY_TOUCH) {
        touch_x0 = touch_x = t.px;
        touch_y0 = touch_y = t.py;
        if (in(t.px, t.py, 284, 0, 36, 28)) {
            grid_open = true;
            grid_sel = cur;
            touch_kind = T_OTHER;
        } else if (in(t.px, t.py, 252, 206, 68, 34)) {
            swapped = !swapped;
            touch_kind = T_OTHER;
        } else if (t.py >= 206) {
            touch_kind = T_SLIDER;
        } else if (t.py >= 28 && t.py < 156) {
            touch_kind = T_STRIP;
            slide_at_touch = slide;
        } else {
            touch_kind = T_OTHER;
        }
    }
    if ((held & KEY_TOUCH) && !(down & KEY_TOUCH)) {
        touch_x = t.px;
        touch_y = t.py;
    }
    if (touch_kind == T_SLIDER && (held & KEY_TOUCH)) {
        int mid = (SLIDER_X0 + SLIDER_X1) / 2;
        shift = clampi((touch_x - mid) / 2, -MAX_SHIFT, MAX_SHIFT);
        depth_show = 45;
    }
    if (touch_kind == T_STRIP && (held & KEY_TOUCH)) {
        float s = slide_at_touch + (touch_x - touch_x0) / (float)STRIP_STEP;
        // Resist past either end of the library.
        if ((cur == 0 && s > 0) || (cur == total - 1 && s < 0)) s *= 0.3f;
        slide = s;
    }
    if (up & KEY_TOUCH) {
        if (touch_kind == T_STRIP) {
            int dx = touch_x - touch_x0;
            if (dx < -36) go(1);
            else if (dx > 36) go(-1);
            else if (abs(dx) < 6 && touch_x0 < 84) go(-1);
            else if (abs(dx) < 6 && touch_x0 > 236) go(1);
        }
        touch_kind = T_NONE;
    }
}

// ---- main --------------------------------------------------------------------

static void animate(void) {
    frame++;
    if (touch_kind != T_STRIP) {
        slide *= 0.72f;
        if (fabsf(slide) < 0.002f) slide = 0;
    }
    if (state == S_READY && shown != cur && eyes_of(cur)) {
        fading = shown;
        shown = cur;
        fade = 0;
    }
    waiting = state == S_READY && shown >= 0 && shown != cur ? waiting + 1 : 0;
    if (fade < FADE_FRAMES && ++fade >= FADE_FRAMES) fading = -1;
}

static void render(void) {
    C2D_TextBufClear(textbuf);
    C2D_TargetClear(top_left, C_BLACK);
    C2D_SceneBegin(top_left);
    draw_top(0);
    C2D_TargetClear(top_right, C_BLACK);
    C2D_SceneBegin(top_right);
    draw_top(1);
    C2D_TargetClear(bottom, C_BG);
    C2D_SceneBegin(bottom);
    draw_bottom();
}

int main(void) {
    gfxInitDefault();
    gfxSet3D(true);
    romfsInit();
    C3D_Init(C3D_DEFAULT_CMDBUF_SIZE);
    C2D_Init(C2D_DEFAULT_MAX_OBJECTS);
    C2D_Prepare();
    top_left = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
    top_right = C2D_CreateScreenTarget(GFX_TOP, GFX_RIGHT);
    bottom = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
    textbuf = C2D_TextBufNew(4096);
    f_small = C2D_FontLoad("romfs:/fonts/small.bcfnt");
    f_body = C2D_FontLoad("romfs:/fonts/body.bcfnt");
    f_label = C2D_FontLoad("romfs:/fonts/label.bcfnt");
    f_title = C2D_FontLoad("romfs:/fonts/title.bcfnt");
    f_name = C2D_FontLoad("romfs:/fonts/name.bcfnt");
    f_hero = C2D_FontLoad("romfs:/fonts/hero.bcfnt");
    pic_load_rgba(&rings, "romfs:/rings.rgba");
    pic_load_rgba(&corners, "romfs:/corners.rgba");
    for (int i = 0; i < NTHUMBS; i++) thumbs[i].index = -1;
    for (int i = 0; i < NEYES; i++) eyes[i].index = -1;

    net_init();
    loader_start();
    if (load_config()) {
        typed = bridge;
        have_typed = true;
    } else {
        start_search();
    }

    while (aptMainLoop()) {
        hidScanInput();
        if (hidKeysDown() & KEY_START) break;
        input();
        animate();
        C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
        // The last frame is finished, so textures can be created and freed safely here.
        handle_results();
        ask_for_what_is_needed();
        render();
        C3D_FrameEnd(0);
    }

    loader_stop();
    net_exit();
    C3D_FrameSync();
    forget_library();
    pic_free(&rings);
    pic_free(&corners);
    C2D_FontFree(f_small);
    C2D_FontFree(f_body);
    C2D_FontFree(f_label);
    C2D_FontFree(f_title);
    C2D_FontFree(f_name);
    C2D_FontFree(f_hero);
    C2D_TextBufDelete(textbuf);
    C2D_Fini();
    C3D_Fini();
    romfsExit();
    gfxExit();
    return 0;
}
