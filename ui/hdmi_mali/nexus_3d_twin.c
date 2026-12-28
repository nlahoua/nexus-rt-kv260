/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/*
 * NEXUS-RT — Native 1080p Arm Mali-400 MP2 OpenGL ES 2.0 Coupled 3D Digital Twin
 *
 * Pass 1 (GLES2 3D): Per-face lit multi-part Kria KV260 Carrier PCB + I/O cages +
 *                    brass standoffs + K26C SOM + 4x DDR4 + xck26 die + shaded silicon
 *                    modules + gold AXI bridge pins + RAMB36E2 BRAM slices + 200 MHz osc +
 *                    upper holographic dynamic topology deck (0 per-frame malloc).
 * Pass 2 (DashGfx):  Projected glowing OpenAMP Bézier conduits + animated packets +
 *                    vertical optical affinity tethers + crisp 3D callout labels +
 *                    full 1080p glassmorphic telemetry cockpit HUD.
 */
#include "nexus_3d_twin.h"
#include "dash_gfx.h"

#include <GLES2/gl2.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static GLuint  g_prog = 0;
static GLint   g_u_mvp = -1;
static GLint   g_u_col = -1;
static GLint   g_u_emi = -1;
static GLint   g_a_pos = -1;
static GLint   g_a_nrm = -1;
static GLuint  g_cube_vbo = 0;
static GLuint  g_cube_ibo = 0;
static DashGfx g_gfx;
static int     g_gfx_ok = 0;

/* GLES 2.0 / GLSL ES 1.00 — studio key + hemisphere + cyan rim lighting */
static const char *kVS =
    "uniform mat4 u_mvp;\n"
    "attribute vec3 a_pos;\n"
    "attribute vec3 a_nrm;\n"
    "varying vec3 v_nrm;\n"
    "void main() {\n"
    "  v_nrm = a_nrm;\n"
    "  gl_Position = u_mvp * vec4(a_pos, 1.0);\n"
    "}\n";

static const char *kFS =
    "precision mediump float;\n"
    "uniform vec4 u_col;\n"
    "uniform float u_emi;\n"
    "varying vec3 v_nrm;\n"
    "void main() {\n"
    "  vec3 n = normalize(v_nrm);\n"
    "  vec3 keyDir = normalize(vec3(-0.48, 0.80, 0.56));\n"
    "  vec3 rimDir = normalize(vec3( 0.72, 0.38,-0.58));\n"
    "  float diff = max(dot(n, keyDir), 0.0);\n"
    "  float rim  = max(dot(n, rimDir), 0.0);\n"
    "  float hemi = 0.5 + 0.5 * n.y;\n"
    "  vec3 lit = u_col.rgb * (0.36 + 0.24 * hemi + 0.62 * diff + u_emi)\n"
    "           + vec3(0.08, 0.38, 0.48) * (0.28 * rim);\n"
    "  gl_FragColor = vec4(min(lit, vec3(1.0)), u_col.a);\n"
    "}\n";

/* 24-vertex sharp-normal unit cube (pos.xyz, norm.xyz) */
static const float kCubeVerts[24 * 6] = {
    /* +Z front */
    -0.5f,-0.5f, 0.5f,  0,0,1,   0.5f,-0.5f, 0.5f,  0,0,1,   0.5f, 0.5f, 0.5f,  0,0,1,  -0.5f, 0.5f, 0.5f,  0,0,1,
    /* -Z back */
     0.5f,-0.5f,-0.5f,  0,0,-1, -0.5f,-0.5f,-0.5f,  0,0,-1, -0.5f, 0.5f,-0.5f,  0,0,-1,  0.5f, 0.5f,-0.5f,  0,0,-1,
    /* +X right */
     0.5f,-0.5f, 0.5f,  1,0,0,   0.5f,-0.5f,-0.5f,  1,0,0,   0.5f, 0.5f,-0.5f,  1,0,0,   0.5f, 0.5f, 0.5f,  1,0,0,
    /* -X left */
    -0.5f,-0.5f,-0.5f, -1,0,0,  -0.5f,-0.5f, 0.5f, -1,0,0,  -0.5f, 0.5f, 0.5f, -1,0,0,  -0.5f, 0.5f,-0.5f, -1,0,0,
    /* +Y top */
    -0.5f, 0.5f, 0.5f,  0,1,0,   0.5f, 0.5f, 0.5f,  0,1,0,   0.5f, 0.5f,-0.5f,  0,1,0,  -0.5f, 0.5f,-0.5f,  0,1,0,
    /* -Y bottom */
    -0.5f,-0.5f,-0.5f,  0,-1,0,  0.5f,-0.5f,-0.5f,  0,-1,0,  0.5f,-0.5f, 0.5f,  0,-1,0, -0.5f,-0.5f, 0.5f,  0,-1,0,
};
static const uint16_t kCubeIdx[36] = {
     0, 1, 2,  0, 2, 3,   4, 5, 6,  4, 6, 7,   8, 9,10,  8,10,11,
    12,13,14, 12,14,15,  16,17,18, 16,18,19,  20,21,22, 20,22,23
};

static void m4_id(float m[16]) { memset(m, 0, 64); m[0] = m[5] = m[10] = m[15] = 1.0f; }
static void m4_mul(float o[16], const float a[16], const float b[16]) {
    float t[16];
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            t[c * 4 + r] = a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1]
                         + a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3];
    memcpy(o, t, 64);
}
static void m4_trs(float m[16], float x, float y, float z, float sx, float sy, float sz) {
    m4_id(m); m[0] = sx; m[5] = sy; m[10] = sz; m[12] = x; m[13] = y; m[14] = z;
}
static void m4_persp(float m[16], float fovy, float asp, float zn, float zf) {
    float f = 1.0f / tanf(0.5f * fovy);
    memset(m, 0, 64);
    m[0] = f / (asp > 0.1f ? asp : 0.1f); m[5] = f;
    m[10] = (zf + zn) / (zn - zf); m[11] = -1.0f;
    m[14] = (2.0f * zf * zn) / (zn - zf);
}
static void m4_look(float m[16], float ex, float ey, float ez, float cx, float cy, float cz) {
    float fx = cx - ex, fy = cy - ey, fz = cz - ez;
    float fl = sqrtf(fx*fx + fy*fy + fz*fz); if (fl < 1e-6f) fl = 1.0f;
    fx /= fl; fy /= fl; fz /= fl;
    float sx = -fz, sy = 0.0f, sz = fx;
    float sl = sqrtf(sx*sx + sz*sz); if (sl < 1e-6f) sl = 1.0f;
    sx /= sl; sz /= sl;
    float ux = sy*fz - sz*fy, uy = sz*fx - sx*fz, uz = sx*fy - sy*fx;
    m4_id(m);
    m[0] = sx; m[4] = sy; m[8] = sz;    m[12] = -(sx*ex + sy*ey + sz*ez);
    m[1] = ux; m[5] = uy; m[9] = uz;    m[13] = -(ux*ex + uy*ey + uz*ez);
    m[2] = -fx; m[6] = -fy; m[10] = -fz; m[14] = (fx*ex + fy*ey + fz*ez);
}

static int project_3d(const float vp[16], float x, float y, float z, int w, int h, float *ox, float *oy) {
    float cx = vp[0]*x + vp[4]*y + vp[8]*z  + vp[12];
    float cy = vp[1]*x + vp[5]*y + vp[9]*z  + vp[13];
    float cz = vp[2]*x + vp[6]*y + vp[10]*z + vp[14];
    float cw = vp[3]*x + vp[7]*y + vp[11]*z + vp[15];
    if (cw <= 0.05f) return 0;
    float ndx = cx / cw, ndy = cy / cw, ndz = cz / cw;
    if (ndz < -1.0f || ndz > 1.0f) return 0;
    *ox = (ndx * 0.5f + 0.5f) * (float)w;
    *oy = (-ndy * 0.5f + 0.5f) * (float)h;
    return 1;
}

static GLuint compile_sh(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    return s;
}

