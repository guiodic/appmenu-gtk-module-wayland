#pragma once

#include <gdk-pixbuf/gdk-pixbuf.h>

static void assert_pixel_channels(GdkPixbuf *image, guint offset,
                                  const guint8 *expected, guint count)
{
    int channels = gdk_pixbuf_get_n_channels(image);
    int stride = gdk_pixbuf_get_rowstride(image);
    const guint8 *pixels = gdk_pixbuf_read_pixels(image);
    g_assert_cmpuint(offset + count, <=, channels);
    for (int y = 0; y < gdk_pixbuf_get_height(image); y++) {
        const guint8 *row = pixels + y * stride;
        for (int x = 0; x < gdk_pixbuf_get_width(image); x++)
            g_assert_cmpmem(row + x * channels + offset, count, expected, count);
    }
}
