/* OpenGL ES 2 that draws nothing, but answers as if all went well: enough for the game to run without a
 * picture. It says once each different thing that the game asks for, which is what drawing will need. */
#include "gl_common.h"
static uint32_t next = 1;
static uint32_t name(void) { uint32_t v; do v = __atomic_load_n(&next, __ATOMIC_RELAXED); while (!guest_cas32(&next, v, v + 1)); return v; }
I(shader_source) { free(shader_source(c)); }
I(attribute) { SEE_ATTRIBUTE; }
I(uniform) { SEE_UNIFORM; RET(name()); }
I(image) SEE_IMAGE
I(packed_image) SEE_PACKED_IMAGE
I(piece) { SEE_PIECE; }
I(parameter) { SEE_PARAMETER; }
I(pointer) { SEE_POINTER; }
I(target) { SEE_TARGET; }
I(blend) { SEE_BLEND; }
I(enable) { SEE_ENABLE; }
I(depth) { SEE_DEPTH; }
I(cull) { SEE_CULL; }
I(front) { SEE_FRONT; }
I(store) { SEE_STORE; }
I(color_mask) { SEE_COLOR_MASK; }
I(viewport) { SEE_VIEWPORT; }
I(vectors) { SEE_VECTORS; }
I(matrices) { SEE_MATRICES; }
I(draw) SEE_DRAW
void gl_frame(uint32_t n) { frame_done(n); }
I(create) { RET(name()); }
I(generate) { for (uint32_t k = 0; k < X(0); k++) stu32(X(1) + 4 * k, name()); }
I(done) { stu32(X(2), X(1) == 0x8b81 || X(1) == 0x8b82); }       /* compiled, linked; no log, nothing active */
I(is) { RET(X(0) != 0); }                                        /* a name that exists: otherwise the game would load it again */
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
