#pragma once
#include <stddef.h>

typedef struct {
    unsigned char *bgr;  // tightly packed B,G,R rows, top row first
    int w, h;
} Image;

// Decode a JPEG (at most 400x240) into im. Returns 0 on success; free with image_free().
int jpeg_decode(const unsigned char *data, size_t len, Image *im);
void image_free(Image *im);
