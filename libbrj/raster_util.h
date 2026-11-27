// Raster helpers: in-place page transforms on a packed, chunky page buffer.
#ifndef BRJ_RASTER_UTIL_H
#define BRJ_RASTER_UTIL_H

// Rotates a packed page (width*height pixels, bytes_per_pixel each, rows
// with no padding) by 180 degrees in place: pixel order is reversed.
void brj_rotate_page_180(unsigned char *page, unsigned width, unsigned height,
                         unsigned bytes_per_pixel);

#endif
