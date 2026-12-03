#include "pic.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int pow2(int n) {
    int p = 8;  // smallest texture side the GPU takes
    while (p < n) p <<= 1;
    return p;
}

// Offset of pixel (x, y) in a 3DS texture: 8x8 tiles, Morton order inside each tile.
static inline u32 tiled(u32 x, u32 y, u32 tex_w) {
    return (((y >> 3) * (tex_w >> 3) + (x >> 3)) << 6) +
           ((x & 1) | ((y & 1) << 1) | ((x & 2) << 1) | ((y & 2) << 2) | ((x & 4) << 2) | ((y & 4) << 3));
}

static int init(Pic *p, int w, int h, GPU_TEXCOLOR fmt) {
    memset(p, 0, sizeof(*p));
    int tw = pow2(w), th = pow2(h);
    if (!C3D_TexInit(&p->tex, tw, th, fmt)) return -1;
    memset(p->tex.data, 0, p->tex.size);
    p->sub = (Tex3DS_SubTexture){
        .width = w, .height = h,
        .left = 0.0f, .top = 1.0f,
        .right = w / (float)tw, .bottom = 1.0f - h / (float)th,
    };
    return 0;
}

static void finish(Pic *p) {
    GSPGPU_FlushDataCache(p->tex.data, p->tex.size);
    C3D_TexSetFilter(&p->tex, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&p->tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    p->ok = true;
}

int pic_load(Pic *p, const Image *im) {
    if (init(p, im->w, im->h, GPU_RGB8)) return -1;
    u8 *dst = p->tex.data;
    // GPU_RGB8 stores bytes as B, G, R: the same order the JPEG decoder gives us.
    for (int y = 0; y < im->h; y++) {
        const u8 *src = im->bgr + y * im->w * 3;
        for (int x = 0; x < im->w; x++, src += 3) {
            u8 *d = dst + tiled(x, y, p->tex.width) * 3;
            d[0] = src[0]; d[1] = src[1]; d[2] = src[2];
        }
    }
    finish(p);
    return 0;
}

int pic_load_rgba(Pic *p, const char *path) {
    memset(p, 0, sizeof(*p));
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    u8 hdr[4];
    int rc = -1;
    if (fread(hdr, 1, 4, f) == 4) {
        int w = hdr[0] | hdr[1] << 8, h = hdr[2] | hdr[3] << 8;
        size_t n = (size_t)w * h * 4;
        u8 *px = malloc(n);
        if (px && fread(px, 1, n, f) == n && init(p, w, h, GPU_RGBA8) == 0) {
            u8 *dst = p->tex.data;
            // GPU_RGBA8 stores bytes as A, B, G, R.
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    const u8 *s = px + (y * w + x) * 4;
                    u8 *d = dst + tiled(x, y, p->tex.width) * 4;
                    d[0] = s[3]; d[1] = s[2]; d[2] = s[1]; d[3] = s[0];
                }
            finish(p);
            rc = 0;
        }
        free(px);
    }
    fclose(f);
    return rc;
}

void pic_free(Pic *p) {
    if (p->ok) C3D_TexDelete(&p->tex);
    memset(p, 0, sizeof(*p));
}
