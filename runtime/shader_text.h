/* The game's shaders are GLSL ES 1.00 for a phone. This rewrites a pair of them for CafeGLSL, which compiles each one on
 * its own: what goes from one to the other gets the same number in both, and the picture can be turned upside down. */
#ifndef SHADER_TEXT_H
#define SHADER_TEXT_H
#define SHADER_FLIP "xl_flip"                                        /* a vec4 of the vertex shader: 1, 1 or -1, 0, 0 */
/* out: two new texts, to be freed. 0: no memory. wrong: what could not be understood, or 0. */
int shader_texts(const char *vertex, const char *pixel, char *out[2], const char **wrong);
/* How the new texts call a variable of the game's; room for 100. */
const char *shader_name(const char *name, char *room);
#endif
