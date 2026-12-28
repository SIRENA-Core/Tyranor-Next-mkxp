/*
 * Minimal mkxp-z SDL2 Android backend probe.
 *
 * This program is not a product host. It verifies the independent SDL2
 * backend (org.libsdl.mkxp + libSDL2_mkxp.so) by drawing GLES2 shapes and
 * bitmap text, reporting key/gamepad events, generating a 440 Hz test tone,
 * logging pause/resume transitions, and rebuilding GL resources on
 * SDL_RENDER_DEVICE_RESET.
 *
 * Entry-point rule: Java's org.libsdl.mkxp.SDLActivity/SDLMain calls
 * nativeRunMain() once, which dlopen()s libsdl2_probe.so and invokes the
 * exported SDL_main symbol. This file has no JNI_OnLoad and no constructor
 * that starts SDL; SDL_main is compiled through SDL.h's Android main macro.
 * A defensive one-shot guard logs and refuses a second SDL_main call.
 */

#include <SDL.h>

#include <GLES2/gl2.h>
#include <android/log.h>

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PROBE_LOG_TAG "mkxp-sdl2-probe"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, PROBE_LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, PROBE_LOG_TAG, __VA_ARGS__)

#define PROBE_MAX_CONTROLLERS 8
#define PROBE_MAX_VERTICES 8192
#define PROBE_ATLAS_COLS 16
#define PROBE_ATLAS_ROWS 8
#define PROBE_GLYPH_W 5
#define PROBE_GLYPH_H 7
#define PROBE_CELL_W 6
#define PROBE_CELL_H 8
#define PROBE_ATLAS_W (PROBE_ATLAS_COLS * PROBE_CELL_W)
#define PROBE_ATLAS_H (PROBE_ATLAS_ROWS * PROBE_CELL_H)

/* 5x7 ASCII bitmap font. Only the probe's uppercase/digit/punctuation subset
 * is populated; lowercase is folded to uppercase before lookup. */
static const uint8_t FONT5X7[128][PROBE_GLYPH_H] = {
    [' '] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    ['!'] = {0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04},
    ['%'] = {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03},
    ['('] = {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02},
    [')'] = {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08},
    ['*'] = {0x00, 0x04, 0x15, 0x0E, 0x15, 0x04, 0x00},
    ['+'] = {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00},
    [','] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x08},
    ['-'] = {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00},
    ['.'] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04},
    ['/'] = {0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10},
    ['0'] = {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E},
    ['1'] = {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},
    ['2'] = {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F},
    ['3'] = {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E},
    ['4'] = {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02},
    ['5'] = {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},
    ['6'] = {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E},
    ['7'] = {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},
    ['8'] = {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E},
    ['9'] = {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C},
    [':'] = {0x00, 0x04, 0x00, 0x00, 0x00, 0x04, 0x00},
    ['<'] = {0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02},
    ['='] = {0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00},
    ['>'] = {0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08},
    ['?'] = {0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04},
    ['['] = {0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E},
    [']'] = {0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E},
    ['_'] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F},
    ['A'] = {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},
    ['B'] = {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E},
    ['C'] = {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E},
    ['D'] = {0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E},
    ['E'] = {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F},
    ['F'] = {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10},
    ['G'] = {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0E},
    ['H'] = {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},
    ['I'] = {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E},
    ['J'] = {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C},
    ['K'] = {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11},
    ['L'] = {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F},
    ['M'] = {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11},
    ['N'] = {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11},
    ['O'] = {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E},
    ['P'] = {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10},
    ['Q'] = {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D},
    ['R'] = {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11},
    ['S'] = {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E},
    ['T'] = {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04},
    ['U'] = {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E},
    ['V'] = {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04},
    ['W'] = {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A},
    ['X'] = {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11},
    ['Y'] = {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04},
    ['Z'] = {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F},
};

typedef struct {
    float x, y;
    float u, v;
    float r, g, b, a;
} Vertex;

typedef struct {
    GLuint program;
    GLuint vbo;
    GLuint texture;
    GLint attr_pos;
    GLint attr_uv;
    GLint attr_color;
    GLint uniform_viewport;
    GLint uniform_tex;
    GLint uniform_textured;
    int width;
    int height;
    int ready;
} Renderer;

static Vertex g_vertices[PROBE_MAX_VERTICES];
static int g_vertex_count;
static int g_shape_vertex_count;

static Renderer g_renderer;

static const char *const VERTEX_SHADER =
    "attribute vec2 a_pos;\n"
    "attribute vec2 a_uv;\n"
    "attribute vec4 a_color;\n"
    "uniform vec2 u_viewport;\n"
    "varying vec2 v_uv;\n"
    "varying vec4 v_color;\n"
    "void main() {\n"
    "    vec2 ndc = vec2(a_pos.x / u_viewport.x * 2.0 - 1.0,\n"
    "                    1.0 - a_pos.y / u_viewport.y * 2.0);\n"
    "    gl_Position = vec4(ndc, 0.0, 1.0);\n"
    "    v_uv = a_uv;\n"
    "    v_color = a_color;\n"
    "}\n";

