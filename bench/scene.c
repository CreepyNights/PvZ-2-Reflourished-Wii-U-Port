/* One picture of 1280x720 with a small test of OpenGL ES 2 in each of its 40 squares, using only the functions that the
 * game uses. bench/scene.py draws it on the computer; the rehearsal game (bench/game_guest.c), on the console. */
typedef unsigned u32;
typedef unsigned char u8;
typedef unsigned short u16;
extern u32 glCreateShader(u32), glCreateProgram(void), glGetError(void), glCheckFramebufferStatus(u32);
extern void glShaderSource(u32, int, const char *const *, const int *), glCompileShader(u32), glAttachShader(u32, u32), glBindAttribLocation(u32, u32, const char *), glLinkProgram(u32), glUseProgram(u32);
extern void glGetProgramiv(u32, u32, int *), glGetShaderiv(u32, u32, int *), glDeleteShader(u32), glDeleteProgram(u32), glUniform1i(int, int), glUniform4fv(int, int, const float *), glUniformMatrix4fv(int, int, u8, const float *);
extern int glGetUniformLocation(u32, const char *);
extern void glGenTextures(int, u32 *), glBindTexture(u32, u32), glActiveTexture(u32), glDeleteTextures(int, const u32 *), glTexParameteri(u32, u32, int), glPixelStorei(u32, int);
extern void glTexImage2D(u32, int, int, int, int, int, u32, u32, const void *), glTexSubImage2D(u32, int, int, int, int, int, u32, u32, const void *), glCompressedTexImage2D(u32, int, u32, int, int, int, int, const void *);
extern void glGenFramebuffers(int, u32 *), glBindFramebuffer(u32, u32), glFramebufferTexture2D(u32, u32, u32, u32, int), glDeleteFramebuffers(int, const u32 *);
extern void glViewport(int, int, int, int), glScissor(int, int, int, int), glEnable(u32), glDisable(u32), glClear(u32), glClearColor(float, float, float, float), glClearDepthf(float), glColorMask(u8, u8, u8, u8);
extern void glBlendFunc(u32, u32), glDepthFunc(u32), glDepthMask(u8), glDepthRangef(float, float), glCullFace(u32), glFrontFace(u32), glLineWidth(float);
extern void glVertexAttribPointer(u32, int, u32, u8, int, const void *), glEnableVertexAttribArray(u32), glDisableVertexAttribArray(u32), glDrawArrays(u32, int, int);
enum { TEX = 0x0de1, BLENDING = 0x0be2, TESTING = 0x0b71, CULLING = 0x0b44, CUTTING = 0x0c11, FLOATS = 0x1406, BYTES = 0x1401, SHORTS = 0x1402, WORDS = 0x1403, RGBA = 0x1908, RGB = 0x1907, FBO = 0x8d40,
       LINES = 1, LOOP, LINE, TRIANGLES, STRIP, FAN, NEAREST = 0x2600, LINEAR, REPEAT = 0x2901, CLAMP = 0x812f, MIRROR = 0x8370, SA = 0x302, ISA = 0x303 };

