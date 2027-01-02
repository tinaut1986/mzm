/* One file of a zip (stored or raw deflate), from a FILE* to another, a buffer at a time. Apart from
 * port_updater_console.c so that it can be tested on the PC (platform/pc/tests/inflate_test.c). */
#ifndef PORT_INFLATE_H
#define PORT_INFLATE_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <zlib.h>

/* `in` is at the entry's data. True if exactly `size` bytes came out of the `packed_size` ones. */
static bool Port_UnzipEntry(FILE* in, uint32_t packed_size, uint32_t size, bool deflated, FILE* out, uint8_t* in_buf,
                            uint8_t* out_buf, uint32_t buf_size) {
    z_stream zs;
    uint32_t left = packed_size, written = 0;
    bool ok = true;

    memset(&zs, 0, sizeof(zs));
    if (deflated && inflateInit2(&zs, -MAX_WBITS) != Z_OK) return false;
    while (ok && left > 0) {
        uint32_t chunk = left < buf_size ? left : buf_size;
        if (fread(in_buf, 1, chunk, in) != chunk) { ok = false; break; }
        left -= chunk;
        if (!deflated) {
            ok = fwrite(in_buf, 1, chunk, out) == chunk;
            written += chunk;
            continue;
        }
        zs.next_in = in_buf;
        zs.avail_in = (uInt)chunk;
        do {
            int zr;
            size_t got;
            zs.next_out = out_buf;
            zs.avail_out = (uInt)buf_size;
            zr = inflate(&zs, Z_NO_FLUSH);
            /* Z_BUF_ERROR is not an error: the last call used up the input and filled the output just to its end, so
             * there was nothing left to do in this one. */
            if (zr != Z_OK && zr != Z_STREAM_END && zr != Z_BUF_ERROR) { ok = false; break; }
            got = buf_size - zs.avail_out;
            if (fwrite(out_buf, 1, got, out) != got) { ok = false; break; }
            written += (uint32_t)got;
        } while (zs.avail_out == 0);
    }
    if (deflated) inflateEnd(&zs);
    return ok && written == size;
}

#endif