static const char *const FRAGMENT_SHADER =
    "precision mediump float;\n"
    "varying vec2 v_uv;\n"
    "varying vec4 v_color;\n"
    "uniform sampler2D u_tex;\n"
    "uniform float u_textured;\n"
    "void main() {\n"
    "    vec4 t = texture2D(u_tex, v_uv);\n"
    "    float alpha = mix(1.0, t.a, u_textured);\n"
    "    gl_FragColor = vec4(v_color.rgb, v_color.a * alpha);\n"
    "}\n";

static GLuint compile_shader(GLenum type, const char *source) {
    GLuint shader = glCreateShader(type);
    if (shader == 0) {
        LOGE("glCreateShader(%u) failed", (unsigned)type);
        return 0;
    }
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok != GL_TRUE) {
        char log[1024];
        GLsizei len = 0;
        glGetShaderInfoLog(shader, (GLsizei)sizeof(log), &len, log);
        LOGE("shader compile failed: %.*s", (int)len, log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

static void build_font_atlas(uint8_t *atlas) {
    memset(atlas, 0, PROBE_ATLAS_W * PROBE_ATLAS_H * 4);
    for (int ch = 0; ch < 128; ++ch) {
        int col = ch % PROBE_ATLAS_COLS;
        int row = ch / PROBE_ATLAS_COLS;
        int ox = col * PROBE_CELL_W;
        int oy = row * PROBE_CELL_H;
        for (int y = 0; y < PROBE_GLYPH_H; ++y) {
            uint8_t bits = FONT5X7[ch][y];
            for (int x = 0; x < PROBE_GLYPH_W; ++x) {
                if ((bits >> (PROBE_GLYPH_W - 1 - x)) & 1) {
                    size_t idx = ((size_t)(oy + y) * PROBE_ATLAS_W + (ox + x)) * 4;
                    atlas[idx + 0] = 255;
                    atlas[idx + 1] = 255;
                    atlas[idx + 2] = 255;
                    atlas[idx + 3] = 255;
                }
            }
        }
    }
}

static void renderer_destroy(void) {
    if (g_renderer.vbo) {
        glDeleteBuffers(1, &g_renderer.vbo);
        g_renderer.vbo = 0;
    }
    if (g_renderer.texture) {
        glDeleteTextures(1, &g_renderer.texture);
        g_renderer.texture = 0;
    }
    if (g_renderer.program) {
        glDeleteProgram(g_renderer.program);
        g_renderer.program = 0;
    }
    g_renderer.ready = 0;
    g_renderer.width = 0;
    g_renderer.height = 0;
}

static int renderer_init(int width, int height) {
    renderer_destroy();
    memset(&g_renderer, 0, sizeof(g_renderer));

    GLuint vs = compile_shader(GL_VERTEX_SHADER, VERTEX_SHADER);
    if (!vs) {
        return -1;
    }
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, FRAGMENT_SHADER);
    if (!fs) {
        glDeleteShader(vs);
        return -1;
    }

    GLuint program = glCreateProgram();
    if (!program) {
        LOGE("glCreateProgram failed");
        glDeleteShader(vs);
        glDeleteShader(fs);
        return -1;
    }
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glBindAttribLocation(program, 0, "a_pos");
    glBindAttribLocation(program, 1, "a_uv");
    glBindAttribLocation(program, 2, "a_color");
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);

    GLint linked = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (linked != GL_TRUE) {
        char log[1024];
        GLsizei len = 0;
        glGetProgramInfoLog(program, (GLsizei)sizeof(log), &len, log);
        LOGE("program link failed: %.*s", (int)len, log);
        glDeleteProgram(program);
        return -1;
    }

    g_renderer.program = program;
    g_renderer.attr_pos = glGetAttribLocation(program, "a_pos");
    g_renderer.attr_uv = glGetAttribLocation(program, "a_uv");
    g_renderer.attr_color = glGetAttribLocation(program, "a_color");
    g_renderer.uniform_viewport = glGetUniformLocation(program, "u_viewport");
    g_renderer.uniform_tex = glGetUniformLocation(program, "u_tex");
    g_renderer.uniform_textured = glGetUniformLocation(program, "u_textured");
    if (g_renderer.attr_pos < 0 || g_renderer.attr_uv < 0 || g_renderer.attr_color < 0 ||
        g_renderer.uniform_viewport < 0 || g_renderer.uniform_tex < 0 ||
        g_renderer.uniform_textured < 0) {
        LOGE("shader locations missing");
        renderer_destroy();
        return -1;
    }

    glGenBuffers(1, &g_renderer.vbo);
    glGenTextures(1, &g_renderer.texture);
    if (!g_renderer.vbo || !g_renderer.texture) {
        LOGE("failed to create GL buffer/texture");
        renderer_destroy();
        return -1;
    }

    uint8_t *atlas = (uint8_t *)malloc((size_t)PROBE_ATLAS_W * PROBE_ATLAS_H * 4);
    if (!atlas) {
        LOGE("font atlas allocation failed");
        renderer_destroy();
        return -1;
    }
    build_font_atlas(atlas);

    glBindTexture(GL_TEXTURE_2D, g_renderer.texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, PROBE_ATLAS_W, PROBE_ATLAS_H, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, atlas);
    free(atlas);

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glViewport(0, 0, width, height);

    g_renderer.width = width;
    g_renderer.height = height;
    g_renderer.ready = 1;

    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        LOGE("GL error after renderer_init: 0x%x", (unsigned)err);
        renderer_destroy();
        return -1;
    }
    LOGI("GL renderer ready: %dx%d", width, height);
    return 0;
}