#define COMMON "#ifdef GL_ES\nprecision mediump float;\n#endif\n"
static const char texture_v[] = "uniform mat4 u_matrix; attribute vec4 a_position; attribute vec2 a_uv; varying vec2 v_uv; void main() { gl_Position = u_matrix * a_position; v_uv = a_uv; }",
    texture_p[] = COMMON "uniform sampler2D u_image; uniform vec4 u_color; varying vec2 v_uv; void main() { gl_FragColor = texture2D(u_image, v_uv) * u_color; }",
    color_v[] = "attribute vec4 a_position; attribute vec4 a_color; varying lowp vec4 v_color; void main() { gl_Position = a_position; v_color = a_color; }",
    color_p[] = COMMON "varying lowp vec4 v_color; void main() { gl_FragColor = v_color; }",
    two_v[] = "attribute vec4 a_position; attribute vec2 a_uv; varying vec2 v_uv; void main() { gl_Position = a_position; v_uv = a_uv; }",
    two_p[] = COMMON "varying vec2 v_uv; uniform sampler2D u_alpha, u_rgb; void main() { gl_FragColor = vec4(texture2D(u_rgb, v_uv).rgb, texture2D(u_alpha, v_uv).g); }",
    order_v[] = "attribute vec4 a_position; attribute vec2 a_uv; varying vec4 a_first; varying vec2 v_uv; varying vec3 z_last; varying float m_none;\n"
                "void main() { gl_Position = a_position; z_last = vec3(a_uv, 0.25); v_uv = a_uv.yx; a_first = vec4(1.0, a_uv.x, 0.0, 1.0); m_none = 3.0; }",
    order_p[] = COMMON "varying vec3 z_last; /* read before */ varying vec2 v_uv; // and v_uv is the second here\nvoid main() { gl_FragColor = vec4(z_last.xy, v_uv.x * z_last.z * 4.0, 1.0); }",
    list_v[] = "#define MANY 3\nuniform vec4 u_moves[MANY]; attribute vec4 a_position; attribute vec2 a_uv; varying vec2 v_two[2]; void main() { gl_Position = a_position + u_moves[int(a_uv.x + 0.5)]; v_two[0] = a_uv; v_two[1] = a_uv.yx; }",
    list_p[] = COMMON "uniform vec4 u_colors[4]; varying vec2 v_two[2]; void main() { gl_FragColor = u_colors[1] * v_two[0].x * 0.5 + u_colors[3] * (1.0 - v_two[1].y * 0.5) + u_colors[2] * v_two[1].x; }",
    flash_p[] = COMMON "struct Out { vec4 Color; }; struct In { vec4 Color; vec2 Texture0; }; uniform vec4 Params; uniform sampler2D Tex0; uniform sampler2D Tex1; varying vec2 v_uv; Out ps_main(in In i); "
        "Out ps_main(in In i) { vec4 color; Out o; color = (texture2D(Tex0, i.Texture0) * i.Color); color.w = texture2D(Tex1, i.Texture0).w; o.Color.w = color.w; o.Color.xyz = mix(color.xyz, Params.xyz, vec3(Params.w)); o.Color.xyz *= o.Color.w; return o; } "
        "void main() { Out r; In i; i.Color = vec4(1.0); i.Texture0 = vec2(v_uv); r = ps_main(i); gl_FragData[0] = vec4(r.Color); }",
    hole_p[] = COMMON "uniform sampler2D u_image; varying vec2 v_uv; void main() { vec4 sample = texture2D(u_image, v_uv); if (sample.a < 0.5) discard; gl_FragColor = vec4(sample.rgb, 1.0); }";
static struct { u32 texture, color, two, order, list, hole, flash; int matrix, tint, moves, colors, params; } p;
static u32 t_rgba, t_rgb, t_rgb1, t_565, t_4444, t_5551, t_alpha, t_light, t_light_alpha, t_etc, t_etc_odd, t_etc2, t_etc_alpha, t_changing, t_target, t_photo, fbo;
static const float same[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }, white[4] = { 1, 1, 1, 1 };
int scene_bad;                                                   /* what did not answer as it should */

