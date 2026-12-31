/* OpenGL ES 2 that draws nothing, but answers as if all went well: enough for the game to run without a
 * picture. It says once each different thing that the game asks for, which is what drawing will need. */
#include "host.h"
#include <stdio.h>
#include <stdlib.h>
static uint32_t next = 1;
static uint32_t name(void) { uint32_t v; do v = __atomic_load_n(&next, __ATOMIC_RELAXED); while (!guest_cas32(&next, v, v + 1)); return v; }
static uint32_t seen[4096], told, draws, vertices, textures, texels;
static int fresh(uint32_t what, uint32_t a, uint32_t b, uint32_t d) {
    uint32_t v[4] = { what, a, b, d }, h = 2166136261u;
    for (int k = 0; k < 4; k++) h = (h ^ v[k]) * 0x9e3779b1u, h ^= h >> 15;
    for (uint32_t k = h |= 1;; k++) {
        if (seen[k & 4095] == h) return 0;
        if (!seen[k & 4095]) { if (told > 1500) return 0; seen[k & 4095] = h; told++; return 1; }
    }
}
static uint32_t sum(const char *s, uint32_t n) { uint32_t h = n; while (n--) h = h * 16777619u ^ (uint8_t)*s++; return h; }
#define ONCE(a, b, d, ...) if (fresh(__LINE__, a, b, d)) host_sayf("gl: " __VA_ARGS__)
#define U(n) ((unsigned)X(n))
I(shader_source) {
    for (uint32_t k = 0; k < X(1); k++) {
        const char *s = PTR(char, ldu32(X(2) + 8 * k));
        uint32_t n = X(3) ? ldu32(X(3) + 4 * k) : ~0u;
        if (n >> 31) n = (uint32_t)strlen(s);
        char *t = fresh(__LINE__, sum(s, n), 0, 0) ? malloc(n + 60) : 0;
        if (!t) continue;
        snprintf(t, 60, "gl: shader, part %u of %u:\n", (unsigned)k + 1, U(1));
        strncat(t, s, n);
        host_say(t);
        free(t);
    }
}
I(attribute) { ONCE(X(1), sum(S(2), (uint32_t)strlen(S(2))), 0, "attribute %u is %s", U(1), S(2)); }
I(uniform) { ONCE(sum(S(1), (uint32_t)strlen(S(1))), 0, 0, "uniform %s", S(1)); RET(name()); }
I(image) {
    ONCE(X(3) << 16 | X(4), X(6) << 16 | X(7), X(1), "texture %ux%u, format %x %x, type %x, level %u", U(3), U(4), U(2), U(6), U(7), U(1));
    textures++; texels += X(3) * X(4);
}
I(packed_image) { ONCE(X(3) << 16 | X(4), X(2), X(1), "texture %ux%u, compressed %x, level %u, %u bytes", U(3), U(4), U(2), U(1), U(6)); textures++; texels += X(3) * X(4); }
I(piece) { ONCE(X(4) << 16 | X(5), X(6), X(7), "a piece %ux%u of a texture, format %x, type %x", U(4), U(5), U(6), U(7)); }
I(parameter) { ONCE(X(1), X(2), 0, "texture parameter %x = %x", U(1), U(2)); }
I(pointer) { ONCE(X(0) << 8 | X(1), X(2) << 1 | (X(3) & 1), X(4), "attribute %u: %u of type %x, %s, every %u bytes", U(0), U(1), U(2), X(3) & 255 ? "normalized" : "as they are", U(4)); }
I(target) { ONCE(X(1), X(2), X(4), "draws on a texture, as %x", U(1)); }
I(blend) { ONCE(X(0), X(1), 0, "blend %x %x", U(0), U(1)); }
I(enable) { ONCE(X(0), 0, 0, "enable %x", U(0)); }
I(depth) { ONCE(X(0), 0, 0, "depth function %x", U(0)); }
I(cull) { ONCE(X(0), 0, 0, "cull %x", U(0)); }
I(front) { ONCE(X(0), 0, 0, "front %x", U(0)); }
I(store) { ONCE(X(0), X(1), 0, "pixel store %x = %u", U(0), U(1)); }
I(color_mask) { uint32_t v = (X(0) & 1) << 3 | (X(1) & 1) << 2 | (X(2) & 1) << 1 | (X(3) & 1); ONCE(v, 0, 0, "color mask %x", (unsigned)v); }
I(viewport) { ONCE(X(0) << 16 | X(1), X(2) << 16 | X(3), 0, "viewport %d %d %u %u", (int)X(0), (int)X(1), U(2), U(3)); }
I(vectors) { ONCE(X(1), 0, 0, "%u vectors at once", U(1)); }
I(matrices) { ONCE(X(1), X(2), 0, "%u matrices at once, transposed %u", U(1), U(2)); }
I(draw) {
    ONCE(X(0), 0, 0, "draws with mode %u", U(0));
    draws++; vertices += X(2);
}
void gl_frame(uint32_t n) {
    if (n == 1 || n == 10 || n == 100 || n == 1000 || !(n % 10000)) host_sayf("gl: frame %u: %u draws, %u vertices, %u textures of %u thousand pixels", (unsigned)n, (unsigned)draws, (unsigned)vertices, (unsigned)textures, (unsigned)(texels / 1000));
    draws = vertices = textures = texels = 0;
}
I(create) { RET(name()); }
I(generate) { for (uint32_t k = 0; k < X(0); k++) stu32(X(1) + 4 * k, name()); }
I(complete) { RET(0x8cd5); }
I(done) { stu32(X(2), X(1) == 0x8b81 || X(1) == 0x8b82); }       /* compiled, linked; no log, nothing active */
I(integer) {
    static const uint16_t known[][2] = { { 0x0d33, 8192 }, { 0x851c, 8192 }, { 0x84e8, 8192 }, { 0x8872, 16 }, { 0x8b4c, 16 }, { 0x8b4d, 16 }, { 0x8869, 16 }, { 0x8dfb, 256 }, { 0x8dfd, 64 }, { 0x8dfc, 8 } };
    uint32_t v = 0;                                              /* largest texture, cube map, renderbuffer; units; attributes; uniforms; varyings */
    for (unsigned k = 0; k < sizeof known / sizeof *known; k++) if (known[k][0] == X(0)) v = known[k][1];
    ONCE(X(0), 0, 0, "asks for number %x: %u", U(0), (unsigned)v);
    stu32(X(1), v);
}
I(string) {
    ONCE(X(0), 0, 0, "asks for text %x", U(0));
    RETP(X(0) == 0x1f02 ? "OpenGL ES 2.0" : X(0) == 0x8b8c ? "OpenGL ES GLSL ES 1.00" : X(0) == 0x1f03 ? "GL_OES_compressed_ETC1_RGB8_texture GL_OES_texture_npot" : "none");
}
I(is) { RET(X(0) != 0); }                                        /* a name that exists: otherwise the game would load it again */
I(zero) { RET(0); }
#define ZERO(n) { #n, i_zero }
const HostFn host_gl[] = {
    { "glCreateProgram", i_create }, { "glCreateShader", i_create }, { "glGenBuffers", i_generate }, { "glGenFramebuffers", i_generate },
    { "glGenRenderbuffers", i_generate }, { "glGenTextures", i_generate }, { "glCheckFramebufferStatus", i_complete }, { "glGetProgramiv", i_done }, { "glGetShaderiv", i_done },
    { "glGetAttribLocation", i_create }, { "glGetUniformLocation", i_uniform }, { "glGetIntegerv", i_integer }, { "glGetString", i_string },
    { "glShaderSource", i_shader_source }, { "glBindAttribLocation", i_attribute }, { "glTexImage2D", i_image }, { "glCompressedTexImage2D", i_packed_image }, { "glTexSubImage2D", i_piece },
    { "glTexParameteri", i_parameter }, { "glVertexAttribPointer", i_pointer }, { "glFramebufferTexture2D", i_target }, { "glBlendFunc", i_blend }, { "glEnable", i_enable }, { "glDepthFunc", i_depth },
    { "glCullFace", i_cull }, { "glFrontFace", i_front }, { "glPixelStorei", i_store }, { "glColorMask", i_color_mask }, { "glViewport", i_viewport }, { "glUniform4fv", i_vectors },
    { "glUniformMatrix4fv", i_matrices }, { "glDrawArrays", i_draw },
    { "glIsProgram", i_is }, { "glIsRenderbuffer", i_is }, { "glIsShader", i_is }, { "glIsTexture", i_is }, { "glIsBuffer", i_is }, { "glIsFramebuffer", i_is },
    ZERO(glActiveTexture), ZERO(glAttachShader), ZERO(glBindBuffer), ZERO(glBindFramebuffer), ZERO(glBindRenderbuffer),
    ZERO(glBindTexture), ZERO(glBlendColor), ZERO(glBlendEquation), ZERO(glBlendEquationSeparate), ZERO(glBlendFuncSeparate),
    ZERO(glBufferData), ZERO(glBufferSubData), ZERO(glClear), ZERO(glClearColor), ZERO(glClearDepthf), ZERO(glClearStencil),
    ZERO(glCompileShader), ZERO(glCompressedTexSubImage2D), ZERO(glCopyTexImage2D), ZERO(glCopyTexSubImage2D),
    ZERO(glDeleteBuffers), ZERO(glDeleteFramebuffers), ZERO(glDeleteProgram), ZERO(glDeleteRenderbuffers), ZERO(glDeleteShader),
    ZERO(glDeleteTextures), ZERO(glDepthMask), ZERO(glDepthRangef), ZERO(glDetachShader), ZERO(glDisable),
    ZERO(glDisableVertexAttribArray), ZERO(glDrawElements), ZERO(glEnableVertexAttribArray), ZERO(glFinish),
    ZERO(glFlush), ZERO(glFramebufferRenderbuffer), ZERO(glGenerateMipmap), ZERO(glGetActiveAttrib),
    ZERO(glGetActiveUniform), ZERO(glGetAttachedShaders), ZERO(glGetBooleanv), ZERO(glGetBufferParameteriv), ZERO(glGetError), ZERO(glGetFloatv),
    ZERO(glGetFramebufferAttachmentParameteriv), ZERO(glGetProgramInfoLog), ZERO(glGetRenderbufferParameteriv), ZERO(glGetShaderInfoLog),
    ZERO(glGetShaderPrecisionFormat), ZERO(glGetShaderSource), ZERO(glGetTexParameterfv), ZERO(glGetTexParameteriv), ZERO(glGetUniformfv),
    ZERO(glGetUniformiv), ZERO(glGetVertexAttribfv), ZERO(glGetVertexAttribiv), ZERO(glGetVertexAttribPointerv), ZERO(glHint),
    ZERO(glIsEnabled), ZERO(glLineWidth),
    ZERO(glLinkProgram), ZERO(glPolygonOffset), ZERO(glReadPixels), ZERO(glReleaseShaderCompiler), ZERO(glRenderbufferStorage),
    ZERO(glSampleCoverage), ZERO(glScissor), ZERO(glShaderBinary), ZERO(glStencilFunc), ZERO(glStencilFuncSeparate),
    ZERO(glStencilMask), ZERO(glStencilMaskSeparate), ZERO(glStencilOp), ZERO(glStencilOpSeparate), ZERO(glTexParameterf),
    ZERO(glTexParameterfv), ZERO(glTexParameteriv), ZERO(glUniform1f), ZERO(glUniform1fv),
    ZERO(glUniform1i), ZERO(glUniform1iv), ZERO(glUniform2f), ZERO(glUniform2fv), ZERO(glUniform2i), ZERO(glUniform2iv), ZERO(glUniform3f),
    ZERO(glUniform3fv), ZERO(glUniform3i), ZERO(glUniform3iv), ZERO(glUniform4f), ZERO(glUniform4i), ZERO(glUniform4iv),
    ZERO(glUniformMatrix2fv), ZERO(glUniformMatrix3fv), ZERO(glUseProgram), ZERO(glValidateProgram), ZERO(glVertexAttrib1f),
    ZERO(glVertexAttrib1fv), ZERO(glVertexAttrib2f), ZERO(glVertexAttrib2fv), ZERO(glVertexAttrib3f), ZERO(glVertexAttrib3fv), ZERO(glVertexAttrib4f),
    ZERO(glVertexAttrib4fv),
};
const unsigned host_gl_count = sizeof host_gl / sizeof *host_gl;