static void add_vertex(float x, float y, float u, float v,
                       float r, float g, float b, float a) {
    if (g_vertex_count >= PROBE_MAX_VERTICES) {
        return;
    }
    Vertex *out = &g_vertices[g_vertex_count++];
    out->x = x;
    out->y = y;
    out->u = u;
    out->v = v;
    out->r = r;
    out->g = g;
    out->b = b;
    out->a = a;
}

static void add_triangle(float x0, float y0, float x1, float y1,
                         float x2, float y2, float r, float g, float b, float a) {
    add_vertex(x0, y0, 0.0f, 0.0f, r, g, b, a);
    add_vertex(x1, y1, 0.0f, 0.0f, r, g, b, a);
    add_vertex(x2, y2, 0.0f, 0.0f, r, g, b, a);
}

static void add_rect(float x, float y, float w, float h,
                     float r, float g, float b, float a) {
    add_vertex(x, y, 0.0f, 0.0f, r, g, b, a);
    add_vertex(x + w, y, 0.0f, 0.0f, r, g, b, a);
    add_vertex(x + w, y + h, 0.0f, 0.0f, r, g, b, a);
    add_vertex(x, y, 0.0f, 0.0f, r, g, b, a);
    add_vertex(x + w, y + h, 0.0f, 0.0f, r, g, b, a);
    add_vertex(x, y + h, 0.0f, 0.0f, r, g, b, a);
}

static char fold_ascii(char c) {
    if (c >= 'a' && c <= 'z') {
        return (char)(c - 'a' + 'A');
    }
    return c;
}

static void add_text(float x, float y, float scale, const char *text,
                     float r, float g, float b, float a) {
    float cursor = x;
    const float glyph_w = PROBE_GLYPH_W * scale;
    const float glyph_h = PROBE_GLYPH_H * scale;
    for (const char *p = text; *p; ++p) {
        char c = fold_ascii(*p);
        unsigned char uc = (unsigned char)c;
        if (uc >= 128) {
            uc = '?';
        }
        int col = uc % PROBE_ATLAS_COLS;
        int row = uc / PROBE_ATLAS_COLS;
        float u0 = (float)(col * PROBE_CELL_W) / (float)PROBE_ATLAS_W;
        float u1 = (float)(col * PROBE_CELL_W + PROBE_GLYPH_W) / (float)PROBE_ATLAS_W;
        float v0 = (float)(row * PROBE_CELL_H) / (float)PROBE_ATLAS_H;
        float v1 = (float)(row * PROBE_CELL_H + PROBE_GLYPH_H) / (float)PROBE_ATLAS_H;
        if (uc != ' ') {
            add_vertex(cursor, y, u0, v0, r, g, b, a);
            add_vertex(cursor + glyph_w, y, u1, v0, r, g, b, a);
            add_vertex(cursor + glyph_w, y + glyph_h, u1, v1, r, g, b, a);
            add_vertex(cursor, y, u0, v0, r, g, b, a);
            add_vertex(cursor + glyph_w, y + glyph_h, u1, v1, r, g, b, a);
            add_vertex(cursor, y + glyph_h, u0, v1, r, g, b, a);
        }
        cursor += PROBE_CELL_W * scale;
    }
}

static int renderer_draw(int width, int height) {
    if (!g_renderer.ready) {
        return -1;
    }
    if (width != g_renderer.width || height != g_renderer.height) {
        g_renderer.width = width;
        g_renderer.height = height;
        glViewport(0, 0, width, height);
    }
    if (g_vertex_count <= 0) {
        return 0;
    }

    glUseProgram(g_renderer.program);
    glUniform2f(g_renderer.uniform_viewport, (float)width, (float)height);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_renderer.texture);
    glUniform1i(g_renderer.uniform_tex, 0);

    glBindBuffer(GL_ARRAY_BUFFER, g_renderer.vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)g_vertex_count * sizeof(Vertex)),
                 g_vertices, GL_DYNAMIC_DRAW);

    glEnableVertexAttribArray((GLuint)g_renderer.attr_pos);
    glVertexAttribPointer((GLuint)g_renderer.attr_pos, 2, GL_FLOAT, GL_FALSE,
                          (GLsizei)sizeof(Vertex), (const void *)offsetof(Vertex, x));
    glEnableVertexAttribArray((GLuint)g_renderer.attr_uv);
    glVertexAttribPointer((GLuint)g_renderer.attr_uv, 2, GL_FLOAT, GL_FALSE,
                          (GLsizei)sizeof(Vertex), (const void *)offsetof(Vertex, u));
    glEnableVertexAttribArray((GLuint)g_renderer.attr_color);
    glVertexAttribPointer((GLuint)g_renderer.attr_color, 4, GL_FLOAT, GL_FALSE,
                          (GLsizei)sizeof(Vertex), (const void *)offsetof(Vertex, r));

    if (g_shape_vertex_count > 0) {
        glUniform1f(g_renderer.uniform_textured, 0.0f);
        glDrawArrays(GL_TRIANGLES, 0, g_shape_vertex_count);
    }
    if (g_vertex_count > g_shape_vertex_count) {
        glUniform1f(g_renderer.uniform_textured, 1.0f);
        glDrawArrays(GL_TRIANGLES, g_shape_vertex_count, g_vertex_count - g_shape_vertex_count);
    }
    return 0;
}