static u32 program(const char *v, const char *f) {
    u32 r = glCreateProgram();
    for (int k = 0; k < 2; k++) {
        u32 s = glCreateShader(k ? 0x8b30 : 0x8b31);
        const char *text[2] = { k ? f : v, "\n" };
        int size[2] = { -1, 1 }, ok = 0;
        glShaderSource(s, 2, text, size); glCompileShader(s); glGetShaderiv(s, 0x8b81, &ok);
        if (!ok) scene_bad |= 1;
        glAttachShader(r, s); glDeleteShader(s);
    }
    glBindAttribLocation(r, 3, "a_position"); glBindAttribLocation(r, 1, "a_uv"); glBindAttribLocation(r, 2, "a_color");
    int ok = 0;
    glLinkProgram(r); glGetProgramiv(r, 0x8b82, &ok);
    if (!ok) scene_bad |= 2;
    return r;
}
static u32 texture(int filter, int wrap) {
    u32 t;
    glGenTextures(1, &t); glBindTexture(TEX, t);
    glTexParameteri(TEX, 0x2800, filter); glTexParameteri(TEX, 0x2801, filter); glTexParameteri(TEX, 0x2802, wrap); glTexParameteri(TEX, 0x2803, wrap);
    return t;
}
static u8 room[64 * 64 * 4 + 64];
static u32 noise(u32 x) { x *= 0x9e3779b1u; x ^= x >> 15; x *= 0x85ebca77u; return x ^ x >> 13; }
static void etc1(u8 *to, int across, int down) {                 /* blocks of every kind */
    for (int k = 0; k < across * down; k++, to += 8) {
        const u32 a = noise((u32)k), b = noise((u32)k + 1000);
        const int x = k % across * 31 / across, y = k / across * 31 / down;
        if (a & 1) { to[0] = (u8)(x << 3 | (a >> 8 & 7)); to[1] = (u8)(y << 3 | (a >> 11 & 3)); to[2] = (u8)((31 - x) << 3 | (a >> 14 & 1)); to[3] = (u8)((a >> 24 & 0x6c) | 2 | (a >> 1 & 1)); }
        else { to[0] = (u8)(x >> 1 << 4 | y >> 1); to[1] = (u8)(y >> 1 << 4 | x >> 1); to[2] = (u8)(a >> 8 & 0x33); to[3] = (u8)((a >> 24 & 0x6c) | (a >> 1 & 1)); }
        to[4] = (u8)b; to[5] = (u8)(b >> 8); to[6] = (u8)(b >> 16); to[7] = (u8)(b >> 24);
    }
}
static void etc2(u8 *to, int across, int down) {                 /* ETC2's smooth blocks, each with one transparency */
    for (int n = 0; n < across * down; n++, to += 16) {
        const int x = n % across, y = n / across, r = 8 * x, g = 16 * y, b = 60 - 4 * (x + y), h = r + 8, v = g + 16 > 127 ? 127 : g + 16, e = b > 4 ? b - 4 : 0;
        u8 *s = to + 8;
        for (int k = 0; k < 8; k++) to[k] = 0;
        to[0] = (u8)(255 - 24 * ((x ^ y) & 7)); to[1] = 1;
        s[4] = (u8)(g << 1 | e >> 5); s[5] = (u8)(e << 3 | r >> 3); s[6] = (u8)(r << 5 | v >> 2); s[7] = (u8)(v << 6 | e);
        s[3] = (u8)(b << 7 | ((h > 63 ? 63 : h) >> 1) << 2 | 2 | ((h > 63 ? 63 : h) & 1));
        for (int k = 0; k < 16; k++) {                           /* four bits say nothing, but the sums have to fit: two in range and the third out of it */
            const int c[3] = { k << 7 | r << 1 | g >> 6, k >> 1 << 7 | (g & 63) << 1 | b >> 5, k >> 2 << 6 | (k & 1) << 5 | (b & 0x18) | (k & 2) << 1 | (b >> 1 & 3) };
            int out = 0;
            for (int m = 0; m < 3; m++) { s[m] = (u8)c[m]; const int a = (s[m] >> 3) + ((s[m] & 7) ^ 4) - 4; if (a < 0 || a > 31) out |= 1 << m; }
            if (out == 4) break;
        }
    }
}
static u8 *rgba(int w, int h) {
    u8 *q = room;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++, q += 4) {
        q[0] = (u8)(x * 255 / (w - 1)); q[1] = (u8)(y * 255 / (h - 1)); q[2] = (x ^ y) & 1 ? 200 : 40; q[3] = (u8)((x + y) * 255 / (w + h - 2));
    }
    return room;
}
void scene_start(void) {
    p.texture = program(texture_v, texture_p); p.color = program(color_v, color_p); p.two = program(two_v, two_p); p.order = program(order_v, order_p); p.list = program(list_v, list_p); p.hole = program(two_v, hole_p); p.flash = program(two_v, flash_p);
    p.matrix = glGetUniformLocation(p.texture, "u_matrix"); p.tint = glGetUniformLocation(p.texture, "u_color"); p.moves = glGetUniformLocation(p.list, "u_moves"); p.colors = glGetUniformLocation(p.list, "u_colors[0]");
    if (p.matrix < 0 || p.tint < 0 || p.moves < 0 || p.colors < 0 || p.matrix == p.tint || glGetUniformLocation(p.texture, "u_nothing") != -1) scene_bad |= 4;
    glUseProgram(p.flash); glUniform1i(glGetUniformLocation(p.flash, "Tex0"), 0); glUniform1i(glGetUniformLocation(p.flash, "Tex1"), 1); p.params = glGetUniformLocation(p.flash, "Params");
    glUseProgram(p.two); glUniform1i(glGetUniformLocation(p.two, "u_rgb"), 1); glUniform1i(glGetUniformLocation(p.two, "u_alpha"), 2);
    u16 *w = (u16 *)room;
    t_rgba = texture(NEAREST, CLAMP); glTexImage2D(TEX, 0, RGBA, 16, 16, 0, RGBA, BYTES, rgba(16, 16));
    t_photo = texture(LINEAR, CLAMP); glTexImage2D(TEX, 0, RGBA, 64, 64, 0, RGBA, BYTES, rgba(64, 64));
    for (int k = 0; k < (int)sizeof room; k++) room[k] = 0;
    for (int y = 0; y < 7; y++) for (int x = 0; x < 5; x++) for (int c = 0; c < 3; c++) room[y * 16 + x * 3 + c] = c == 0 ? (u8)(x * 60) : c == 1 ? (u8)(y * 40) : x == y ? 255 : 0;
    t_rgb = texture(NEAREST, CLAMP); glTexImage2D(TEX, 0, RGB, 5, 7, 0, RGB, BYTES, room);
    for (int y = 0; y < 7; y++) for (int x = 0; x < 5; x++) for (int c = 0; c < 3; c++) room[y * 15 + x * 3 + c] = c == 0 ? (u8)(y * 40) : c == 1 ? (u8)(x * 60) : x + y == 4 ? 255 : 0;
    glPixelStorei(0x0cf5, 1); t_rgb1 = texture(NEAREST, CLAMP); glTexImage2D(TEX, 0, RGB, 5, 7, 0, RGB, BYTES, room);
    for (int y = 0; y < 9; y++) for (int x = 0; x < 11; x++) room[y * 11 + x] = (u8)((x * 23) ^ (y * 9));
    t_alpha = texture(NEAREST, CLAMP); glTexImage2D(TEX, 0, 0x1906, 11, 9, 0, 0x1906, BYTES, room);
    t_light = texture(NEAREST, CLAMP); glTexImage2D(TEX, 0, 0x1909, 11, 9, 0, 0x1909, BYTES, room);
    glPixelStorei(0x0cf5, 4);
    for (int k = 0; k < 20 * 13; k++) { room[2 * k] = (u8)(k % 20 * 12); room[2 * k + 1] = (u8)(k / 20 * 20); }
    t_light_alpha = texture(NEAREST, CLAMP); glTexImage2D(TEX, 0, 0x190a, 20, 13, 0, 0x190a, BYTES, room);
    for (int k = 0; k < 32 * 32; k++) w[k] = (u16)((k % 32) << 11 | (k / 32) << 6 | (31 - k % 32));
    t_565 = texture(NEAREST, CLAMP); glTexImage2D(TEX, 0, RGB, 32, 32, 0, RGB, 0x8363, w);
    for (int k = 0; k < 16 * 16; k++) w[k] = (u16)((k % 16) << 12 | (k / 16) << 8 | 3 << 4 | (15 - k % 16));
    t_4444 = texture(NEAREST, CLAMP); glTexImage2D(TEX, 0, RGBA, 16, 16, 0, RGBA, 0x8033, w);
    for (int k = 0; k < 32 * 32; k++) w[k] = (u16)((k % 32) << 11 | (k / 32) << 6 | 7 << 1 | ((k ^ k >> 5) >> 2 & 1));
    t_5551 = texture(NEAREST, CLAMP); glTexImage2D(TEX, 0, RGBA, 32, 32, 0, RGBA, 0x8034, w);
    etc1(room, 16, 16); t_etc = texture(NEAREST, CLAMP); glCompressedTexImage2D(TEX, 0, 0x8d64, 64, 64, 0, 16 * 16 * 8, room);
    etc1(room, 3, 2); t_etc_odd = texture(NEAREST, CLAMP); glCompressedTexImage2D(TEX, 0, 0x8d64, 10, 6, 0, 3 * 2 * 8, room);
    etc2(room, 8, 8); t_etc2 = texture(NEAREST, CLAMP); glCompressedTexImage2D(TEX, 0, 0x9278, 32, 32, 0, 8 * 8 * 16, room);
    for (int k = 0; k < 8 * 8; k++) for (int c = 0; c < 8; c++) room[8 * k + c] = c < 3 ? (u8)((k % 8 + k / 8) * 17) : c < 4 ? 0x24 : 0;
    t_etc_alpha = texture(LINEAR, CLAMP); glCompressedTexImage2D(TEX, 0, 0x8d64, 32, 32, 0, 8 * 8 * 8, room);
    t_changing = texture(NEAREST, CLAMP); glTexImage2D(TEX, 0, RGBA, 16, 16, 0, RGBA, BYTES, 0);
    t_target = texture(LINEAR, CLAMP); glTexImage2D(TEX, 0, RGBA, 80, 48, 0, RGBA, BYTES, 0);
    glGenFramebuffers(1, &fbo); glBindFramebuffer(FBO, fbo); glFramebufferTexture2D(FBO, 0x8ce0, TEX, t_target, 0);
    if (glCheckFramebufferStatus(FBO) != 0x8cd5) scene_bad |= 8;
    glBindFramebuffer(FBO, 0);
    if (glGetError()) scene_bad |= 16;
}