int nexus_twin_init(void) {
    GLuint vs = compile_sh(GL_VERTEX_SHADER, kVS);
    GLuint fs = compile_sh(GL_FRAGMENT_SHADER, kFS);
    g_prog = glCreateProgram();
    glAttachShader(g_prog, vs);
    glAttachShader(g_prog, fs);
    glLinkProgram(g_prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    g_u_mvp = glGetUniformLocation(g_prog, "u_mvp");
    g_u_col = glGetUniformLocation(g_prog, "u_col");
    g_u_emi = glGetUniformLocation(g_prog, "u_emi");
    g_a_pos = glGetAttribLocation(g_prog, "a_pos");
    g_a_nrm = glGetAttribLocation(g_prog, "a_nrm");

    glGenBuffers(1, &g_cube_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, g_cube_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(kCubeVerts), kCubeVerts, GL_STATIC_DRAW);
    glGenBuffers(1, &g_cube_ibo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_cube_ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(kCubeIdx), kCubeIdx, GL_STATIC_DRAW);

    memset(&g_gfx, 0, sizeof(g_gfx));
    g_gfx_ok = (dash_gfx_init(&g_gfx) != 0);
    return g_gfx_ok ? 0 : -1;
}

static void draw_box(const float vp[16], float x, float y, float z, float sx, float sy, float sz,
                     float r, float g, float b, float a, float emi) {
    float model[16], mvp[16];
    m4_trs(model, x, y, z, sx, sy, sz);
    m4_mul(mvp, vp, model);
    glUniformMatrix4fv(g_u_mvp, 1, GL_FALSE, mvp);
    glUniform4f(g_u_col, r, g, b, a);
    glUniform1f(g_u_emi, emi);
    glDrawElements(GL_TRIANGLES, 36, GL_UNSIGNED_SHORT, 0);
}

static void draw_chip_mod(const float vp[16], float x, float y, float z, float sx, float sy, float sz,
                          float br, float bg, float bb, float ar, float ag, float ab) {
    /* Metallic package collar */
    draw_box(vp, x, y - sy * 0.42f, z, sx + 0.06f, 0.032f, sz + 0.06f, 0.14f, 0.19f, 0.27f, 1.0f, 0.0f);
    /* Shaded silicon body */
    draw_box(vp, x, y, z, sx, sy, sz, br, bg, bb, 1.0f, 0.05f);
    /* Glowing accent top bezel */
    draw_box(vp, x, y + sy * 0.50f + 0.004f, z, sx * 0.94f, 0.014f, sz * 0.90f, ar, ag, ab, 1.0f, 0.35f);
    /* Inner dark die recess */
    draw_box(vp, x, y + sy * 0.50f + 0.012f, z, sx * 0.80f, 0.008f, sz * 0.72f, br * 0.55f, bg * 0.55f, bb * 0.55f, 1.0f, 0.02f);
}

static const char *topo_name_of(uint32_t s) {
    switch (s) {
        case 0: return "BOOT_INIT";
        case 1: return "IDLE_STANDBY";
        case 2: return "STAR_HUB_SPOKE";
        case 3: return "RING_3CORE";
        case 4: return "PIPELINE_DAISY";
        case 5: return "MESH_BITMASK";
        case 6: return "FAILOVER_BYPASS";
        case 7: return "SATURATION_SWEEP";
        default: return "UNKNOWN";
    }
}

static void draw_curve_3d_glow(const float vp[16], int w, int h,
                               float x0, float y0, float z0,
                               float x1, float y1, float z1,
                               float arch_h, float thick, DashColor col,
                               double t_sec, int packets, float speed) {
    float mx = 0.5f * (x0 + x1), my = (y0 > y1 ? y0 : y1) + arch_h, mz = 0.5f * (z0 + z1);
    float xs[21], ys[21];
    int n = 0;
    for (int i = 0; i <= 20; ++i) {
        float u = (float)i / 20.0f;
        float iu = 1.0f - u;
        float px = iu*iu*x0 + 2.0f*iu*u*mx + u*u*x1;
        float py = iu*iu*y0 + 2.0f*iu*u*my + u*u*y1;
        float pz = iu*iu*z0 + 2.0f*iu*u*mz + u*u*z1;
        if (project_3d(vp, px, py, pz, w, h, &xs[n], &ys[n])) ++n;
    }
    if (n >= 2) dash_draw_polyline_glow(&g_gfx, xs, ys, n, thick, col);
    for (int p = 0; p < packets; ++p) {
        float u = (float)fmod(t_sec * speed + (double)p / (double)(packets > 0 ? packets : 1), 1.0);
        float iu = 1.0f - u;
        float px = iu*iu*x0 + 2.0f*iu*u*mx + u*u*x1;
        float py = iu*iu*y0 + 2.0f*iu*u*my + u*u*y1;
        float pz = iu*iu*z0 + 2.0f*iu*u*mz + u*u*z1;
        float sx, sy;
        if (project_3d(vp, px, py, pz, w, h, &sx, &sy)) {
            dash_draw_glow_dot(&g_gfx, sx, sy, 4.2f, 12.0f, col);
            dash_draw_glow_dot(&g_gfx, sx, sy, 2.2f, 5.0f, dash_hex(0xFFFFFFu, 0.95f));
        }
    }
}

static void draw_callout_3d(const float vp[16], int w, int h,
                            float x, float y, float z,
                            const char *title, const char *sub,
                            DashColor accent, float dx, float dy, int is_fault) {
    float ax, ay;
    if (!project_3d(vp, x, y, z, w, h, &ax, &ay)) return;
    if (ax < 345.0f || ax > (float)w - 345.0f || ay < 76.0f || ay > (float)h - 46.0f) return;

    float t_h = 13.5f, s_h = 10.5f;
    float tw = dash_text_width(&g_gfx, title, t_h);
    float sw = sub ? dash_text_width(&g_gfx, sub, s_h) : 0.0f;
    float cw = (tw > sw ? tw : sw) + 18.0f;
    float ch = sub ? 34.0f : 22.0f;
    float bx = ax + dx - cw * 0.5f;
    float by = ay + dy - ch;

    /* Leader pin from 3D anchor to callout box */
    dash_draw_line(&g_gfx, ax, ay, ax + dx, by + ch, 1.5f, dash_rgba_f(accent.r, accent.g, accent.b, 0.78f));
    dash_draw_glow_dot(&g_gfx, ax, ay, 3.0f, 8.0f, accent);

    DashColor bg = is_fault ? dash_hex(0x450A18u, 0.92f) : dash_hex(0x070D19u, 0.88f);
    DashColor bd = is_fault ? dash_hex(0xFF453Au, 0.88f) : dash_rgba_f(accent.r, accent.g, accent.b, 0.52f);
    dash_draw_round_rect(&g_gfx, bx, by, cw, ch, 5.0f, bg);
    dash_draw_round_rect_outline(&g_gfx, bx, by, cw, ch, 5.0f, 1.2f, bd);
    dash_draw_rect(&g_gfx, bx + 1.0f, by + 3.0f, 3.0f, ch - 6.0f, accent);
    dash_draw_text(&g_gfx, bx + 9.0f, by + 5.0f, t_h, dash_hex(0xF8FAFCu, 1.0f), title);
    if (sub) {
        dash_draw_text(&g_gfx, bx + 9.0f, by + 20.0f, s_h, accent, sub);
    }
}

static void draw_bar(float x, float y, float w, float h, float frac, DashColor fill) {
    if (frac < 0.0f) frac = 0.0f;
    if (frac > 1.0f) frac = 1.0f;
    dash_draw_round_rect(&g_gfx, x, y, w, h, h * 0.5f, dash_hex(0x060C18u, 0.95f));
    dash_draw_round_rect_outline(&g_gfx, x, y, w, h, h * 0.5f, 1.0f, dash_hex(0xFFFFFFu, 0.12f));
    if (frac > 0.01f) {
        float fw = w * frac;
        if (fw < h) fw = h;
        dash_draw_round_rect(&g_gfx, x, y, fw, h, h * 0.5f, fill);
    }
}

static void fmt_lat(char *buf, size_t n, uint32_t ns) {
    if (ns >= 1000U) snprintf(buf, n, "%.2f us", (double)ns * 0.001);
    else snprintf(buf, n, "%u ns", ns);
}

void nexus_twin_render(int width, int height, double t_sec, const NexusTwinState *st) {
    glViewport(0, 0, width, height);
    glClearColor(0.020f, 0.036f, 0.072f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    float proj[16], view[16], vp[16];
    m4_persp(proj, 0.66f, (float)width / (float)(height > 0 ? height : 1), 0.1f, 60.0f);
    float yaw = 0.44f + 0.09f * (float)sin(t_sec * 0.22);
    float dist = 10.6f;
    m4_look(view, dist * sinf(yaw), 5.85f, dist * cosf(yaw), 0.0f, 0.68f, 0.0f);
    m4_mul(vp, proj, view);

    int r0_full_fault = ((st->fault_mask & 0x0000FFFF00000000ULL) == 0x0000FFFF00000000ULL);
    int r1_full_fault = ((st->fault_mask & 0xFFFF000000000000ULL) == 0xFFFF000000000000ULL);
    int r0_part_fault = !r0_full_fault && ((st->fault_mask & 0x0000FFFF00000000ULL) != 0ULL);
    int r1_part_fault = !r1_full_fault && ((st->fault_mask & 0xFFFF000000000000ULL) != 0ULL);
    int any_fault = (st->fault_mask != 0ULL);
    int r0_active = !r0_full_fault && ((st->active_mask == 0ULL) || ((st->active_mask & 0x0000FFFF00000000ULL) != 0ULL));
    int r1_active = !r1_full_fault && ((st->active_mask == 0ULL) || ((st->active_mask & 0xFFFF000000000000ULL) != 0ULL));

    /* =================== PASS 1: 3D SHADED HARDWARE ASSEMBLY =================== */
    glUseProgram(g_prog);
    glBindBuffer(GL_ARRAY_BUFFER, g_cube_vbo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_cube_ibo);
    glEnableVertexAttribArray((GLuint)g_a_pos);
    glEnableVertexAttribArray((GLuint)g_a_nrm);
    glVertexAttribPointer((GLuint)g_a_pos, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void *)0);
    glVertexAttribPointer((GLuint)g_a_nrm, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void *)(3 * sizeof(float)));

    /* KV260 Carrier PCB (dark emerald-teal FR-4) */
    draw_box(vp, 0.0f, -0.52f, 0.0f, 7.2f, 0.14f, 4.7f, 0.04f, 0.16f, 0.19f, 1.0f, 0.02f);
    /* Carrier thin silkscreen rim */
    draw_box(vp, 0.0f, -0.445f, 0.0f, 7.0f, 0.01f, 4.5f, 0.06f, 0.24f, 0.27f, 1.0f, 0.0f);

    /* 4 Brushed-brass corner standoffs + steel hex screws */
    const float sc[4][2] = { {-3.32f,-2.08f}, {3.32f,-2.08f}, {-3.32f,2.08f}, {3.32f,2.08f} };
    for (int i = 0; i < 4; ++i) {
        draw_box(vp, sc[i][0], -0.42f, sc[i][1], 0.22f, 0.18f, 0.22f, 0.80f, 0.65f, 0.28f, 1.0f, 0.0f);
        draw_box(vp, sc[i][0], -0.32f, sc[i][1], 0.14f, 0.04f, 0.14f, 0.65f, 0.72f, 0.80f, 1.0f, 0.0f);
    }

    /* Rear I/O metallic connector cluster (RJ45, HDMI, DP, Dual USB 3.0, 12V) */
    draw_box(vp, -2.35f, -0.25f, -2.06f, 0.60f, 0.42f, 0.54f, 0.56f, 0.62f, 0.69f, 1.0f, 0.0f);
    draw_box(vp, -2.53f, -0.05f, -2.34f, 0.07f, 0.05f, 0.05f, 0.10f, 0.90f, 0.45f, 1.0f, 0.7f);
    draw_box(vp, -2.17f, -0.05f, -2.34f, 0.07f, 0.05f, 0.05f, 0.98f, 0.65f, 0.12f, 1.0f, 0.5f);
    draw_box(vp, -1.50f, -0.34f, -2.10f, 0.52f, 0.22f, 0.40f, 0.62f, 0.68f, 0.75f, 1.0f, 0.0f);
    draw_box(vp, -0.78f, -0.33f, -2.09f, 0.48f, 0.24f, 0.42f, 0.54f, 0.60f, 0.68f, 1.0f, 0.0f);
    draw_box(vp,  0.00f, -0.22f, -2.06f, 0.54f, 0.45f, 0.50f, 0.58f, 0.65f, 0.72f, 1.0f, 0.0f);
    draw_box(vp,  0.00f, -0.14f, -2.32f, 0.40f, 0.07f, 0.04f, 0.08f, 0.55f, 0.92f, 1.0f, 0.4f);
    draw_box(vp,  0.00f, -0.30f, -2.32f, 0.40f, 0.07f, 0.04f, 0.08f, 0.55f, 0.92f, 1.0f, 0.4f);
    draw_box(vp,  0.86f, -0.29f, -2.08f, 0.38f, 0.32f, 0.42f, 0.10f, 0.12f, 0.16f, 1.0f, 0.0f);
    /* microSD + 12-pin PMOD header */
    draw_box(vp, -2.96f, -0.41f,  1.62f, 0.54f, 0.09f, 0.50f, 0.58f, 0.64f, 0.72f, 1.0f, 0.0f);
    draw_box(vp,  2.78f, -0.37f,  1.88f, 0.82f, 0.16f, 0.24f, 0.09f, 0.12f, 0.18f, 1.0f, 0.0f);
    for (int i = 0; i < 6; ++i) {
        draw_box(vp, 2.48f + (float)i * 0.12f, -0.25f, 1.82f, 0.028f, 0.15f, 0.028f, 0.88f, 0.72f, 0.28f, 1.0f, 0.1f);
        draw_box(vp, 2.48f + (float)i * 0.12f, -0.25f, 1.94f, 0.028f, 0.15f, 0.028f, 0.88f, 0.72f, 0.28f, 1.0f, 0.1f);
    }

    /* K26C SOM PCB + gold mezzanine rails + 4x DDR4 packages */
    draw_box(vp, 0.0f, -0.32f, 0.04f, 5.50f, 0.11f, 3.40f, 0.06f, 0.10f, 0.18f, 1.0f, 0.0f);
    draw_box(vp, 0.0f, -0.41f, -1.28f, 3.4f, 0.08f, 0.13f, 0.82f, 0.66f, 0.28f, 1.0f, 0.0f);
    draw_box(vp, 0.0f, -0.41f,  1.36f, 3.4f, 0.08f, 0.13f, 0.82f, 0.66f, 0.28f, 1.0f, 0.0f);
    const float dx[2] = { -2.44f, 2.44f }, dz[2] = { -0.62f, 0.62f };
    for (int i = 0; i < 2; ++i)
        for (int j = 0; j < 2; ++j)
            draw_box(vp, dx[i], -0.22f, dz[j], 0.40f, 0.09f, 0.88f, 0.11f, 0.15f, 0.22f, 1.0f, 0.0f);

    /* ZynqMP xck26 Silicon Interposer + gold BGA trim */
    draw_box(vp, 0.0f, -0.20f, 0.02f, 4.44f, 0.10f, 2.82f, 0.10f, 0.15f, 0.24f, 1.0f, 0.02f);
    draw_box(vp, 0.0f, -0.148f, 0.02f, 4.48f, 0.01f, 2.86f, 0.85f, 0.66f, 0.22f, 1.0f, 0.18f);
    draw_box(vp, 0.0f, -0.142f, 0.02f, 4.38f, 0.01f, 2.76f, 0.08f, 0.13f, 0.22f, 1.0f, 0.0f);

    /* Silicon Sub-Modules (PS North / PL South) */
    draw_chip_mod(vp, -1.36f, -0.04f, -0.72f, 0.86f, 0.20f, 0.60f, 0.12f, 0.26f, 0.56f, 0.23f, 0.51f, 0.96f); /* A53 0-1 */
    draw_chip_mod(vp, -0.38f, -0.04f, -0.72f, 0.86f, 0.20f, 0.60f, 0.06f, 0.34f, 0.46f, 0.13f, 0.83f, 0.93f); /* A53 2-3 */
    draw_chip_mod(vp, -0.87f, -0.08f, -0.22f, 1.84f, 0.12f, 0.28f, 0.16f, 0.21f, 0.30f, 0.52f, 0.60f, 0.70f); /* CCI-400 */

    draw_chip_mod(vp,  0.60f, -0.04f, -0.72f, 0.86f, 0.20f, 0.60f,
                  (r0_full_fault || r0_part_fault) ? 0.48f : (r0_active ? 0.42f : 0.16f),
                  (r0_full_fault || r0_part_fault) ? 0.08f : (r0_active ? 0.24f : 0.14f),
                  (r0_full_fault || r0_part_fault) ? 0.14f : (r0_active ? 0.05f : 0.16f),
                  (r0_full_fault || r0_part_fault) ? 0.96f : (r0_active ? 0.96f : 0.36f),
                  (r0_full_fault || r0_part_fault) ? 0.25f : (r0_active ? 0.62f : 0.28f),
                  (r0_full_fault || r0_part_fault) ? 0.37f : (r0_active ? 0.04f : 0.22f));             /* R5F_0 */
    draw_chip_mod(vp,  1.58f, -0.04f, -0.72f, 0.86f, 0.20f, 0.60f,
                  (r1_full_fault || r1_part_fault) ? 0.48f : (r1_active ? 0.46f : 0.16f),
                  (r1_full_fault || r1_part_fault) ? 0.08f : (r1_active ? 0.20f : 0.14f),
                  (r1_full_fault || r1_part_fault) ? 0.14f : (r1_active ? 0.07f : 0.16f),
                  (r1_full_fault || r1_part_fault) ? 0.96f : (r1_active ? 0.98f : 0.36f),
                  (r1_full_fault || r1_part_fault) ? 0.25f : (r1_active ? 0.57f : 0.28f),
                  (r1_full_fault || r1_part_fault) ? 0.37f : (r1_active ? 0.24f : 0.22f)); /* R5F_1 */
    draw_chip_mod(vp,  1.09f, -0.07f, -0.22f, 1.84f, 0.13f, 0.28f, 0.05f, 0.28f, 0.26f, 0.08f, 0.72f, 0.65f); /* OCM L2 */

    /* Gold PS-PL AXI Bridge + 16 vertical metallic pins */
    draw_box(vp, 0.0f, -0.10f, 0.16f, 4.18f, 0.05f, 0.15f, 0.85f, 0.66f, 0.22f, 1.0f, 0.22f);
    for (int i = 0; i < 16; ++i) {
        float px = -1.90f + ((float)i / 15.0f) * 3.80f;
        draw_box(vp, px, -0.04f, 0.16f, 0.036f, 0.11f, 0.036f, 0.98f, 0.88f, 0.48f, 1.0f, 0.25f);
    }

    /* PL 200 MHz Profiler + 200 MHz Osc + RAM64M8 bank + BRAM_CH0/CH1 */
    draw_chip_mod(vp, -0.92f, -0.03f,  0.74f, 1.92f, 0.22f, 0.82f, 0.22f, 0.12f, 0.46f, 0.65f, 0.55f, 0.98f); /* PL PROF */
    draw_box(vp, -1.98f, -0.08f, 0.74f, 0.18f, 0.14f, 0.18f, 0.78f, 0.83f, 0.90f, 1.0f, 0.05f);               /* Osc */
    draw_box(vp, -1.52f,  0.11f, 1.04f, 0.54f, 0.05f, 0.13f, 0.52f, 0.30f, 0.92f, 1.0f, 0.35f);               /* LUTRAM */

    draw_chip_mod(vp,  0.60f, -0.04f,  0.74f, 0.86f, 0.20f, 0.82f, 0.07f, 0.25f, 0.46f, 0.22f, 0.74f, 0.97f); /* BRAM0 */
    draw_chip_mod(vp,  1.58f, -0.04f,  0.74f, 0.86f, 0.20f, 0.82f, 0.42f, 0.20f, 0.08f, 0.98f, 0.57f, 0.24f); /* BRAM1 */
    for (int s = 0; s < 4; ++s) {
        draw_box(vp, 0.36f + (float)s * 0.16f, 0.10f, 1.08f, 0.12f, 0.06f, 0.09f, 0.08f, 0.65f, 0.92f, 1.0f, 0.30f);
        draw_box(vp, 1.34f + (float)s * 0.16f, 0.10f, 1.08f, 0.12f, 0.06f, 0.09f, 0.98f, 0.45f, 0.09f, 1.0f, 0.30f);
    }

    /* 6 Dynamic 3D CPU utilization pillars */
    const float cp[6][5] = {
        { -1.58f, -0.92f, 0.23f, 0.51f, 0.96f }, { -1.14f, -0.92f, 0.23f, 0.51f, 0.96f },
        { -0.60f, -0.92f, 0.13f, 0.83f, 0.93f }, { -0.16f, -0.92f, 0.13f, 0.83f, 0.93f },
        {  0.60f, -0.92f, 0.96f, 0.62f, 0.04f }, {  1.58f, -0.92f, 0.98f, 0.57f, 0.24f },
    };
    for (int c = 0; c < 6; ++c) {
        float pct = st->cpu_pct[c] * 0.01f;
        if (pct < 0.03f) pct = 0.03f;
        if (pct > 1.0f) pct = 1.0f;
        float h = 0.08f + pct * 0.56f;
        draw_box(vp, cp[c][0], 0.07f + h * 0.5f, cp[c][1], 0.12f, h, 0.12f, cp[c][2], cp[c][3], cp[c][4], 0.95f, 0.40f);
    }

    /* 8 Dynamic Queue HWM bars along PL Profiler front edge */
    for (int q = 0; q < 8; ++q) {
        float pct = st->q_hwm_pct[q] * 0.01f;
        if (pct < 0.04f) pct = 0.04f;
        if (pct > 1.0f) pct = 1.0f;
        float h = 0.06f + pct * 0.48f;
        float cr = pct > 0.8f ? 0.96f : pct > 0.5f ? 0.96f : 0.22f;
        float cg = pct > 0.8f ? 0.25f : pct > 0.5f ? 0.62f : 0.74f;
        float cb = pct > 0.8f ? 0.37f : pct > 0.5f ? 0.04f : 0.97f;
        draw_box(vp, -1.62f + (float)q * 0.20f, 0.09f + h * 0.5f, 0.42f, 0.10f, h, 0.10f, cr, cg, cb, 0.96f, 0.45f);
    }

    /* Upper Holographic Dynamic Logical Topology Deck */
    const float planeY = 2.02f;
    draw_box(vp, 0.0f, planeY - 0.12f, 0.0f, 5.5f, 0.025f, 3.1f, 0.04f, 0.42f, 0.62f, 0.12f, 0.35f);
    /* Deck perimeter border bars */
    draw_box(vp, 0.0f, planeY - 0.11f, -1.55f, 5.52f, 0.02f, 0.03f, 0.22f, 0.74f, 0.97f, 0.55f, 0.6f);
    draw_box(vp, 0.0f, planeY - 0.11f,  1.55f, 5.52f, 0.02f, 0.03f, 0.22f, 0.74f, 0.97f, 0.55f, 0.6f);
    draw_box(vp, -2.75f, planeY - 0.11f, 0.0f, 0.03f, 0.02f, 3.12f, 0.22f, 0.74f, 0.97f, 0.55f, 0.6f);
    draw_box(vp,  2.75f, planeY - 0.11f, 0.0f, 0.03f, 0.02f, 3.12f, 0.22f, 0.74f, 0.97f, 0.55f, 0.6f);

    /* Logical Nodes positioned cleanly with distinct silhouette per topology */
    float npos[16][3];
    uint32_t shown = st->active_nodes > 16 ? 16 : (st->active_nodes < 3 ? 3 : st->active_nodes);
    float h0[3]  = { -1.35f, planeY + 0.14f,  0.45f };
    float h32[3] = {  0.45f, planeY + 0.14f, -0.95f };
    float h48[3] = {  1.65f, planeY + 0.14f,  0.55f };

    if (st->topo_state == 2) {
        h0[0] = 0.0f; h0[1] = planeY + 0.30f; h0[2] = 0.0f;
    }

    for (uint32_t i = 0; i < shown; ++i) {
        if (st->topo_state == 4) { /* PIPELINE_DAISY: elevated 8-stage S-curve conveyor */
            float t = shown > 1 ? (float)i / (float)(shown - 1) : 0.5f;
            npos[i][0] = -2.35f + t * 4.70f;
            npos[i][1] = planeY + 0.08f + 0.24f * sinf(t * 3.14159f);
            npos[i][2] = 0.55f * sinf(t * 6.28318f);
        } else if (st->topo_state == 2 && i == 0) { /* STAR elevated central Hub */
            npos[i][0] = 0.0f; npos[i][1] = planeY + 0.30f; npos[i][2] = 0.0f;
        } else if (st->topo_state == 2) {
            float ang = (float)(i - 1) * (6.283185f / (float)(shown - 1));
            npos[i][0] = 2.08f * cosf(ang);
            npos[i][1] = planeY;
            npos[i][2] = 1.18f * sinf(ang);
        } else {
            float ang = (float)i * (6.283185f / (float)shown);
            npos[i][0] = 1.98f * cosf(ang);
            npos[i][1] = planeY - 0.02f;
            npos[i][2] = 1.08f * sinf(ang);
        }
        int is_r0 = (i >= 8 && i < 12);
        int is_r1 = (i >= 12);
        int is_pipe_fault_node = (st->topo_state == 4 && r0_part_fault && i == 10);
        int is_fault_node = (is_r0 && r0_full_fault) || (is_r1 && r1_full_fault) || is_pipe_fault_node;
        int is_dim_node = (is_r0 && !r0_active && !r0_full_fault) || (is_r1 && !r1_active && !r1_full_fault);
        float cr = is_fault_node ? 0.96f : is_dim_node ? 0.30f : is_r1 ? 0.98f : is_r0 ? 0.96f : 0.13f;
        float cg = is_fault_node ? 0.20f : is_dim_node ? 0.33f : is_r1 ? 0.57f : is_r0 ? 0.62f : 0.83f;
        float cb = is_fault_node ? 0.30f : is_dim_node ? 0.38f : is_r1 ? 0.24f : is_r0 ? 0.04f : 0.93f;
        float na = is_fault_node ? 0.52f : is_dim_node ? 0.32f : 1.0f;
        float sz = (i == 0 && st->topo_state == 2) ? 0.28f : is_pipe_fault_node ? 0.20f : (i == 0 || i == 8 || i == 12) ? 0.18f : 0.12f;
        draw_box(vp, npos[i][0], npos[i][1], npos[i][2], sz, sz, sz, cr, cg, cb, na, is_dim_node ? 0.12f : 0.55f);
    }

    if (st->topo_state == 3 || st->topo_state == 5 || st->topo_state == 6) {
        /* Prominent triangle/mesh hub beacons aligned with active topology */
        draw_box(vp, h0[0],  h0[1],  h0[2],  0.25f, 0.25f, 0.25f, 0.13f, 0.83f, 0.93f, 1.0f, 0.68f);
        draw_box(vp, h32[0], h32[1], h32[2], 0.25f, 0.25f, 0.25f,
                 r0_full_fault ? 0.96f : r0_active ? 0.96f : 0.32f,
                 r0_full_fault ? 0.22f : r0_active ? 0.62f : 0.34f,
                 r0_full_fault ? 0.32f : r0_active ? 0.04f : 0.38f,
                 r0_full_fault ? 0.45f : r0_active ? 1.0f : 0.30f, r0_active ? 0.68f : 0.10f);
        draw_box(vp, h48[0], h48[1], h48[2], 0.25f, 0.25f, 0.25f,
                 r1_full_fault ? 0.96f : r1_active ? 0.98f : 0.32f,
                 r1_full_fault ? 0.22f : r1_active ? 0.57f : 0.34f,
                 r1_full_fault ? 0.32f : r1_active ? 0.24f : 0.38f,
                 r1_full_fault ? 0.45f : r1_active ? 1.0f : 0.30f, r1_active ? 0.68f : 0.10f);
    }

    glDisableVertexAttribArray((GLuint)g_a_pos);
    glDisableVertexAttribArray((GLuint)g_a_nrm);

    /* =================== PASS 2: DASHGFX PROJECTED 3D + 1080p HUD =================== */
    if (!g_gfx_ok) return;
    dash_gfx_begin(&g_gfx, width, height);

    /* 2A. Vertical optical affinity tethers (logical hubs -> physical silicon cores) */
    {
        float sx0, sy0, sx1, sy1;
        if (project_3d(vp, -0.38f, 0.08f, -0.72f, width, height, &sx0, &sy0) &&
            project_3d(vp, h0[0], h0[1], h0[2], width, height, &sx1, &sy1))
            dash_draw_line_dashed(&g_gfx, sx0, sy0, sx1, sy1, 1.4f, 6.0f, 5.0f, dash_hex(0x22D3EEu, 0.55f));
        if (project_3d(vp, 0.60f, 0.08f, -0.72f, width, height, &sx0, &sy0) &&
            project_3d(vp, h32[0], h32[1], h32[2], width, height, &sx1, &sy1))
            dash_draw_line_dashed(&g_gfx, sx0, sy0, sx1, sy1, 1.4f, 6.0f, 5.0f,
                                  r0_full_fault ? dash_hex(0xFF453Au, 0.35f) : r0_active ? dash_hex(0xF59E0Bu, 0.55f) : dash_hex(0x475569u, 0.25f));
        if (project_3d(vp, 1.58f, 0.08f, -0.72f, width, height, &sx0, &sy0) &&
            project_3d(vp, h48[0], h48[1], h48[2], width, height, &sx1, &sy1))
            dash_draw_line_dashed(&g_gfx, sx0, sy0, sx1, sy1, 1.4f, 6.0f, 5.0f,
                                  r1_full_fault ? dash_hex(0xFF453Au, 0.35f) : r1_active ? dash_hex(0xFB923Cu, 0.55f) : dash_hex(0x475569u, 0.25f));
    }

    /* 2B. Glowing Persistent OpenAMP Conduits + Directional Flow (UNI-SIMPLEX / BI-HALF / BI-FULL) */
    int star_mode = (st->topo_state == 2);
    int bi_full = (st->dir_mode == 2);
    int uni_sim = (st->dir_mode == 0);
    int ocm_on = r0_active && r1_active && !star_mode && !r0_full_fault && !r1_full_fault;
    draw_curve_3d_glow(vp, width, height, -0.38f, 0.08f, -0.50f,  0.60f, 0.08f,  0.40f, 0.42f, 2.2f,
                       r0_full_fault ? dash_hex(0x7F1D1Du, 0.45f) : r0_active ? dash_hex(0x22D3EEu, 0.92f) : dash_hex(0x475569u, 0.30f),
                       t_sec, r0_active ? (bi_full ? 2 : 1) : 0, 0.72f);
    if (bi_full && r0_active) {
        draw_curve_3d_glow(vp, width, height,  0.60f, 0.08f,  0.40f, -0.38f, 0.08f, -0.50f, 0.24f, 1.5f,
                           dash_hex(0x30D158u, 0.85f), t_sec + 0.4, 1, 0.78f);
    }
    draw_curve_3d_glow(vp, width, height, -0.28f, 0.08f, -0.50f,  1.58f, 0.08f,  0.40f, 0.58f, 2.4f,
                       r1_full_fault ? dash_hex(0x7F1D1Du, 0.45f) : r1_active ? dash_hex(0xFB923Cu, 0.94f) : dash_hex(0x475569u, 0.30f),
                       t_sec + 0.3, r1_active ? (bi_full ? 2 : 1) : 0, uni_sim ? 0.92f : 0.65f);
    draw_curve_3d_glow(vp, width, height,  0.76f, 0.08f, -0.68f,  1.42f, 0.08f, -0.68f, 0.32f, 2.0f,
                       ocm_on ? dash_hex(0x14B8A6u, 0.92f) : dash_hex(0x475569u, 0.30f),
                       t_sec + 0.6, ocm_on ? (bi_full ? 2 : 1) : 0, 0.85f);

    /* 2C. Glowing Logical Topology Routing Arcs + Crimson Fault X-Cross */
    if (st->topo_state == 6 || r0_full_fault) {
        draw_curve_3d_glow(vp, width, height, h0[0], h0[1], h0[2], h48[0], h48[1], h48[2], 0.34f, 3.2f, dash_hex(0xFF453Au, 0.98f), t_sec, 2, 0.90f);
        draw_curve_3d_glow(vp, width, height, h48[0], h48[1], h48[2], h0[0], h0[1], h0[2], 0.12f, 2.8f, dash_hex(0x30D158u, 0.95f), t_sec + 0.5, 2, 0.90f);
        float fx, fy;
        if (project_3d(vp, 0.60f, 0.12f, -0.72f, width, height, &fx, &fy)) {
            dash_draw_line(&g_gfx, fx - 26, fy - 18, fx + 26, fy + 18, 4.0f, dash_hex(0xFF453Au, 0.95f));
            dash_draw_line(&g_gfx, fx - 26, fy + 18, fx + 26, fy - 18, 4.0f, dash_hex(0xFF453Au, 0.95f));
        }
        if (project_3d(vp, h32[0], h32[1], h32[2], width, height, &fx, &fy)) {
            dash_draw_line(&g_gfx, fx - 28, fy - 22, fx + 28, fy + 22, 4.5f, dash_hex(0xFF453Au, 0.95f));
            dash_draw_line(&g_gfx, fx - 28, fy + 22, fx + 28, fy - 22, 4.5f, dash_hex(0xFF453Au, 0.95f));
        }
    } else if (r1_full_fault) {
        draw_curve_3d_glow(vp, width, height, h0[0], h0[1], h0[2], h32[0], h32[1], h32[2], 0.28f, 3.2f, dash_hex(0xFF453Au, 0.98f), t_sec, 2, 0.90f);
        draw_curve_3d_glow(vp, width, height, h32[0], h32[1], h32[2], h0[0], h0[1], h0[2], 0.12f, 2.8f, dash_hex(0x30D158u, 0.95f), t_sec + 0.5, 2, 0.90f);
        float fx, fy;
        if (project_3d(vp, 1.58f, 0.12f, -0.72f, width, height, &fx, &fy)) {
            dash_draw_line(&g_gfx, fx - 26, fy - 18, fx + 26, fy + 18, 4.0f, dash_hex(0xFF453Au, 0.95f));
            dash_draw_line(&g_gfx, fx - 26, fy + 18, fx + 26, fy - 18, 4.0f, dash_hex(0xFF453Au, 0.95f));
        }
        if (project_3d(vp, h48[0], h48[1], h48[2], width, height, &fx, &fy)) {
            dash_draw_line(&g_gfx, fx - 28, fy - 22, fx + 28, fy + 22, 4.5f, dash_hex(0xFF453Au, 0.95f));
            dash_draw_line(&g_gfx, fx - 28, fy + 22, fx + 28, fy - 22, 4.5f, dash_hex(0xFF453Au, 0.95f));
        }
    } else if (st->topo_state == 4) {
        uint32_t fidx = (r0_part_fault && shown > 12) ? 10U : 999U;
        for (uint32_t i = 0; i + 1 < shown; ++i) {
            if (i + 1 == fidx && i + 2 < shown) {
                /* Bypass arc skipping faulted pipeline node (e.g., Node 34 -> 35) */
                draw_curve_3d_glow(vp, width, height, npos[i][0], npos[i][1], npos[i][2],
                                   npos[i+2][0], npos[i+2][1], npos[i+2][2], 0.44f, 3.0f, dash_hex(0xFF9F0Au, 0.96f), t_sec, 2, 0.88f);
                float fx, fy;
                if (project_3d(vp, npos[fidx][0], npos[fidx][1], npos[fidx][2], width, height, &fx, &fy)) {
                    dash_draw_line(&g_gfx, fx - 12, fy - 12, fx + 12, fy + 12, 3.0f, dash_hex(0xFF453Au, 0.95f));
                    dash_draw_line(&g_gfx, fx - 12, fy + 12, fx + 12, fy - 12, 3.0f, dash_hex(0xFF453Au, 0.95f));
                }
                ++i;
            } else {
                draw_curve_3d_glow(vp, width, height, npos[i][0], npos[i][1], npos[i][2],
                                   npos[i+1][0], npos[i+1][1], npos[i+1][2], 0.14f, 2.4f, dash_hex(0xBF5AF2u, 0.90f), t_sec, (i % 3 == 0) ? 1 : 0, 0.78f);
            }
        }
    } else if (st->topo_state == 2) {
        for (uint32_t i = 1; i < shown && i <= 12; ++i) {
            DashColor sc = (i >= 12) ? dash_hex(0xFB923Cu, 0.78f) : (i >= 8) ? dash_hex(0xF59E0Bu, 0.78f) : dash_hex(0x22D3EEu, 0.78f);
            draw_curve_3d_glow(vp, width, height, npos[0][0], npos[0][1], npos[0][2],
                               npos[i][0], npos[i][1], npos[i][2], 0.16f, 2.0f, sc, t_sec, (i % 2 == 0) ? 1 : 0, 0.80f);
        }
    } else if (st->topo_state == 5) {
        if (r0_active) draw_curve_3d_glow(vp, width, height, h0[0], h0[1], h0[2], h32[0], h32[1], h32[2], 0.24f, 2.8f, dash_hex(0x22D3EEu, 0.95f), t_sec, 2, 0.85f);
        if (r1_active) draw_curve_3d_glow(vp, width, height, h0[0], h0[1], h0[2], h48[0], h48[1], h48[2], 0.28f, 2.8f, dash_hex(0xFB923Cu, 0.95f), t_sec + 0.2, 2, 0.85f);
        if (r0_active && r1_active) draw_curve_3d_glow(vp, width, height, h32[0], h32[1], h32[2], h48[0], h48[1], h48[2], 0.20f, 2.4f, dash_hex(0x14B8A6u, 0.90f), t_sec + 0.5, 1, 0.85f);
    } else {
        draw_curve_3d_glow(vp, width, height, h0[0],  h0[1],  h0[2],  h32[0], h32[1], h32[2], 0.24f, 2.9f, dash_hex(0x22D3EEu, 0.95f), t_sec, 2, 0.80f);
        draw_curve_3d_glow(vp, width, height, h32[0], h32[1], h32[2], h48[0], h48[1], h48[2], 0.24f, 2.9f, dash_hex(0x14B8A6u, 0.95f), t_sec + 0.33, 2, 0.80f);
        draw_curve_3d_glow(vp, width, height, h48[0], h48[1], h48[2], h0[0],  h0[1],  h0[2],  0.34f, 2.9f, dash_hex(0xFB923Cu, 0.95f), t_sec + 0.66, 2, 0.80f);
    }

    /* 2D. Crisp 2D-Projected 3D Callout Labels */
    draw_callout_3d(vp, width, height, -1.36f, 0.10f, -0.72f, "A53 0-1", "Linux / UI", dash_hex(0x3B82F6u, 1.0f), -42.0f, -34.0f, 0);
    draw_callout_3d(vp, width, height, -0.38f, 0.10f, -0.72f, "A53 2-3", "RT Isolated", dash_hex(0x22D3EEu, 1.0f), 0.0f, -52.0f, 0);
    draw_callout_3d(vp, width, height,  0.60f, 0.10f, -0.72f,
                    r0_full_fault ? "R5F_0 [FAULT]" : r0_part_fault ? "R5F_0 [PART FAULT]" : "R5F_0",
                    r0_full_fault ? "Bypassed" : r0_part_fault ? "Node Bypass" : r0_active ? "TCM 381 MHz" : "Idle (Mask)",
                    (r0_full_fault || r0_part_fault) ? dash_hex(0xFF453Au, 1.0f) : r0_active ? dash_hex(0xF59E0Bu, 1.0f) : dash_hex(0x64748Bu, 1.0f),
                    0.0f, -26.0f, r0_full_fault || r0_part_fault);
    draw_callout_3d(vp, width, height,  1.58f, 0.10f, -0.72f,
                    r1_full_fault ? "R5F_1 [FAULT]" : r1_part_fault ? "R5F_1 [PART FAULT]" : "R5F_1",
                    r1_full_fault ? "Bypassed" : r1_part_fault ? "Node Bypass" : r1_active ? "TCM 381 MHz" : "Idle (Mask)",
                    (r1_full_fault || r1_part_fault) ? dash_hex(0xFF453Au, 1.0f) : r1_active ? dash_hex(0xFB923Cu, 1.0f) : dash_hex(0x64748Bu, 1.0f),
                    34.0f, -46.0f, r1_full_fault || r1_part_fault);
    draw_callout_3d(vp, width, height,  1.09f, 0.04f, -0.22f, "OCM Link 2", "0xFFFE0000 32K", dash_hex(0x14B8A6u, 1.0f), 42.0f, -6.0f, 0);
    draw_callout_3d(vp, width, height,  0.00f, 0.00f,  0.16f, "PS-PL AXI Bridge", "FPD/LPD 32b", dash_hex(0xFBBF24u, 1.0f), -12.0f, 22.0f, 0);
    draw_callout_3d(vp, width, height, -0.92f, 0.12f,  0.76f, "PL 200MHz Profiler", "0xA0010000 5ns", dash_hex(0xBF5AF2u, 1.0f), -48.0f, 44.0f, 0);
    draw_callout_3d(vp, width, height,  0.60f, 0.10f,  0.76f, "BRAM_CH0", "0xA0040000 32K", dash_hex(0x38BDF8u, 1.0f), -8.0f, 66.0f, 0);
    draw_callout_3d(vp, width, height,  1.58f, 0.10f,  0.76f, "BRAM_CH1", "0xA0050000 32K", dash_hex(0xFB923Cu, 1.0f), 34.0f, 44.0f, 0);
    draw_callout_3d(vp, width, height, -1.95f,-0.40f,  2.15f, "KRIA KV260 xck26", "Carrier + K26C SOM", dash_hex(0x2DD4BFu, 1.0f), 10.0f, 48.0f, 0);

    char ltitle[64], lsub[64];
    snprintf(ltitle, sizeof(ltitle), "LOGICAL: %s", topo_name_of(st->topo_state));
    snprintf(lsub, sizeof(lsub), "%u Nodes | %u OpenAMP Rebuilds", st->active_nodes, st->openamp_rebuilds);
    draw_callout_3d(vp, width, height, -2.05f, planeY + 0.14f, -1.48f, ltitle, lsub,
                    any_fault ? dash_hex(0xFF453Au, 1.0f) : dash_hex(0x38BDF8u, 1.0f), -44.0f, -42.0f, any_fault);
    if (st->topo_state != 4 && st->topo_state != 2) {
        draw_callout_3d(vp, width, height, h0[0], h0[1] + 0.08f, h0[2], "N0 A53 Hub", "Entry / Sink", dash_hex(0x22D3EEu, 1.0f), -68.0f, 34.0f, 0);
        draw_callout_3d(vp, width, height, h32[0], h32[1] + 0.12f, h32[2],
                        r0_full_fault ? "N32 R5F_0 FAULT" : r0_part_fault ? "N32 R5F_0 PART" : "N32 R5F_0",
                        r0_full_fault ? "Bypass -> N48" : r0_part_fault ? "Partial Fault" : r0_active ? "Router Hub" : "Idle (Mask)",
                        (r0_full_fault || r0_part_fault) ? dash_hex(0xFF453Au, 1.0f) : r0_active ? dash_hex(0xF59E0Bu, 1.0f) : dash_hex(0x64748Bu, 1.0f),
                        10.0f, -26.0f, r0_full_fault || r0_part_fault);
        draw_callout_3d(vp, width, height, h48[0], h48[1] + 0.12f, h48[2],
                        r1_full_fault ? "N48 R5F_1 FAULT" : r1_part_fault ? "N48 R5F_1 PART" : "N48 R5F_1",
                        r1_full_fault ? "Bypass -> N32" : r1_part_fault ? "Partial Fault" : r1_active ? "Router Hub" : "Idle (Mask)",
                        (r1_full_fault || r1_part_fault) ? dash_hex(0xFF453Au, 1.0f) : r1_active ? dash_hex(0xFB923Cu, 1.0f) : dash_hex(0x64748Bu, 1.0f),
                        38.0f, -26.0f, r1_full_fault || r1_part_fault);
    }

    /* 2E. Top Telemetry Header Bar */
    dash_draw_round_rect(&g_gfx, 16, 12, (float)width - 32, 54, 10, dash_hex(0x0B1324u, 0.90f));
    dash_draw_round_rect_outline(&g_gfx, 16, 12, (float)width - 32, 54, 10, 1.2f, dash_hex(0x38BDF8u, 0.28f));
    dash_draw_glow_dot(&g_gfx, 38, 39, 5.5f, 12.0f, st->is_silicon ? dash_hex(0x30D158u, 1.0f) : dash_hex(0xFF9F0Au, 1.0f));
    dash_draw_text(&g_gfx, 54, 21, 18.0f, dash_hex(0xF8FAFCu, 1.0f), "NEXUS-RT");
    dash_draw_text(&g_gfx, 158, 25, 11.5f, dash_hex(0x22D3EEu, 1.0f), "COUPLED 3D DIGITAL TWIN");
    dash_draw_text(&g_gfx, 54, 44, 10.5f, dash_hex(0x94A3B8u, 1.0f), "AMD/Xilinx Kria KV260  |  ZynqMP xck26  |  200 MHz AXI-Lite  |  Native Mali-400 MP2 HDMI");

    char pill[64];
    float px = (float)width - 28.0f;
    const float pill_h = 15.0f;
    const float pill_y = 29.0f;
    snprintf(pill, sizeof(pill), "%.1f C", st->temp_pl_c);
    px -= dash_draw_badge_right(&g_gfx, px, pill_y, pill_h, dash_hex(0xFF6961u, 1.0f), dash_hex(0x3B0E18u, 0.88f), pill) + 8.0f;
    snprintf(pill, sizeof(pill), "%.2f W", st->power_w);
    px -= dash_draw_badge_right(&g_gfx, px, pill_y, pill_h, dash_hex(0xFBBF24u, 1.0f), dash_hex(0x3B2A06u, 0.88f), pill) + 8.0f;
    snprintf(pill, sizeof(pill), "%u/64 NODES", st->active_nodes);
    px -= dash_draw_badge_right(&g_gfx, px, pill_y, pill_h, dash_hex(0xF59E0Bu, 1.0f), dash_hex(0x352205u, 0.88f), pill) + 8.0f;
    snprintf(pill, sizeof(pill), "EPOCH %u", st->topo_epoch);
    px -= dash_draw_badge_right(&g_gfx, px, pill_y, pill_h, dash_hex(0xBF5AF2u, 1.0f), dash_hex(0x291342u, 0.88f), pill) + 8.0f;
    snprintf(pill, sizeof(pill), "REBUILDS: %u", st->openamp_rebuilds);
    px -= dash_draw_badge_right(&g_gfx, px, pill_y, pill_h, dash_hex(0x30D158u, 1.0f), dash_hex(0x092E1Au, 0.88f), pill) + 8.0f;
    px -= dash_draw_badge_right(&g_gfx, px, pill_y, pill_h, dash_hex(0x22D3EEu, 1.0f), dash_hex(0x082D3Au, 0.88f), topo_name_of(st->topo_state)) + 8.0f;
    (void)dash_draw_badge_right(&g_gfx, px, pill_y, pill_h,
                                st->is_silicon ? dash_hex(0x30D158u, 1.0f) : dash_hex(0xFF9F0Au, 1.0f),
                                st->is_silicon ? dash_hex(0x092E1Au, 0.90f) : dash_hex(0x352205u, 0.90f),
                                st->is_silicon ? "KV260 SILICON" : "SIL TWIN");

    /* 2E-bis. Floating Top-Center Active Test Stage Banner */
    {
        float bw = 740.0f, bh = 42.0f, bx = ((float)width - bw) * 0.5f, by = 78.0f;
        DashColor acc = any_fault ? dash_hex(0xFF453Au, 1.0f) : dash_hex(0x22D3EEu, 1.0f);
        dash_draw_round_rect(&g_gfx, bx, by, bw, bh, 8.0f, any_fault ? dash_hex(0x380B16u, 0.92f) : dash_hex(0x071022u, 0.90f));
        dash_draw_round_rect_outline(&g_gfx, bx, by, bw, bh, 8.0f, 1.3f, dash_rgba_f(acc.r, acc.g, acc.b, 0.62f));
        char btag[32];
        if (st->test_total > 0) snprintf(btag, sizeof(btag), "TEST %u/%u", st->test_step, st->test_total);
        else snprintf(btag, sizeof(btag), "%s", topo_name_of(st->topo_state));
        dash_draw_badge(&g_gfx, bx + 10.0f, by + 9.0f, 13.0f, acc, dash_rgba_f(acc.r, acc.g, acc.b, 0.22f), btag);
        const char *bmsg = (st->test_banner[0] != '\0') ? st->test_banner : topo_name_of(st->topo_state);
        dash_draw_text(&g_gfx, bx + 132.0f, by + 11.0f, 13.5f, dash_hex(0xF8FAFCu, 1.0f), bmsg);
        char bmeta[48];
        snprintf(bmeta, sizeof(bmeta), "%u REB", st->openamp_rebuilds);
        dash_draw_text_right(&g_gfx, bx + bw - 12.0f, by + 12.0f, 11.5f, dash_hex(0x30D158u, 1.0f), bmeta);
        float pfrac = (st->test_total > 0) ? ((float)st->test_step / (float)st->test_total) : 1.0f;
        draw_bar(bx + 10.0f, by + bh - 7.0f, bw - 20.0f, 3.5f, pfrac, acc);

        /* Compact evaluation telemetry sub-bar below main test banner */
        static const char *os_lbls[3] = { "BareMetal", "FreeRTOS V10.6", "Linux" };
        static const char *thr_lbls[5] = { "1T-SPSC", "2T-SPSC", "4T-SPSC", "2T-MPSC", "4T-MPSC" };
        static const char *dir_lbls[3] = { "UNI-SIMPLEX", "BI-HALF", "BI-FULL" };
        static const char *bn_lbls[4] = { "A53-MMIO", "R5F-TCM", "OCM-L2", "PL-BRAM" };
        char eval_line[160], p999_s[24];
        fmt_lat(p999_s, sizeof(p999_s), st->rtt_p999_ns > 0 ? st->rtt_p999_ns : st->rtt_p99_ns);
        snprintf(eval_line, sizeof(eval_line), "OS: %s (%uT)   |   %s   |   %s   |   %u B   |   p99.9: %s   |   EDJP: %.1f uJ/msg   |   BN: %s (%.0f%%)",
                 os_lbls[st->exec_os_mode < 3 ? st->exec_os_mode : 0],
                 st->rtos_tasks > 0 ? st->rtos_tasks : 1,
                 thr_lbls[st->thread_mode < 5 ? st->thread_mode : 0],
                 dir_lbls[st->dir_mode < 3 ? st->dir_mode : 1],
                 st->payload_bytes > 0 ? st->payload_bytes : 96,
                 p999_s, st->edjp_uj_msg,
                 bn_lbls[st->bottleneck_id < 4 ? st->bottleneck_id : 0],
                 st->roofline_pct);
        dash_draw_round_rect(&g_gfx, bx, by + bh + 5.0f, bw, 22.0f, 5.0f, dash_hex(0x050C1Bu, 0.88f));
        dash_draw_round_rect_outline(&g_gfx, bx, by + bh + 5.0f, bw, 22.0f, 5.0f, 1.0f, dash_hex(0xBF5AF2u, 0.42f));
        dash_draw_text_center(&g_gfx, bx + bw * 0.5f, by + bh + 10.5f, 10.0f, dash_hex(0xE2E8F0u, 1.0f), eval_line);
    }

    /* 2F. Left Dock (x=16, w=312) */
    char buf[96];
    DashRect c1 = dash_draw_card(&g_gfx, (DashRect){ 16, 80, 312, 232 }, dash_hex(0x22D3EEu, 1.0f), "DYNAMIC TOPOLOGY FSM", "MEAS", "0 REB");
    dash_draw_text(&g_gfx, c1.x, c1.y + 4, 15.0f, dash_hex(0x22D3EEu, 1.0f), topo_name_of(st->topo_state));
    snprintf(buf, sizeof(buf), "Epoch: %u   |   Active: %u / 64 Nodes", st->topo_epoch, st->active_nodes);
    dash_draw_text(&g_gfx, c1.x, c1.y + 28, 11.5f, dash_hex(0xCBD5E1u, 1.0f), buf);
    if (st->hop_trace[4] != 0) {
        snprintf(buf, sizeof(buf), "Trace: [%u->%u->%u->%u->%u->%u]",
                 st->hop_trace[0], st->hop_trace[1], st->hop_trace[2],
                 st->hop_trace[3], st->hop_trace[4], st->hop_trace[5]);
    } else {
        snprintf(buf, sizeof(buf), "Trace: [%u -> %u -> %u -> %u]",
                 st->hop_trace[0], st->hop_trace[1], st->hop_trace[2], st->hop_trace[3]);
    }
    dash_draw_round_rect(&g_gfx, c1.x, c1.y + 52, c1.w, 26, 5, dash_hex(0x050A14u, 0.92f));
    dash_draw_round_rect_outline(&g_gfx, c1.x, c1.y + 52, c1.w, 26, 5, 1.0f, dash_hex(0xFBBF24u, 0.35f));
    dash_draw_text(&g_gfx, c1.x + 8, c1.y + 58, 11.5f, dash_hex(0xFDE68Au, 1.0f), buf);
    snprintf(buf, sizeof(buf), "Active Mask:  0x%016llx", (unsigned long long)st->active_mask);
    dash_draw_text(&g_gfx, c1.x, c1.y + 90, 10.5f, dash_hex(0x94A3B8u, 1.0f), buf);
    snprintf(buf, sizeof(buf), "Visited Mask: 0x%016llx", (unsigned long long)st->visited_mask);
    dash_draw_text(&g_gfx, c1.x, c1.y + 109, 10.5f, dash_hex(0x30D158u, 1.0f), buf);
    snprintf(buf, sizeof(buf), "Fault Mask:   0x%016llx", (unsigned long long)st->fault_mask);
    dash_draw_text(&g_gfx, c1.x, c1.y + 128, 10.5f, any_fault ? dash_hex(0xFF453Au, 1.0f) : dash_hex(0x94A3B8u, 1.0f), buf);
    dash_draw_rect(&g_gfx, c1.x, c1.y + 156, 10, 10, dash_hex(0x22D3EEu, 1.0f));
    dash_draw_text(&g_gfx, c1.x + 15, c1.y + 155, 10.5f, dash_hex(0xCBD5E1u, 1.0f), "A53 (0..31)");
    dash_draw_rect(&g_gfx, c1.x + 96, c1.y + 156, 10, 10, dash_hex(0xF59E0Bu, 1.0f));
    dash_draw_text(&g_gfx, c1.x + 111, c1.y + 155, 10.5f, dash_hex(0xCBD5E1u, 1.0f), "R5F_0 (32..47)");
    dash_draw_rect(&g_gfx, c1.x + 206, c1.y + 156, 10, 10, dash_hex(0xFB923Cu, 1.0f));
    dash_draw_text(&g_gfx, c1.x + 221, c1.y + 155, 10.5f, dash_hex(0xCBD5E1u, 1.0f), "R5F_1");

    DashRect c2 = dash_draw_card(&g_gfx, (DashRect){ 16, 326, 312, 240 }, dash_hex(0x30D158u, 1.0f), "VERIFIED KV260 SILICON", "EDA", "200 MHz");
    const char *specs[7][2] = {
        { "Timing (clk_pl_0)", "WNS +0.138 ns" },
        { "TNS / WPWS",        "0.000 / +1.000 ns" },
        { "PL LUTs / FFs",     "11,424 / 7,155" },
        { "BRAM36 / RAM64M8",  "16 (11.1%) / 40" },
        { "AXI Saturation Cap","65.9 k msg/s" },
        { "FreeRTOS CtxSw Max","345 / 470 ns" },
        { "Formal / xsim",     "88 Thm / 33-33" },
    };
    for (int i = 0; i < 7; ++i) {
        float yy = c2.y + 6.0f + (float)i * 25.0f;
        dash_draw_text(&g_gfx, c2.x, yy, 11.5f, dash_hex(0x94A3B8u, 1.0f), specs[i][0]);
        dash_draw_text_right(&g_gfx, c2.x + c2.w, yy, 11.5f, dash_hex(0xE2E8F0u, 1.0f), specs[i][1]);
    }

    DashRect c3 = dash_draw_card(&g_gfx, (DashRect){ 16, 580, 312, 160 }, dash_hex(0xFBBF24u, 1.0f), "BOARD POWER & RT HEALTH", "HW", "LIVE");
    snprintf(buf, sizeof(buf), "%.2f W", st->power_w);
    dash_draw_text(&g_gfx, c3.x, c3.y + 8, 11.5f, dash_hex(0x94A3B8u, 1.0f), "INA260 Board Power");
    dash_draw_text_right(&g_gfx, c3.x + c3.w, c3.y + 6, 15.0f, dash_hex(0xFBBF24u, 1.0f), buf);
    snprintf(buf, sizeof(buf), "%.1f C", st->temp_pl_c);
    dash_draw_text(&g_gfx, c3.x, c3.y + 38, 11.5f, dash_hex(0x94A3B8u, 1.0f), "AMS PL Die Temp");
    dash_draw_text_right(&g_gfx, c3.x + c3.w, c3.y + 36, 15.0f, dash_hex(0xFF6961u, 1.0f), buf);
    snprintf(buf, sizeof(buf), "%u / %u", st->ctx_sw_r5f0, st->ctx_sw_r5f1);
    dash_draw_text(&g_gfx, c3.x, c3.y + 70, 11.5f, dash_hex(0x94A3B8u, 1.0f), "CtxSw R5F_0 / R5F_1");
    dash_draw_text_right(&g_gfx, c3.x + c3.w, c3.y + 70, 12.0f, dash_hex(0xE2E8F0u, 1.0f), buf);
    snprintf(buf, sizeof(buf), "%u Hz", st->rate_hz);
    dash_draw_text(&g_gfx, c3.x, c3.y + 96, 11.5f, dash_hex(0x94A3B8u, 1.0f), "Target Msg Rate");
    dash_draw_text_right(&g_gfx, c3.x + c3.w, c3.y + 96, 12.0f, dash_hex(0x22D3EEu, 1.0f), buf);

    DashRect c4 = dash_draw_card(&g_gfx, (DashRect){ 16, 754, 312, 224 }, dash_hex(0xFF9F0Au, 1.0f), "SATURATION SWEEP", "LIVE", st->sweep_len > 0 ? "p99 us" : "WAIT");
    dash_draw_round_rect(&g_gfx, c4.x, c4.y + 2, c4.w, c4.h - 24, 5, dash_hex(0x040912u, 0.96f));
    if (st->sweep_len >= 2) {
        float max_r = 1.0f, max_p = 1.0f;
        for (uint32_t i = 0; i < st->sweep_len; ++i) {
            if ((float)st->sweep_rate_khz[i] > max_r) max_r = (float)st->sweep_rate_khz[i];
            if (st->sweep_p99_us[i] > max_p) max_p = st->sweep_p99_us[i];
        }
        float sxs[8], sys[8];
        float pw = c4.w - 20.0f, ph = c4.h - 46.0f;
        for (uint32_t i = 0; i < st->sweep_len; ++i) {
            sxs[i] = c4.x + 10.0f + ((float)st->sweep_rate_khz[i] / max_r) * pw;
            sys[i] = c4.y + c4.h - 32.0f - (st->sweep_p99_us[i] / max_p) * ph;
        }
        dash_draw_polyline_glow(&g_gfx, sxs, sys, (int)st->sweep_len, 2.2f, dash_hex(0xFF453Au, 0.95f));
        for (uint32_t i = 0; i < st->sweep_len; ++i) {
            dash_draw_glow_dot(&g_gfx, sxs[i], sys[i], 3.2f, 7.0f, dash_hex(0x22D3EEu, 1.0f));
        }
        snprintf(buf, sizeof(buf), "p99 max: %.1f us  (%u pts)", max_p, st->sweep_len);
        dash_draw_text(&g_gfx, c4.x + 8.0f, c4.y + 8.0f, 10.5f, dash_hex(0xFDE68Au, 1.0f), buf);
        snprintf(buf, sizeof(buf), "%u kHz", st->sweep_rate_khz[0]);
        dash_draw_text(&g_gfx, c4.x + 4.0f, c4.y + c4.h - 16.0f, 10.0f, dash_hex(0x94A3B8u, 1.0f), buf);
        snprintf(buf, sizeof(buf), "%.0f kHz", max_r);
        dash_draw_text_right(&g_gfx, c4.x + c4.w - 4.0f, c4.y + c4.h - 16.0f, 10.0f, dash_hex(0x94A3B8u, 1.0f), buf);
    } else {
        uint32_t sw_tot = st->test_total > 0 ? st->test_total : 36U;
        snprintf(buf, sizeof(buf), "Waiting for Final Sweep (%u/%u)", sw_tot, sw_tot);
        dash_draw_text_center(&g_gfx, c4.x + c4.w * 0.5f, c4.y + c4.h * 0.45f, 11.0f, dash_hex(0x64748Bu, 1.0f), buf);
    }

    /* 2G. Right Dock (x=1592, w=312) */
    float rx = (float)width - 328.0f;
    DashRect r1 = dash_draw_card(&g_gfx, (DashRect){ rx, 80, 312, 168 }, dash_hex(0xBF5AF2u, 1.0f), "200 MHz AXI-LITE PROFILER", "5 ns", "HW");
    char v1[32], v2[32], v3[32], v4[32];
    fmt_lat(v1, sizeof(v1), st->rtt_p50_ns);
    fmt_lat(v2, sizeof(v2), st->rtt_p99_ns);
    fmt_lat(v3, sizeof(v3), st->jitter_ewma_ns);
    fmt_lat(v4, sizeof(v4), st->jitter_max_ns);
    float kw = (r1.w - 8.0f) * 0.5f;
    dash_draw_round_rect(&g_gfx, r1.x, r1.y + 4, kw, 50, 6, dash_hex(0x050A14u, 0.9f));
    dash_draw_text(&g_gfx, r1.x + 8, r1.y + 10, 10.0f, dash_hex(0x94A3B8u, 1.0f), "RTT p50");
    dash_draw_text(&g_gfx, r1.x + 8, r1.y + 28, 16.0f, dash_hex(0x22D3EEu, 1.0f), v1);
    dash_draw_round_rect(&g_gfx, r1.x + kw + 8, r1.y + 4, kw, 50, 6, dash_hex(0x050A14u, 0.9f));
    dash_draw_text(&g_gfx, r1.x + kw + 16, r1.y + 10, 10.0f, dash_hex(0x94A3B8u, 1.0f), "RTT p99");
    dash_draw_text(&g_gfx, r1.x + kw + 16, r1.y + 28, 16.0f, dash_hex(0x38BDF8u, 1.0f), v2);
    dash_draw_round_rect(&g_gfx, r1.x, r1.y + 62, kw, 50, 6, dash_hex(0x050A14u, 0.9f));
    dash_draw_text(&g_gfx, r1.x + 8, r1.y + 68, 10.0f, dash_hex(0x94A3B8u, 1.0f), "JITTER EWMA");
    dash_draw_text(&g_gfx, r1.x + 8, r1.y + 86, 15.0f, dash_hex(0x30D158u, 1.0f), v3);
    dash_draw_round_rect(&g_gfx, r1.x + kw + 8, r1.y + 62, kw, 50, 6, dash_hex(0x050A14u, 0.9f));
    dash_draw_text(&g_gfx, r1.x + kw + 16, r1.y + 68, 10.0f, dash_hex(0x94A3B8u, 1.0f), "JITTER MAX");
    dash_draw_text(&g_gfx, r1.x + kw + 16, r1.y + 86, 15.0f, dash_hex(0xFF9F0Au, 1.0f), v4);

    DashRect r2 = dash_draw_card(&g_gfx, (DashRect){ rx, 262, 312, 198 }, dash_hex(0x22D3EEu, 1.0f), "CPU LOAD", "LIVE", "6 CORES");
    const char *cnames[6] = { "A53-0", "A53-1", "A53-2", "A53-3", "R5F-0", "R5F-1" };
    const DashColor ccols[6] = {
        dash_hex(0x3B82F6u, 1.0f), dash_hex(0x3B82F6u, 1.0f),
        dash_hex(0x22D3EEu, 1.0f), dash_hex(0x22D3EEu, 1.0f),
        dash_hex(0xF59E0Bu, 1.0f), dash_hex(0xFB923Cu, 1.0f),
    };
    for (int i = 0; i < 6; ++i) {
        float yy = r2.y + 6.0f + (float)i * 25.0f;
        dash_draw_text(&g_gfx, r2.x, yy, 11.0f, dash_hex(0xCBD5E1u, 1.0f), cnames[i]);
        draw_bar(r2.x + 56.0f, yy + 3.0f, r2.w - 102.0f, 8.0f, st->cpu_pct[i] * 0.01f, ccols[i]);
        snprintf(buf, sizeof(buf), "%.0f%%", st->cpu_pct[i]);
        dash_draw_text_right(&g_gfx, r2.x + r2.w, yy, 11.0f, dash_hex(0xE2E8F0u, 1.0f), buf);
    }

    DashRect r3 = dash_draw_card(&g_gfx, (DashRect){ rx, 474, 312, 178 }, dash_hex(0x38BDF8u, 1.0f), "QUEUE HWM (8 TRACKERS)", "VRING", "32 SLOT");
    const char *qnames[8] = { "A53->R0", "R0->A53", "A53->R1", "R1->A53", "R0->R1", "R1->R0", "R0 Pool", "R1 Pool" };
    for (int q = 0; q < 8; ++q) {
        int col_i = q & 1, row_i = q >> 1;
        float qx = r3.x + (float)col_i * (r3.w * 0.5f + 5.0f);
        float qw = r3.w * 0.5f - 6.0f;
        float qy = r3.y + 4.0f + (float)row_i * 33.0f;
        float pct = st->q_hwm_pct[q];
        DashColor qc = pct > 80.0f ? dash_hex(0xFF453Au, 1.0f) : pct > 50.0f ? dash_hex(0xF59E0Bu, 1.0f) : dash_hex(0x22D3EEu, 1.0f);
        dash_draw_text(&g_gfx, qx, qy, 10.5f, dash_hex(0xCBD5E1u, 1.0f), qnames[q]);
        snprintf(buf, sizeof(buf), "%.0f%%", pct);
        dash_draw_text_right(&g_gfx, qx + qw, qy, 10.5f, qc, buf);
        draw_bar(qx, qy + 16.0f, qw, 6.0f, pct * 0.01f, qc);
    }

    DashRect r4 = dash_draw_card(&g_gfx, (DashRect){ rx, 666, 312, 200 }, dash_hex(0xBF5AF2u, 1.0f), "PL LATENCY HISTOGRAM", "32 BIN", "0..164us");
    dash_draw_round_rect(&g_gfx, r4.x, r4.y + 2, r4.w, r4.h - 24, 5, dash_hex(0x040912u, 0.96f));
    uint32_t hmax = 1;
    for (int b = 0; b < 32; ++b) if (st->hist32[b] > hmax) hmax = st->hist32[b];
    float bw = (r4.w - 12.0f) / 32.0f;
    float plot_h = r4.h - 38.0f;
    for (int b = 0; b < 32; ++b) {
        float bh = ((float)st->hist32[b] / (float)hmax) * plot_h;
        if (bh < 2.0f && st->hist32[b] > 0) bh = 2.0f;
        DashColor hc = b > 24 ? dash_hex(0xFF453Au, 0.95f) : b > 16 ? dash_hex(0xF59E0Bu, 0.95f) : dash_hex(0x22D3EEu, 0.95f);
        if (bh > 0.5f) dash_draw_rect(&g_gfx, r4.x + 6.0f + (float)b * bw, r4.y + r4.h - 28.0f - bh, bw - 1.5f, bh, hc);
    }
    dash_draw_text(&g_gfx, r4.x + 4.0f, r4.y + r4.h - 16.0f, 10.0f, dash_hex(0x94A3B8u, 1.0f), "0 us");
    dash_draw_text_center(&g_gfx, r4.x + r4.w * 0.5f, r4.y + r4.h - 16.0f, 10.0f, dash_hex(0x94A3B8u, 1.0f), "82 us");
    dash_draw_text_right(&g_gfx, r4.x + r4.w - 4.0f, r4.y + r4.h - 16.0f, 10.0f, dash_hex(0x94A3B8u, 1.0f), "164 us");

    /* 2H. Bottom Footer Bar */
    dash_draw_round_rect(&g_gfx, 16, (float)height - 34, (float)width - 32, 24, 6, dash_hex(0x070D19u, 0.90f));
    dash_draw_round_rect_outline(&g_gfx, 16, (float)height - 34, (float)width - 32, 24, 6, 1.0f, dash_hex(0x38BDF8u, 0.22f));
    dash_draw_text(&g_gfx, 28, (float)height - 28, 10.5f, dash_hex(0x22D3EEu, 1.0f), "Native 1080p Arm Mali-400 MP2 DRM/KMS/GLES2  |  Pinned cpu0-1  |  Zero RT Interference on cpu2-3");
    dash_draw_text_right(&g_gfx, (float)width - 28, (float)height - 28, 10.5f, dash_hex(0x94A3B8u, 1.0f), "WebGL Control Cockpit: http://192.168.137.2:8095/  |  Persistent OpenAMP (0 Rebuilds)");

    dash_gfx_end(&g_gfx);
}

void nexus_twin_shutdown(void) {
    if (g_gfx_ok) { dash_gfx_cleanup(&g_gfx); g_gfx_ok = 0; }
    if (g_cube_vbo) glDeleteBuffers(1, &g_cube_vbo);
    if (g_cube_ibo) glDeleteBuffers(1, &g_cube_ibo);
    if (g_prog) glDeleteProgram(g_prog);
    g_cube_vbo = g_cube_ibo = g_prog = 0;
}