typedef struct {
    int running;
    int paused;
    int tone_enabled;
    int audio_ok;
    SDL_AudioDeviceID audio_dev;
    char audio_driver[32];
    char audio_error[160];
    int key_events;
    int pad_events;
    int axis_events;
    int pause_count;
    int resume_count;
    int reset_count;
    int resize_count;
    float move_x;
    float move_y;
    char last_event[96];
    SDL_GameController *controllers[PROBE_MAX_CONTROLLERS];
    int controller_count;
    Sint16 *tone_buf;
    int tone_frames;
    int tone_channels;
} ProbeState;

static void set_last_event(ProbeState *state, const char *text) {
    snprintf(state->last_event, sizeof(state->last_event), "%s", text);
}

static int open_controller(ProbeState *state, int device_index) {
    if (state->controller_count >= PROBE_MAX_CONTROLLERS) {
        return -1;
    }
    SDL_JoystickID device_instance = SDL_JoystickGetDeviceInstanceID(device_index);
    if (device_instance >= 0) {
        for (int i = 0; i < state->controller_count; ++i) {
            SDL_Joystick *existing = SDL_GameControllerGetJoystick(state->controllers[i]);
            if (existing && SDL_JoystickInstanceID(existing) == device_instance) {
                return 0;
            }
        }
    }
    SDL_GameController *gc = SDL_GameControllerOpen(device_index);
    if (!gc) {
        LOGE("SDL_GameControllerOpen(%d) failed: %s", device_index, SDL_GetError());
        return -1;
    }
    state->controllers[state->controller_count++] = gc;
    const char *name = SDL_GameControllerName(gc);
    LOGI("controller opened index=%d name=%s count=%d", device_index,
         name ? name : "?", state->controller_count);
    snprintf(state->last_event, sizeof(state->last_event), "PAD OPEN %s",
             name ? name : "?");
    return 0;
}

static void close_controller(ProbeState *state, Sint32 instance_id) {
    for (int i = 0; i < state->controller_count; ++i) {
        SDL_Joystick *joy = SDL_GameControllerGetJoystick(state->controllers[i]);
        SDL_JoystickID id = joy ? SDL_JoystickInstanceID(joy) : -1;
        if (id == instance_id) {
            SDL_GameControllerClose(state->controllers[i]);
            state->controllers[i] = state->controllers[state->controller_count - 1];
            state->controller_count--;
            LOGI("controller removed instance=%d count=%d", (int)instance_id,
                 state->controller_count);
            set_last_event(state, "PAD REMOVED");
            return;
        }
    }
}

static void open_existing_controllers(ProbeState *state) {
    int count = SDL_NumJoysticks();
    for (int i = 0; i < count; ++i) {
        if (SDL_IsGameController(i)) {
            open_controller(state, i);
        }
    }
}

static void fill_tone_buffer(ProbeState *state, int sample_rate) {
    const double two_pi = 6.28318530717958647692;
    for (int i = 0; i < state->tone_frames; ++i) {
        double t = (double)i / (double)sample_rate;
        double sample = sin(two_pi * 440.0 * t) * 0.12;
        Sint16 value = (Sint16)(sample * 32767.0);
        for (int c = 0; c < state->tone_channels; ++c) {
            state->tone_buf[i * state->tone_channels + c] = value;
        }
    }
}

static int init_audio(ProbeState *state, const char *requested_driver) {
    if (requested_driver && requested_driver[0]) {
        SDL_setenv("SDL_AUDIODRIVER", requested_driver, 1);
    }
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        snprintf(state->audio_error, sizeof(state->audio_error), "%s", SDL_GetError());
        LOGE("audio init failed with driver '%s': %s",
             requested_driver ? requested_driver : "(default)", state->audio_error);
        unsetenv("SDL_AUDIODRIVER");
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
            snprintf(state->audio_error, sizeof(state->audio_error), "%s", SDL_GetError());
            LOGE("audio init fallback failed: %s", state->audio_error);
            return -1;
        }
    }

    const char *driver = SDL_GetCurrentAudioDriver();
    snprintf(state->audio_driver, sizeof(state->audio_driver), "%s",
             driver ? driver : "?");
    LOGI("audio subsystem initialized driver=%s", state->audio_driver);

    SDL_AudioSpec want;
    SDL_AudioSpec have;
    memset(&want, 0, sizeof(want));
    memset(&have, 0, sizeof(have));
    want.freq = 48000;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;

    SDL_AudioDeviceID dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (dev == 0) {
        snprintf(state->audio_error, sizeof(state->audio_error), "%s", SDL_GetError());
        LOGE("SDL_OpenAudioDevice failed: %s", state->audio_error);
        return -1;
    }
    LOGI("audio device opened driver=%s freq=%d format=0x%x channels=%d samples=%d",
         state->audio_driver, have.freq, (unsigned)have.format, have.channels,
         have.samples);

    if (have.format != AUDIO_S16SYS || have.channels < 1 || have.channels > 2 ||
        have.freq <= 0) {
        snprintf(state->audio_error, sizeof(state->audio_error),
                 "unexpected audio spec fmt=0x%x ch=%d freq=%d",
                 (unsigned)have.format, have.channels, have.freq);
        LOGE("unsupported audio spec: %s", state->audio_error);
        SDL_CloseAudioDevice(dev);
        return -1;
    }

    /* 100 ms at 440 Hz = 44 whole cycles, so queued chunks loop seamlessly. */
    state->tone_frames = have.freq / 10;
    if (state->tone_frames < 1) {
        state->tone_frames = 1;
    }
    state->tone_channels = have.channels;
    state->tone_buf = (Sint16 *)malloc((size_t)state->tone_frames *
                                       (size_t)state->tone_channels * sizeof(Sint16));
    if (!state->tone_buf) {
        snprintf(state->audio_error, sizeof(state->audio_error), "tone buffer allocation failed");
        SDL_CloseAudioDevice(dev);
        return -1;
    }
    fill_tone_buffer(state, have.freq);

    state->audio_dev = dev;
    state->audio_ok = 1;
    state->tone_enabled = 1;
    state->audio_error[0] = '\0';
    SDL_PauseAudioDevice(dev, 0);
    return 0;
}

