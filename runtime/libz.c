/* zlib, run natively: only the stream's fields cross over. */
#include "host.h"
#include <stdlib.h>
#ifdef NO_ZLIB
const HostFn host_zlib[] = { { "", 0 } };
const unsigned host_zlib_count = 0;
#else
#include <zlib.h>
/* z_stream, 64-bit: next_in 0, avail_in 8, total_in 16, next_out 24, avail_out 32, total_out 40, msg 48, state 56, data_type 88, adler 96 */
static z_stream *stream(uint32_t a) { return a ? PTR(z_stream, ldu32(a + 56)) : 0; }
static void in(uint32_t a, z_stream *z) { z->next_in = PTR(Bytef, ldu32(a)); z->avail_in = ldu32(a + 8); z->next_out = PTR(Bytef, ldu32(a + 24)); z->avail_out = ldu32(a + 32); }
static void out(uint32_t a, const z_stream *z) {
    stu64(a, ADDR(z->next_in)); stu32(a + 8, z->avail_in); stu64(a + 16, z->total_in);
    stu64(a + 24, ADDR(z->next_out)); stu32(a + 32, z->avail_out); stu64(a + 40, z->total_out);
    stu64(a + 48, ADDR(z->msg)); stu32(a + 88, (uint32_t)z->data_type); stu64(a + 96, z->adler);
}
static z_stream *start(uint32_t a) { z_stream *z = calloc(1, sizeof *z); if (z) in(a, z); return z; }
static void started(Ctx *c, z_stream *z, int r) {
    if (r == Z_OK) { out(X(0), z); stu64(X(0) + 56, ADDR(z)); } else { stu64(X(0) + 48, ADDR(z->msg)); free(z); }
    RETI(r);
}
#define START z_stream *z = start(X(0)); if (!z) { RETI(Z_MEM_ERROR); return; }
I(inflateInit_) { START started(c, z, inflateInit(z)); }
I(inflateInit2_) { START started(c, z, inflateInit2(z, (int)X(1))); }
I(deflateInit2_) { START started(c, z, deflateInit2(z, (int)X(1), (int)X(2), (int)X(3), (int)X(4), (int)X(5))); }
#define RUN(name, call) I(name) { z_stream *z = stream(X(0)); if (!z) { RETI(Z_STREAM_ERROR); return; } in(X(0), z); int r = call; out(X(0), z); RETI(r); }
RUN(inflate, inflate(z, (int)X(1)))
RUN(deflate, deflate(z, (int)X(1)))
RUN(inflateReset, inflateReset(z))
RUN(inflateReset2, inflateReset2(z, (int)X(1)))
RUN(deflateReset, deflateReset(z))
#define END(name) I(name) { z_stream *z = stream(X(0)); if (!z) { RETI(Z_STREAM_ERROR); return; } int r = name(z); free(z); stu64(X(0) + 56, 0); RETI(r); }
END(inflateEnd) END(deflateEnd)
I(crc32) { RET((uint32_t)crc32((uLong)X(0), X(1) ? P(1) : Z_NULL, X(2))); }
I(adler32) { RET((uint32_t)adler32((uLong)X(0), X(1) ? P(1) : Z_NULL, X(2))); }
I(zlibVersion) { RETP(zlibVersion()); }
I(gzopen) { char p[768]; RETP(host_path(p, sizeof p, S(0)) ? gzopen(p, S(1)) : 0); }
I(gzread) { RETI(gzread(P(0), P(1), X(2))); }
I(gzclose) { RETI(X(0) ? gzclose(P(0)) : Z_STREAM_ERROR); }
const HostFn host_zlib[] = { F(inflateInit_), F(inflateInit2_), F(deflateInit2_), F(inflate), F(deflate), F(inflateReset), F(inflateReset2), F(deflateReset),
    F(inflateEnd), F(deflateEnd), F(crc32), F(adler32), F(zlibVersion), F(gzopen), F(gzread), F(gzclose) };
const unsigned host_zlib_count = sizeof host_zlib / sizeof *host_zlib;
#endif