typedef struct { float x, y, u, v; } V;
static void rectangle(float x0, float y0, float x1, float y1, float u, float v) {   /* with the program of textures or like it; the first row above */
    static V q[4];
    q[0] = (V){ x0, y0, 0, v }; q[1] = (V){ x1, y0, u, v }; q[2] = (V){ x0, y1, 0, 0 }; q[3] = (V){ x1, y1, u, 0 };
    glVertexAttribPointer(3, 2, FLOATS, 0, sizeof(V), &q[0].x); glVertexAttribPointer(1, 2, FLOATS, 0, sizeof(V), &q[0].u);
    glEnableVertexAttribArray(3); glEnableVertexAttribArray(1);
    glDrawArrays(STRIP, 0, 4);
    q[0].x = q[1].y = q[2].x = q[3].u = -77;                      /* what was drawn no longer depends on this */
}
static void use_texture(u32 t, const float *m, const float *color) { glUseProgram(p.texture); glBindTexture(TEX, t); glUniformMatrix4fv(p.matrix, 1, 0, m); glUniform4fv(p.tint, 1, color); }
static void picture(u32 t) { use_texture(t, same, white); rectangle(-.9f, -.9f, .9f, .9f, 1, 1); }
typedef struct { float x, y; u8 c[4]; } C;
static void colored(u32 mode, const C *q, int n) {
    glUseProgram(p.color);
    glVertexAttribPointer(3, 2, FLOATS, 0, sizeof(C), &q->x); glVertexAttribPointer(2, 4, BYTES, 1, sizeof(C), q->c);
    glEnableVertexAttribArray(3); glEnableVertexAttribArray(2); glDisableVertexAttribArray(1);
    glDrawArrays(mode, 0, n);
}
static void triangle(int backwards, float dx, u8 r, u8 g, u8 b) {
    C q[3] = { { -.4f + dx, -.6f, { r, g, b, 255 } }, { .4f + dx, -.6f, { r, g, b, 255 } }, { dx, .6f, { r, g, b, 255 } } };
    if (backwards) { C s = q[1]; q[1] = q[2]; q[2] = s; }
    colored(TRIANGLES, q, 3);
}
static void blended(u32 from, u32 to) {                           /* a picture with transparency over two colors */
    const C under[4] = { { -.9f, -.9f, { 255, 128, 0, 255 } }, { .9f, -.9f, { 255, 128, 0, 128 } }, { -.9f, .9f, { 0, 64, 255, 255 } }, { .9f, .9f, { 0, 64, 255, 0 } } };
    colored(STRIP, under, 4);
    glEnable(BLENDING); glBlendFunc(from, to);
    use_texture(t_rgba, same, white); rectangle(-.7f, -.7f, .7f, .7f, 1, 1);
    glDisable(BLENDING);
}
static void blended_picture(u32 t) { glEnable(BLENDING); glBlendFunc(SA, ISA); picture(t); glDisable(BLENDING); }

