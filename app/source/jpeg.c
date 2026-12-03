#include "jpeg.h"

#include <stdlib.h>
#include <turbojpeg.h>

int jpeg_decode(const unsigned char *data, size_t len, Image *im) {
    im->bgr = NULL;
    im->w = im->h = 0;
    tjhandle tj = tj3Init(TJINIT_DECOMPRESS);
    if (!tj) return -1;
    int rc = -1;
    if (tj3DecompressHeader(tj, data, len) == 0) {
        int w = tj3Get(tj, TJPARAM_JPEGWIDTH), h = tj3Get(tj, TJPARAM_JPEGHEIGHT);
        // The bridge never sends more than one screen's worth.
        if (w > 0 && h > 0 && w <= 400 && h <= 240) {
            im->bgr = malloc((size_t)w * h * 3);
            if (im->bgr && tj3Decompress8(tj, data, len, im->bgr, w * 3, TJPF_BGR) == 0) {
                im->w = w;
                im->h = h;
                rc = 0;
            }
        }
    }
    tj3Destroy(tj);
    if (rc) image_free(im);
    return rc;
}

void image_free(Image *im) {
    free(im->bgr);
    im->bgr = NULL;
    im->w = im->h = 0;
}
