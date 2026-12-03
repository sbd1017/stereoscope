#pragma once
#include <citro2d.h>

#include "jpeg.h"

// A decoded image uploaded as a GPU texture, ready for citro2d. A Pic may be copied
// (the texture moves with it), so it holds no pointers to itself.
typedef struct {
    C3D_Tex tex;
    Tex3DS_SubTexture sub;
    bool ok;
} Pic;

// From a decoded JPEG (opaque).
int pic_load(Pic *p, const Image *im);
// From a raw RGBA file in romfs: width and height as little-endian u16, then pixels.
int pic_load_rgba(Pic *p, const char *path);
void pic_free(Pic *p);

static inline C2D_Image pic_image(const Pic *p) {
    return (C2D_Image){.tex = (C3D_Tex *)&p->tex, .subtex = &p->sub};
}

// Part of a Pic (x, y, w, h in its own pixels). sub must outlive the drawing call.
static inline C2D_Image pic_part(const Pic *p, Tex3DS_SubTexture *sub, int x, int y, int w, int h) {
    float tw = p->tex.width, th = p->tex.height;
    *sub = (Tex3DS_SubTexture){
        .width = w, .height = h,
        .left = x / tw, .top = 1.0f - y / th,
        .right = (x + w) / tw, .bottom = 1.0f - (y + h) / th,
    };
    return (C2D_Image){.tex = (C3D_Tex *)&p->tex, .subtex = sub};
}