static void square(int n) {
    static const float tint[4] = { 1, .5f, .25f, 1 };
    u8 *q = room + 1;
    switch (n) {
    case 0: glClearColor(.2f, .4f, .8f, 1); glClear(0x4000); break;
    case 1: glClearColor(.9f, .1f, .1f, 1); glClear(0x4000); glColorMask(0, 1, 0, 1); glClearColor(0, .7f, .9f, 1); glScissor(200, 600, 80, 60); glClear(0x4000); glColorMask(1, 1, 1, 1); break;
    case 2: picture(t_rgba); break;
    case 3: picture(t_rgb); break;
    case 4: picture(t_rgb1); break;
    case 5: picture(t_565); break;
    case 6: blended_picture(t_4444); break;
    case 7: blended_picture(t_5551); break;
    case 8: use_texture(t_alpha, same, white); glEnable(BLENDING); glBlendFunc(1, ISA); rectangle(-.9f, -.9f, .9f, .9f, 1, 1); glDisable(BLENDING); break;
    case 9: picture(t_light); break;
    case 10: blended_picture(t_light_alpha); break;
    case 11: picture(t_etc); break;
    case 12: picture(t_etc_odd); glEnable(BLENDING); glBlendFunc(SA, ISA); use_texture(t_etc2, same, white); rectangle(-.7f, -.7f, .7f, .7f, 1, 1); glDisable(BLENDING); break;
    case 13:                                                     /* it changes twice in the same frame, after being drawn */
        glBindTexture(TEX, t_changing); glTexSubImage2D(TEX, 0, 0, 0, 16, 16, RGBA, BYTES, rgba(16, 16));
        use_texture(t_changing, same, white); rectangle(-.9f, -.9f, -.05f, .9f, 1, 1);
        for (int k = 0; k < 5 * 6; k++) { room[4 * k] = 255; room[4 * k + 1] = (u8)(k * 8); room[4 * k + 2] = 0; room[4 * k + 3] = 255; }
        glTexSubImage2D(TEX, 0, 3, 6, 5, 6, RGBA, BYTES, room);
        rectangle(.05f, -.9f, .9f, .9f, 1, 1);
        break;
    case 14:
        use_texture(t_rgba, same, white);
        for (int k = 0; k < 3; k++) { static const int how[3] = { REPEAT, MIRROR, CLAMP }; glTexParameteri(TEX, 0x2802, how[k]); glTexParameteri(TEX, 0x2803, how[(k + 1) % 3]); rectangle(-.95f + .65f * (float)k, -.9f, -.35f + .65f * (float)k, .9f, 2.5f, 1.75f); }
        glTexParameteri(TEX, 0x2803, CLAMP);
        break;
    case 15:
        use_texture(t_rgba, same, white); glTexParameteri(TEX, 0x2800, LINEAR); rectangle(-.9f, -.9f, .9f, 0, 1, 1); glTexParameteri(TEX, 0x2800, NEAREST);
        glBindTexture(TEX, t_photo); rectangle(-.9f, .1f, -.3f, .9f, 1, 1); glTexParameteri(TEX, 0x2800, NEAREST); rectangle(0, .1f, .9f, .9f, .3f, .3f); glTexParameteri(TEX, 0x2800, LINEAR);
        break;
    case 16: blended(SA, ISA); break;
    case 17: blended(1, 1); break;
    case 18: blended(0x306, 0); break;
    case 19: blended(1, ISA); break;
    case 20: case 21: {                                          /* two rectangles that cross each other */
        static const float left[16] = { 1, 0, .8f, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }, right[16] = { 1, 0, -.8f, 0, 0, .6f, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
        glClearDepthf(n == 20 ? 1 : .5f); glDepthMask(1); glClear(0x100);
        glEnable(TESTING); glDepthFunc(n == 20 ? 0x201 : 0x204);
        use_texture(t_rgba, left, white); rectangle(-.9f, -.9f, .9f, .9f, 1, 1);
        if (n == 21) glDepthMask(0);
        use_texture(t_light, right, tint); rectangle(-.8f, -.9f, .8f, .9f, 1, 1);
        glDepthRangef(0, .7f); use_texture(t_565, left, white); rectangle(-.3f, -.3f, .7f, .3f, 1, 1); glDepthRangef(0, 1);
        glDepthMask(1); glDepthFunc(0x201); glDisable(TESTING);
        break;
    }
    case 22: glEnable(CULLING); triangle(0, -.5f, 0, 255, 0); triangle(1, .5f, 255, 0, 0); glCullFace(0x404); triangle(1, 0, 0, 0, 255); glCullFace(0x405); glDisable(CULLING); break;
    case 23: case 24: case 25: {
        const int x = 160 * (n % 8), y = 720 - 144 * (n / 8 + 1);
        glBindFramebuffer(FBO, fbo); glViewport(0, 0, 80, 48); glDisable(CUTTING);
        if (n == 23) { glClearColor(.3f, .3f, .3f, 1); glClear(0x4000); glEnable(CULLING); triangle(0, -.5f, 0, 255, 0); triangle(1, .5f, 255, 0, 0); glFrontFace(0x900); triangle(1, 0, 255, 255, 0); glFrontFace(0x901); glDisable(CULLING); }
        if (n == 24) { glClearColor(0, 0, .5f, 1); glClear(0x4000); glViewport(10, 4, 60, 30); picture(t_rgb); glEnable(CUTTING); glScissor(50, 30, 25, 15); glClearColor(1, 1, 0, 1); glClear(0x4000); }
        if (n == 25) { glClearColor(0, 0, 0, 0); glClear(0x4000); blended_picture(t_photo); }
        glBindFramebuffer(FBO, 0); glEnable(CUTTING); glViewport(x, y, 160, 144); glScissor(x + 2, y + 2, 156, 140);
        if (n == 25) blended_picture(t_target); else picture(t_target);
        break;
    }
    case 26: {                                                   /* each thing in an array of its own */
        static const float at[] = { -.9f, -.9f, 0, .9f, -.7f, 0, -.8f, .8f, 0, .7f, .9f, 0 }, uv[] = { 0, 1, 1, 1, 0, 0, 1, 0 };
        use_texture(t_rgb, same, white);
        glVertexAttribPointer(3, 3, FLOATS, 0, 0, at); glVertexAttribPointer(1, 2, FLOATS, 0, 0, uv); glEnableVertexAttribArray(3); glEnableVertexAttribArray(1); glDrawArrays(STRIP, 0, 4);
        break;
    }
    case 27: { const C fan[6] = { { 0, 0, { 255, 255, 255, 255 } }, { .9f, 0, { 255, 0, 0, 255 } }, { .3f, .85f, { 0, 255, 0, 255 } }, { -.7f, .5f, { 0, 0, 255, 255 } }, { -.7f, -.5f, { 255, 255, 0, 255 } }, { .3f, -.85f, { 0, 255, 255, 255 } } }; colored(FAN, fan, 6); break; }
    case 28: {
        const C l[6] = { { -.8f, -.8f, { 255, 0, 0, 255 } }, { .8f, -.6f, { 255, 0, 0, 255 } }, { -.8f, -.4f, { 0, 255, 0, 255 } }, { .8f, -.4f, { 0, 255, 0, 255 } }, { .5f, .7f, { 0, 0, 255, 255 } }, { -.5f, .5f, { 255, 255, 255, 255 } } };
        glLineWidth(1); colored(LINES, l, 2); colored(LOOP, l + 2, 3); colored(LINE, l + 3, 3);
        break;
    }
    case 29:                                                     /* 13 bytes for each corner, from an odd address */
        for (int k = 0; k < 4; k++) {
            const float at[2] = { k & 1 ? .8f : -.8f, k & 2 ? .8f : -.8f };
            for (int i = 0; i < 8; i++) q[13 * k + i] = ((const u8 *)at)[i];
            q[13 * k + 8] = k & 1 ? 255 : 0; q[13 * k + 9] = k & 2 ? 0 : 255; q[13 * k + 10] = (u8)(k * 80); q[13 * k + 11] = 255; q[13 * k + 12] = 9;
        }
        glUseProgram(p.color);
        glVertexAttribPointer(3, 2, FLOATS, 0, 13, q); glVertexAttribPointer(2, 4, BYTES, 1, 13, q + 8); glEnableVertexAttribArray(3); glEnableVertexAttribArray(2); glDisableVertexAttribArray(1);
        glDrawArrays(STRIP, 0, 4);
        break;
    case 30: {                                                   /* without colors: they are 0, 0, 0, 1 */
        const float at[8] = { -.8f, -.8f, .8f, -.8f, -.8f, .8f, .8f, .8f };
        glClearColor(.8f, .8f, .2f, 1); glClear(0x4000);
        glUseProgram(p.color); glVertexAttribPointer(3, 2, FLOATS, 0, 0, at); glEnableVertexAttribArray(3); glDisableVertexAttribArray(2); glDisableVertexAttribArray(1); glDrawArrays(STRIP, 0, 3);
        break;
    }
    case 31: {
        static const short at[8] = { -9, -9, 9, -9, -9, 9, 9, 9 };
        static const u16 uv[8] = { 0, 65535, 65535, 65535, 0, 0, 65535, 0 };
        static const float tenth[16] = { .1f, 0, 0, 0, 0, .1f, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
        use_texture(t_rgba, tenth, white);
        glVertexAttribPointer(3, 2, SHORTS, 0, 4, at); glVertexAttribPointer(1, 2, WORDS, 1, 0, uv); glEnableVertexAttribArray(3); glEnableVertexAttribArray(1); glDrawArrays(STRIP, 0, 4);
        break;
    }
    case 32: glUseProgram(p.order); rectangle(-.9f, -.9f, .9f, .9f, 1, 1); break;
    case 33: {
        static const float moves[12] = { .1f, .1f, 0, 0, -.1f, -.2f, 0, 0, -.3f, .1f, 0, 0 }, colors[16] = { 9, 9, 9, 9, 1, 0, 0, 0, 0, .5f, 0, 0, 0, 0, 1, 1 };
        glUseProgram(p.list); glUniform4fv(p.moves, 3, moves); glUniform4fv(p.colors, 4, colors); rectangle(-.8f, -.8f, .8f, .8f, 2, 1);
        break;
    }
    case 34: { static const float deep[16] = { 1, 0, 0, 0, 0, 1, 0, .6f, 0, 0, 1, 0, 0, 0, 0, 1.4f }; use_texture(t_rgba, deep, white); rectangle(-.9f, -.7f, .9f, .9f, 1, 1); break; }
    case 35: glActiveTexture(0x84c1); glBindTexture(TEX, t_etc); glActiveTexture(0x84c2); glBindTexture(TEX, t_etc_alpha); glActiveTexture(0x84c0); glUseProgram(p.two); glEnable(BLENDING); glBlendFunc(SA, ISA); rectangle(-.9f, -.9f, .9f, .9f, 1, 1); glDisable(BLENDING); break;
    case 36: {                                                   /* and the game's shader for what flashes */
        static const float params[4] = { 1, .5f, 0, .4f };
        glUseProgram(p.hole); glBindTexture(TEX, t_rgba); rectangle(-.9f, -.9f, 0, .9f, 1, 1);
        glActiveTexture(0x84c1); glBindTexture(TEX, t_alpha); glActiveTexture(0x84c0); glBindTexture(TEX, t_rgb); glUseProgram(p.flash); glUniform4fv(p.params, 1, params); rectangle(.1f, -.9f, .9f, .9f, 1, 1);
        break;
    }
    case 37: {                                                   /* from the fourth corner on */
        C l[9];
        for (int k = 0; k < 9; k++) l[k] = (C){ (k % 3 == 1 ? .5f : k % 3 == 2 ? .25f : 0) + .45f * (float)(k / 3) - .9f, k % 3 == 2 ? .7f : -.7f, { (u8)(k * 30), (u8)(255 - k * 30), k / 3 == 1 ? 255 : 0, 255 } };
        glUseProgram(p.color);
        glVertexAttribPointer(3, 2, FLOATS, 0, sizeof(C), &l->x); glVertexAttribPointer(2, 4, BYTES, 1, sizeof(C), l->c); glEnableVertexAttribArray(3); glEnableVertexAttribArray(2); glDisableVertexAttribArray(1);
        glDrawArrays(TRIANGLES, 3, 6);
        break;
    }
    case 38: {                                                   /* a texture that lives for one frame, with two sizes */
        u32 t = texture(NEAREST, CLAMP);
        glTexImage2D(TEX, 0, RGBA, 4, 4, 0, RGBA, BYTES, rgba(4, 4)); use_texture(t, same, white); rectangle(-.9f, -.9f, 0, .9f, 1, 1);
        glTexImage2D(TEX, 0, RGBA, 9, 3, 0, RGBA, BYTES, rgba(9, 3)); rectangle(.1f, -.9f, .9f, .9f, 1, 1);
        glDeleteTextures(1, &t);
        break;
    }
    case 39: {                                                   /* drawing on a texture that already has a picture */
        u32 t = texture(NEAREST, CLAMP), f;
        glTexImage2D(TEX, 0, RGBA, 24, 24, 0, RGBA, BYTES, rgba(24, 24));
        glGenFramebuffers(1, &f); glBindFramebuffer(FBO, f); glFramebufferTexture2D(FBO, 0x8ce0, TEX, t, 0);
        glViewport(0, 0, 24, 24); glScissor(4, 2, 12, 8); glClearColor(1, 1, 1, 1); glClear(0x4000);
        glBindFramebuffer(FBO, 0); glDeleteFramebuffers(1, &f); glViewport(1120, 0, 160, 144); glScissor(1122, 2, 156, 140);
        picture(t);
        glDeleteTextures(1, &t);
        break;
    }
    }
}
void scene(void) {                                               /* the same in every frame */
    glBindFramebuffer(FBO, 0); glDisable(CUTTING); glViewport(0, 0, 1280, 720); glClearColor(.1f, .1f, .1f, 1); glClear(0x4100);
    glEnable(CUTTING);
    for (int n = 0; n < 40; n++) {
        const int x = 160 * (n % 8), y = 720 - 144 * (n / 8 + 1);
        glViewport(x, y, 160, 144); glScissor(x + 2, y + 2, 156, 140);
        square(n);
    }
    glDisable(CUTTING);
    if (glGetError()) scene_bad |= 32;
}