static void update_drawable_size(ProbeState *state, SDL_Window *window,
                                 int *width, int *height) {
    int dw = 0;
    int dh = 0;
    SDL_GL_GetDrawableSize(window, &dw, &dh);
    if (dw <= 0 || dh <= 0) {
        int ww = 0;
        int wh = 0;
        SDL_GetWindowSize(window, &ww, &wh);
        dw = ww > 0 ? ww : 640;
        dh = wh > 0 ? wh : 360;
    }
    if (dw != *width || dh != *height) {
        *width = dw;
        *height = dh;
        state->resize_count++;
        LOGI("drawable size changed: %dx%d resize_count=%d", dw, dh,
             state->resize_count);
    }
}

static void render_frame(ProbeState *state, SDL_Window *window, int width, int height) {
    Uint32 ticks = SDL_GetTicks();
    float w = (float)width;
    float h = (float)height;
    float min_dim = w < h ? w : h;
    float scale = min_dim / 220.0f;
    if (scale < 2.0f) {
        scale = 2.0f;
    }
    if (scale > 6.0f) {
        scale = 6.0f;
    }
    float title_scale = scale * 1.5f;

    glViewport(0, 0, width, height);
    glClearColor(0.04f, 0.06f, 0.11f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    g_vertex_count = 0;

    /* Shapes: top banner, moving square, diamond, and progress bar. */
    add_rect(0.0f, 0.0f, w, h * 0.085f, 0.08f, 0.20f, 0.46f, 1.0f);
    add_rect(0.0f, h * 0.085f, w, 3.0f, 0.20f, 0.72f, 1.0f, 1.0f);

    float box = min_dim * 0.14f;
    if (box < 36.0f) {
        box = 36.0f;
    }
    if (box > 140.0f) {
        box = 140.0f;
    }
    float travel = w - box - 24.0f;
    if (travel < 1.0f) {
        travel = 1.0f;
    }
    float box_x = 12.0f + fmodf((float)ticks * 0.12f + state->move_x * 48.0f, travel);
    if (box_x < 12.0f) {
        box_x += travel;
    }
    float box_y = h * 0.74f + state->move_y * 24.0f;
    if (box_y < h * 0.62f) {
        box_y = h * 0.62f;
    }
    if (box_y + box > h - 16.0f) {
        box_y = h - box - 16.0f;
    }
    add_rect(box_x - 4.0f, box_y - 4.0f, box + 8.0f, box + 8.0f, 0.0f, 0.0f, 0.0f, 0.55f);
    if (state->tone_enabled) {
        add_rect(box_x, box_y, box, box, 0.15f, 0.85f, 0.75f, 1.0f);
    } else {
        add_rect(box_x, box_y, box, box, 0.95f, 0.45f, 0.15f, 1.0f);
    }
    add_rect(box_x + box * 0.25f, box_y + box * 0.25f, box * 0.5f, box * 0.5f,
             0.04f, 0.08f, 0.14f, 1.0f);

    float diamond_cx = w * 0.82f;
    float diamond_cy = h * 0.82f;
    float diamond_r = min_dim * 0.075f;
    if (diamond_r < 20.0f) {
        diamond_r = 20.0f;
    }
    if (diamond_r > 80.0f) {
        diamond_r = 80.0f;
    }
    add_triangle(diamond_cx, diamond_cy - diamond_r,
                 diamond_cx + diamond_r, diamond_cy,
                 diamond_cx, diamond_cy + diamond_r,
                 0.95f, 0.35f, 0.75f, 1.0f);
    add_triangle(diamond_cx, diamond_cy - diamond_r,
                 diamond_cx - diamond_r, diamond_cy,
                 diamond_cx, diamond_cy + diamond_r,
                 0.65f, 0.25f, 0.90f, 1.0f);

    float bar_w = w * 0.45f;
    float bar_x = w * 0.06f;
    float bar_y = h - 34.0f;
    float bar_frac = (float)((ticks % 5000u)) / 5000.0f;
    add_rect(bar_x, bar_y, bar_w, 14.0f, 0.15f, 0.18f, 0.25f, 1.0f);
    add_rect(bar_x, bar_y, bar_w * bar_frac, 14.0f, 0.25f, 0.95f, 0.35f, 1.0f);

    g_shape_vertex_count = g_vertex_count;

    /* Text overlay. */
    float tx = w * 0.04f;
    float ty = h * 0.13f;
    float line_h = scale * 10.5f;
    char line[160];
    char last_display[96];
    snprintf(last_display, sizeof(last_display), "%s",
             state->last_event[0] ? state->last_event : "NONE");

    add_text(tx, ty, title_scale, "MKXP-Z SDL2 PROBE", 0.92f, 0.97f, 1.0f, 1.0f);
    ty += title_scale * PROBE_GLYPH_H + scale * 5.0f;

    add_text(tx, ty, scale, "SDL 2.28.1 / LIB SDL2_MKXP.SO", 0.75f, 0.88f, 1.0f, 1.0f);
    ty += line_h;
    add_text(tx, ty, scale, "JAVA ORG.LIBSDL.MKXP / JNI", 0.75f, 0.88f, 1.0f, 1.0f);
    ty += line_h;

    snprintf(line, sizeof(line), "GLES2 %dX%d RESET %d", width, height,
             state->reset_count);
    add_text(tx, ty, scale, line, 0.85f, 0.95f, 0.85f, 1.0f);
    ty += line_h;

    if (state->audio_ok) {
        snprintf(line, sizeof(line), "AUDIO %s TONE %s", state->audio_driver,
                 state->tone_enabled ? "ON" : "MUTED");
        add_text(tx, ty, scale, line, 0.65f, 1.0f, 0.75f, 1.0f);
    } else {
        snprintf(line, sizeof(line), "AUDIO ERROR: %s", state->audio_error);
        add_text(tx, ty, scale, line, 1.0f, 0.45f, 0.35f, 1.0f);
    }
    ty += line_h;

    snprintf(line, sizeof(line), "KEYS %d PAD %d AXIS %d PADS %d",
             state->key_events, state->pad_events, state->axis_events,
             state->controller_count);
    add_text(tx, ty, scale, line, 1.0f, 0.92f, 0.55f, 1.0f);
    ty += line_h;

    snprintf(line, sizeof(line), "PAUSE %d RESUME %d RESIZE %d",
             state->pause_count, state->resume_count, state->resize_count);
    add_text(tx, ty, scale, line, 1.0f, 0.85f, 0.75f, 1.0f);
    ty += line_h;

    snprintf(line, sizeof(line), "LAST %s", last_display);
    add_text(tx, ty, scale, line, 1.0f, 1.0f, 1.0f, 1.0f);

    renderer_draw(width, height);
    SDL_GL_SwapWindow(window);
}

static void format_button_event(char *out, size_t out_size, const char *prefix,
                                SDL_GameControllerButton button) {
    const char *name = SDL_GameControllerGetStringForButton(button);
    snprintf(out, out_size, "%s %s", prefix, name ? name : "?");
}

static int handle_controller_button(ProbeState *state, const SDL_ControllerButtonEvent *event,
                                    int down) {
    state->pad_events++;
    char line[96];
    format_button_event(line, sizeof(line), down ? "PAD DOWN" : "PAD UP", event->button);
    set_last_event(state, line);
    LOGI("controller button %s=%d state=%s", down ? "down" : "up",
         (int)event->button, SDL_GameControllerGetStringForButton(event->button));
    if (down) {
        switch (event->button) {
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT:
            state->move_x -= 1.0f;
            break;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
            state->move_x += 1.0f;
            break;
        case SDL_CONTROLLER_BUTTON_DPAD_UP:
            state->move_y -= 1.0f;
            break;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
            state->move_y += 1.0f;
            break;
        case SDL_CONTROLLER_BUTTON_A:
            state->tone_enabled = !state->tone_enabled;
            if (state->audio_ok) {
                if (state->tone_enabled) {
                    SDL_PauseAudioDevice(state->audio_dev, 0);
                } else {
                    SDL_ClearQueuedAudio(state->audio_dev);
                    SDL_PauseAudioDevice(state->audio_dev, 1);
                }
            }
            LOGI("tone toggled by controller A: %s", state->tone_enabled ? "ON" : "MUTED");
            break;
        default:
            break;
        }
    }
    return 0;
}

static int handle_key(ProbeState *state, const SDL_KeyboardEvent *event) {
    state->key_events++;
    const char *key_name = SDL_GetKeyName(event->keysym.sym);
    char line[96];
    snprintf(line, sizeof(line), "KEY %s %s", key_name ? key_name : "?",
             event->type == SDL_KEYDOWN ? "DOWN" : "UP");
    set_last_event(state, line);
    LOGI("key %s keycode=%d scancode=%d repeat=%d", key_name ? key_name : "?",
         (int)event->keysym.sym, (int)event->keysym.scancode,
         event->repeat ? 1 : 0);
    if (event->type == SDL_KEYDOWN && !event->repeat) {
        switch (event->keysym.sym) {
        case SDLK_LEFT:
        case SDLK_a:
            state->move_x -= 1.0f;
            break;
        case SDLK_RIGHT:
        case SDLK_d:
            state->move_x += 1.0f;
            break;
        case SDLK_UP:
        case SDLK_w:
            state->move_y -= 1.0f;
            break;
        case SDLK_DOWN:
        case SDLK_s:
            state->move_y += 1.0f;
            break;
        case SDLK_SPACE:
        case SDLK_m:
            state->tone_enabled = !state->tone_enabled;
            if (state->audio_ok) {
                if (state->tone_enabled) {
                    SDL_PauseAudioDevice(state->audio_dev, 0);
                } else {
                    SDL_ClearQueuedAudio(state->audio_dev);
                    SDL_PauseAudioDevice(state->audio_dev, 1);
                }
            }
            LOGI("tone toggled by key: %s", state->tone_enabled ? "ON" : "MUTED");
            break;
        default:
            break;
        }
    }
    return 0;
}

static int handle_event(ProbeState *state, SDL_Event *event, SDL_Window *window,
                        int *width, int *height) {
    switch (event->type) {
    case SDL_QUIT:
        LOGI("SDL_QUIT received");
        state->running = 0;
        break;
    case SDL_KEYDOWN:
    case SDL_KEYUP:
        handle_key(state, &event->key);
        break;
    case SDL_CONTROLLERBUTTONDOWN:
        handle_controller_button(state, &event->cbutton, 1);
        break;
    case SDL_CONTROLLERBUTTONUP:
        handle_controller_button(state, &event->cbutton, 0);
        break;
    case SDL_CONTROLLERAXISMOTION: {
        state->axis_events++;
        int value = (int)event->caxis.value;
        if (value > 12000 || value < -12000) {
            snprintf(state->last_event, sizeof(state->last_event),
                     "AXIS %d %d", (int)event->caxis.axis, value);
            LOGI("controller axis=%d value=%d", (int)event->caxis.axis, value);
            if (event->caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) {
                if (value > 20000) {
                    state->move_x += 0.5f;
                } else if (value < -20000) {
                    state->move_x -= 0.5f;
                }
            } else if (event->caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
                if (value > 20000) {
                    state->move_y += 0.5f;
                } else if (value < -20000) {
                    state->move_y -= 0.5f;
                }
            }
        }
        break;
    }
    case SDL_CONTROLLERDEVICEADDED:
        LOGI("controller device added index=%d", (int)event->cdevice.which);
        open_controller(state, (int)event->cdevice.which);
        break;
    case SDL_CONTROLLERDEVICEREMOVED:
        close_controller(state, event->cdevice.which);
        break;
    case SDL_APP_WILLENTERBACKGROUND:
        state->pause_count++;
        state->paused = 1;
        set_last_event(state, "PAUSE");
        LOGI("SDL_APP_WILLENTERBACKGROUND pause_count=%d", state->pause_count);
        break;
    case SDL_APP_DIDENTERBACKGROUND:
        LOGI("SDL_APP_DIDENTERBACKGROUND");
        break;
    case SDL_APP_WILLENTERFOREGROUND:
        state->resume_count++;
        state->paused = 0;
        set_last_event(state, "RESUME");
        LOGI("SDL_APP_WILLENTERFOREGROUND resume_count=%d", state->resume_count);
        break;
    case SDL_APP_DIDENTERFOREGROUND:
        state->paused = 0;
        update_drawable_size(state, window, width, height);
        LOGI("SDL_APP_DIDENTERFOREGROUND context=%s drawable=%dx%d",
             SDL_GL_GetCurrentContext() ? "present" : "missing", *width, *height);
        break;
    case SDL_RENDER_DEVICE_RESET:
        state->reset_count++;
        set_last_event(state, "DEVICE RESET");
        LOGI("SDL_RENDER_DEVICE_RESET reset_count=%d; rebuilding GL resources",
             state->reset_count);
        /* The EGL context was recreated, so old GL object names are stale;
         * forget them instead of deleting names in the new context. */
        memset(&g_renderer, 0, sizeof(g_renderer));
        if (renderer_init(*width, *height) != 0) {
            LOGE("renderer rebuild failed after device reset");
            state->running = 0;
        }
        break;
    case SDL_WINDOWEVENT:
        if (event->window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
            event->window.event == SDL_WINDOWEVENT_RESIZED) {
            update_drawable_size(state, window, width, height);
            LOGI("SDL_WINDOWEVENT size %dx%d", *width, *height);
        } else if (event->window.event == SDL_WINDOWEVENT_RESTORED) {
            set_last_event(state, "WINDOW RESTORED");
            LOGI("SDL_WINDOWEVENT_RESTORED");
        } else if (event->window.event == SDL_WINDOWEVENT_MINIMIZED) {
            LOGI("SDL_WINDOWEVENT_MINIMIZED");
        } else if (event->window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
            LOGI("SDL_WINDOWEVENT_FOCUS_GAINED");
        } else if (event->window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
            LOGI("SDL_WINDOWEVENT_FOCUS_LOST");
        }
        break;
    default:
        break;
    }
    return 0;
}

static const char *find_argument(int argc, char *argv[], const char *prefix) {
    size_t len = strlen(prefix);
    for (int i = 1; i < argc; ++i) {
        if (strncmp(argv[i], prefix, len) == 0) {
            return argv[i] + len;
        }
    }
    return NULL;
}

static int g_sdl_main_calls = 0;

__attribute__((visibility("default")))
int main(int argc, char *argv[]) {
    int call_no = __sync_add_and_fetch(&g_sdl_main_calls, 1);
    if (call_no != 1) {
        LOGE("SDL_main called %d times; refusing duplicate start", call_no);
        return 2;
    }

    ProbeState state;
    memset(&state, 0, sizeof(state));
    state.running = 1;
    state.audio_dev = 0;
    snprintf(state.audio_driver, sizeof(state.audio_driver), "?");
    set_last_event(&state, "START");

    const char *requested_audio = find_argument(argc, argv, "--audio-driver=");
    if (!requested_audio || !requested_audio[0]) {
        requested_audio = "android";
    }

    LOGI("SDL_main entered argc=%d audio_driver=%s sdl=%d.%d.%d", argc,
         requested_audio, SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_PATCHLEVEL);

    /* Non-blocking pause makes every pause/resume transition visible to the
     * probe loop; audio is still paused by SDL's Android pause path. */
    SDL_SetHint(SDL_HINT_ANDROID_BLOCK_ON_PAUSE, "0");
    SDL_SetHint(SDL_HINT_ANDROID_BLOCK_ON_PAUSE_PAUSEAUDIO, "1");
    SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_TIMER) != 0) {
        LOGE("SDL_Init failed: %s", SDL_GetError());
        return 1;
    }

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);

    SDL_Window *window = SDL_CreateWindow(
        "mkxp-z SDL2 probe", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
        640, 360, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!window) {
        LOGE("SDL_CreateWindow failed: %s", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    SDL_GLContext context = SDL_GL_CreateContext(window);
    if (!context) {
        LOGE("SDL_GL_CreateContext failed: %s", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    if (SDL_GL_MakeCurrent(window, context) != 0) {
        LOGE("SDL_GL_MakeCurrent failed: %s", SDL_GetError());
        SDL_GL_DeleteContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    SDL_GL_SetSwapInterval(1);

    LOGI("GL vendor=%s renderer=%s version=%s", glGetString(GL_VENDOR),
         glGetString(GL_RENDERER), glGetString(GL_VERSION));

    int width = 0;
    int height = 0;
    update_drawable_size(&state, window, &width, &height);
    if (renderer_init(width, height) != 0) {
        LOGE("renderer_init failed");
        SDL_GL_DeleteContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    if (init_audio(&state, requested_audio) != 0) {
        LOGI("continuing without audio; probe will display AUDIO ERROR");
    }

    SDL_GameControllerEventState(SDL_ENABLE);
    open_existing_controllers(&state);

    LOGI("entering main loop: window=%p context=%p audio=%s", (void *)window,
         (void *)context, state.audio_ok ? state.audio_driver : "error");

    Uint32 last_audio_queue_log = 0;
    while (state.running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            handle_event(&state, &event, window, &width, &height);
            if (!state.running) {
                break;
            }
        }
        if (!state.running) {
            break;
        }

        if (!state.paused) {
            update_drawable_size(&state, window, &width, &height);

            if (state.audio_ok && state.tone_enabled && state.tone_buf) {
                const Uint32 bytes = (Uint32)((size_t)state.tone_frames *
                                              (size_t)state.tone_channels *
                                              sizeof(Sint16));
                if (SDL_GetQueuedAudioSize(state.audio_dev) < bytes * 2u) {
                    if (SDL_QueueAudio(state.audio_dev, state.tone_buf, bytes) != 0) {
                        LOGE("SDL_QueueAudio failed: %s", SDL_GetError());
                        state.audio_ok = 0;
                        snprintf(state.audio_error, sizeof(state.audio_error), "%s",
                                 SDL_GetError());
                    }
                }
                Uint32 now = SDL_GetTicks();
                if (now - last_audio_queue_log > 3000u) {
                    last_audio_queue_log = now;
                    LOGI("tone active driver=%s queued=%u bytes",
                         state.audio_driver,
                         (unsigned)SDL_GetQueuedAudioSize(state.audio_dev));
                }
            }

            render_frame(&state, window, width, height);
        }
        SDL_Delay(state.paused ? 16 : 8);
    }

    LOGI("leaving main loop: keys=%d pad=%d axis=%d pause=%d resume=%d reset=%d resize=%d",
         state.key_events, state.pad_events, state.axis_events, state.pause_count,
         state.resume_count, state.reset_count, state.resize_count);

    for (int i = 0; i < state.controller_count; ++i) {
        SDL_GameControllerClose(state.controllers[i]);
    }
    if (state.audio_ok && state.audio_dev != 0) {
        SDL_CloseAudioDevice(state.audio_dev);
    }
    free(state.tone_buf);
    renderer_destroy();
    SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    LOGI("SDL_main exited cleanly");
    return 0;
}
