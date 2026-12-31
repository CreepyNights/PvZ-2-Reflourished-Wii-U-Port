/* OpenGL ES 2 that draws nothing, but answers as if all went well: enough for the game to run without a
 * picture. Also OpenSL ES that says there is no sound. */
#include "host.h"
static uint32_t next = 1;
static uint32_t name(void) { uint32_t v; do v = __atomic_load_n(&next, __ATOMIC_RELAXED); while (!guest_cas32(&next, v, v + 1)); return v; }
I(create) { RET(name()); }
I(generate) { for (uint32_t k = 0; k < X(0); k++) stu32(X(1) + 4 * k, name()); }
I(complete) { RET(0x8cd5); }
I(done) { stu32(X(2), X(1) == 0x8b81 || X(1) == 0x8b82); }       /* compiled, linked; no log, nothing active */
I(integer) {
    static const uint16_t known[][2] = { { 0x0d33, 8192 }, { 0x851c, 8192 }, { 0x84e8, 8192 }, { 0x8872, 16 }, { 0x8b4c, 16 }, { 0x8b4d, 16 }, { 0x8869, 16 }, { 0x8dfb, 256 }, { 0x8dfd, 64 }, { 0x8dfc, 8 } };
    uint32_t v = 0;                                              /* largest texture, cube map, renderbuffer; units; attributes; uniforms; varyings */
    for (unsigned k = 0; k < sizeof known / sizeof *known; k++) if (known[k][0] == X(0)) v = known[k][1];
    stu32(X(1), v);
}
I(string) { RETP(X(0) == 0x1f02 ? "OpenGL ES 2.0" : X(0) == 0x8b8c ? "OpenGL ES GLSL ES 1.00" : X(0) == 0x1f03 ? "" : "none"); }
I(no_sound) { RET(12); }                                         /* SL_RESULT_FEATURE_UNSUPPORTED */
I(zero) { RET(0); }
#define ZERO(n) { #n, i_zero }
const HostFn host_gl[] = {
    { "glCreateProgram", i_create }, { "glCreateShader", i_create }, { "glGenBuffers", i_generate }, { "glGenFramebuffers", i_generate },
    { "glGenRenderbuffers", i_generate }, { "glGenTextures", i_generate }, { "glCheckFramebufferStatus", i_complete }, { "glGetProgramiv", i_done }, { "glGetShaderiv", i_done },
    { "glGetAttribLocation", i_create }, { "glGetUniformLocation", i_create }, { "glGetIntegerv", i_integer }, { "glGetString", i_string }, { "slCreateEngine", i_no_sound },
    ZERO(glActiveTexture), ZERO(glAttachShader), ZERO(glBindAttribLocation), ZERO(glBindBuffer), ZERO(glBindFramebuffer), ZERO(glBindRenderbuffer),
    ZERO(glBindTexture), ZERO(glBlendColor), ZERO(glBlendEquation), ZERO(glBlendEquationSeparate), ZERO(glBlendFunc), ZERO(glBlendFuncSeparate),
    ZERO(glBufferData), ZERO(glBufferSubData), ZERO(glClear), ZERO(glClearColor), ZERO(glClearDepthf), ZERO(glClearStencil), ZERO(glColorMask),
    ZERO(glCompileShader), ZERO(glCompressedTexImage2D), ZERO(glCompressedTexSubImage2D), ZERO(glCopyTexImage2D), ZERO(glCopyTexSubImage2D),
    ZERO(glCullFace), ZERO(glDeleteBuffers), ZERO(glDeleteFramebuffers), ZERO(glDeleteProgram), ZERO(glDeleteRenderbuffers), ZERO(glDeleteShader),
    ZERO(glDeleteTextures), ZERO(glDepthFunc), ZERO(glDepthMask), ZERO(glDepthRangef), ZERO(glDetachShader), ZERO(glDisable),
    ZERO(glDisableVertexAttribArray), ZERO(glDrawArrays), ZERO(glDrawElements), ZERO(glEnable), ZERO(glEnableVertexAttribArray), ZERO(glFinish),
    ZERO(glFlush), ZERO(glFramebufferRenderbuffer), ZERO(glFramebufferTexture2D), ZERO(glFrontFace), ZERO(glGenerateMipmap), ZERO(glGetActiveAttrib),
    ZERO(glGetActiveUniform), ZERO(glGetAttachedShaders), ZERO(glGetBooleanv), ZERO(glGetBufferParameteriv), ZERO(glGetError), ZERO(glGetFloatv),
    ZERO(glGetFramebufferAttachmentParameteriv), ZERO(glGetProgramInfoLog), ZERO(glGetRenderbufferParameteriv), ZERO(glGetShaderInfoLog),
    ZERO(glGetShaderPrecisionFormat), ZERO(glGetShaderSource), ZERO(glGetTexParameterfv), ZERO(glGetTexParameteriv), ZERO(glGetUniformfv),
    ZERO(glGetUniformiv), ZERO(glGetVertexAttribfv), ZERO(glGetVertexAttribiv), ZERO(glGetVertexAttribPointerv), ZERO(glHint), ZERO(glIsBuffer),
    ZERO(glIsEnabled), ZERO(glIsFramebuffer), ZERO(glIsProgram), ZERO(glIsRenderbuffer), ZERO(glIsShader), ZERO(glIsTexture), ZERO(glLineWidth),
    ZERO(glLinkProgram), ZERO(glPixelStorei), ZERO(glPolygonOffset), ZERO(glReadPixels), ZERO(glReleaseShaderCompiler), ZERO(glRenderbufferStorage),
    ZERO(glSampleCoverage), ZERO(glScissor), ZERO(glShaderBinary), ZERO(glShaderSource), ZERO(glStencilFunc), ZERO(glStencilFuncSeparate),
    ZERO(glStencilMask), ZERO(glStencilMaskSeparate), ZERO(glStencilOp), ZERO(glStencilOpSeparate), ZERO(glTexImage2D), ZERO(glTexParameterf),
    ZERO(glTexParameterfv), ZERO(glTexParameteri), ZERO(glTexParameteriv), ZERO(glTexSubImage2D), ZERO(glUniform1f), ZERO(glUniform1fv),
    ZERO(glUniform1i), ZERO(glUniform1iv), ZERO(glUniform2f), ZERO(glUniform2fv), ZERO(glUniform2i), ZERO(glUniform2iv), ZERO(glUniform3f),
    ZERO(glUniform3fv), ZERO(glUniform3i), ZERO(glUniform3iv), ZERO(glUniform4f), ZERO(glUniform4fv), ZERO(glUniform4i), ZERO(glUniform4iv),
    ZERO(glUniformMatrix2fv), ZERO(glUniformMatrix3fv), ZERO(glUniformMatrix4fv), ZERO(glUseProgram), ZERO(glValidateProgram), ZERO(glVertexAttrib1f),
    ZERO(glVertexAttrib1fv), ZERO(glVertexAttrib2f), ZERO(glVertexAttrib2fv), ZERO(glVertexAttrib3f), ZERO(glVertexAttrib3fv), ZERO(glVertexAttrib4f),
    ZERO(glVertexAttrib4fv), ZERO(glVertexAttribPointer), ZERO(glViewport),
};
const unsigned host_gl_count = sizeof host_gl / sizeof *host_gl;
