/* Port_UnzipEntry (port_inflate.h) on files whose unpacked data fills the output buffer just as the input one runs out:
 * inflate() then answers Z_BUF_ERROR to the next call, and the updater took it for a broken VPK ("CANNOT UNPACK VPK").
 *
 * Run by `make -C platform/pc OS_TARGET=linux test-inflate`, or:
 *   cc -Iplatform/pc/source platform/pc/tests/inflate_test.c -lz && ./a.out */
#include <stdlib.h>

#include "port_inflate.h"

enum { kBuf = 64 * 1024 };
static uint8_t sIn[kBuf], sOut[kBuf];

/* How many times the entry hits the case: a call with no input left and nothing to give. */
static int CountFullEnds(const uint8_t* packed, uint32_t n) {
    static uint8_t out[kBuf];
    z_stream zs;
    int hits = 0;
    memset(&zs, 0, sizeof(zs));
    inflateInit2(&zs, -MAX_WBITS);
    for (uint32_t at = 0; at < n; at += kBuf) {
        zs.next_in = (Bytef*)packed + at;
        zs.avail_in = n - at < kBuf ? n - at : kBuf;
        do {
            zs.next_out = out;
            zs.avail_out = kBuf;
            if (inflate(&zs, Z_NO_FLUSH) == Z_BUF_ERROR) ++hits;
        } while (zs.avail_out == 0);
    }
    inflateEnd(&zs);
    return hits;
}

/* Raw deflate by hand: stored blocks, 5 bytes and the data of each. */
static uint32_t StoredBlocks(uint8_t* dst, const uint8_t* src, uint32_t size, uint32_t block) {
    uint32_t n = 0;
    for (uint32_t at = 0; at < size;) {
        const uint32_t len = size - at < block ? size - at : block;
        dst[n++] = at + len == size;
        dst[n++] = (uint8_t)len, dst[n++] = (uint8_t)(len >> 8);
        dst[n++] = (uint8_t)~len, dst[n++] = (uint8_t)(~len >> 8);
        memcpy(dst + n, src + at, len);
        n += len, at += len;
    }
    return n;
}

static bool RoundTrip(const uint8_t* packed, uint32_t n, const uint8_t* data, uint32_t size) {
    FILE *in = tmpfile(), *out = tmpfile();
    uint8_t* back = malloc(size + 1);
    bool ok;
    fwrite(packed, 1, n, in);
    rewind(in);
    ok = Port_UnzipEntry(in, n, size, true, out, sIn, sOut, kBuf);
    rewind(out);
    ok = ok && fread(back, 1, size + 1, out) == size && memcmp(back, data, size) == 0;
    free(back);
    fclose(in);
    fclose(out);
    return ok;
}

int main(void) {
    enum { kSize = 512 * 1024 };
    uint8_t *data = malloc(kSize), *packed = malloc(kSize * 2);
    uint32_t seed = 1;
    int cases = 0, failed = 0;
    for (uint32_t i = 0; i < kSize; ++i) {   /* compressible, but not by much */
        seed = seed * 1103515245u + 12345u;
        data[i] = (uint8_t)((seed >> 16) & (i & 4096 ? 0x0F : 0xFF));
    }
    /* Zeros first, so that the output gets ahead of the input by as much as it takes: some count of them makes both
     * buffers end together. A real VPK gets there by chance. */
    for (uint32_t zeros = 60000; zeros < 60000 + 6000 && cases < 3; ++zeros) {
        z_stream zs;
        uint32_t n;
        memset(data, 0, zeros);
        memset(&zs, 0, sizeof(zs));
        deflateInit2(&zs, 9, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
        zs.next_in = data, zs.avail_in = zeros, zs.next_out = packed, zs.avail_out = kSize * 2;
        deflate(&zs, Z_FULL_FLUSH);
        n = (uint32_t)zs.total_out;
        deflateEnd(&zs);
        n += StoredBlocks(packed + n, data + zeros, kSize - zeros, 1000);
        if (!CountFullEnds(packed, n)) continue;
        ++cases;
        if (!RoundTrip(packed, n, data, kSize)) {
            printf("FAIL: %u zeros, %u packed\n", zeros, n);
            ++failed;
        }
    }
    if (!cases) {
        printf("FAIL: no input with the case\n");
        return 1;
    }
    /* Damaged data is still refused. */
    {
        const uint32_t n = StoredBlocks(packed, data, kSize, 1000);
        packed[3] ^= 1;
        if (RoundTrip(packed, n, data, kSize)) printf("FAIL: damaged data accepted\n"), ++failed;
        packed[3] ^= 1;
        if (RoundTrip(packed, n - 1500, data, kSize)) printf("FAIL: cut data accepted\n"), ++failed;
    }
    free(data);
    free(packed);
    printf(failed ? "inflate_test: %d failed\n" : "inflate_test: OK (%d cases)\n", failed ? failed : cases);
    return failed != 0;
}
