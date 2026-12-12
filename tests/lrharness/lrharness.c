/* Minimal headless libretro frontend for testing UTDC disc images in the Flycast core.
 * EGL pbuffer + desktop GL core context (Mesa llvmpipe), scripted pad input, PPM screenshots.
 * usage: lrharness core.so image.cdi --frames N [--opt key=value]... [--press F:BTN:LEN]...
 *                   [--shot F:file.ppm]... [--sysdir DIR]
 * BTN: A B X Y START UP DOWN LEFT RIGHT */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdbool.h>
#include <EGL/egl.h>
#include "libretro.h"

typedef void (*PFN_ReadPixels)(int, int, int, int, unsigned, unsigned, void*);
typedef void (*PFN_Finish)(void);
typedef void (*PFN_BindFramebuffer)(unsigned, unsigned);
static PFN_ReadPixels p_glReadPixels; static PFN_Finish p_glFinish; static PFN_BindFramebuffer p_glBindFramebuffer;

static struct retro_hw_render_callback g_hw;
static const char* g_opts_k[64]; static const char* g_opts_v[64]; static int g_nopts;
static char g_sysdir[1024] = "/tmp/lrsys";
static unsigned g_w, g_h; static int g_frame; static double g_fps;
static int g_pixfmt = RETRO_PIXEL_FORMAT_0RGB1555;
static struct retro_disk_control_callback g_disk; static bool g_haveDisk; static int g_ejectFrame = -1;

typedef struct { int frame, btn, len; } Press;
static Press g_press[256]; static int g_npress;
typedef struct { int frame; const char* path; } Shot;
static Shot g_shot[256]; static int g_nshot;

static int btn_id(const char* s) {
    static const struct { const char* n; int id; } t[] = {
        {"A", RETRO_DEVICE_ID_JOYPAD_B}, {"B", RETRO_DEVICE_ID_JOYPAD_A}, {"X", RETRO_DEVICE_ID_JOYPAD_Y}, {"Y", RETRO_DEVICE_ID_JOYPAD_X},
        {"START", RETRO_DEVICE_ID_JOYPAD_START}, {"UP", RETRO_DEVICE_ID_JOYPAD_UP}, {"DOWN", RETRO_DEVICE_ID_JOYPAD_DOWN},
        {"LEFT", RETRO_DEVICE_ID_JOYPAD_LEFT}, {"RIGHT", RETRO_DEVICE_ID_JOYPAD_RIGHT}};
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) if (!strcasecmp(s, t[i].n)) return t[i].id;
    fprintf(stderr, "bad button %s\n", s); exit(2);
}

static void core_log(enum retro_log_level level, const char* fmt, ...) {
    if (level < RETRO_LOG_WARN && !getenv("LR_VERBOSE")) return;
    va_list va; va_start(va, fmt); fprintf(stderr, "[core] "); vfprintf(stderr, fmt, va); va_end(va);
}
static uintptr_t get_fb(void) { return 0; }
static retro_proc_address_t get_proc(const char* sym) { return (retro_proc_address_t) eglGetProcAddress(sym); }

static bool env(unsigned cmd, void* data) {
    switch (cmd) {
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE: ((struct retro_log_callback*) data)->log = core_log; return true;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY: case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
        *(const char**) data = g_sysdir; return true;
    case RETRO_ENVIRONMENT_GET_PREFERRED_HW_RENDER: *(unsigned*) data = RETRO_HW_CONTEXT_OPENGL_CORE; return true;
    case RETRO_ENVIRONMENT_SET_HW_RENDER: {
        struct retro_hw_render_callback* cb = data;
        if (cb->context_type != RETRO_HW_CONTEXT_OPENGL_CORE && cb->context_type != RETRO_HW_CONTEXT_OPENGL) return false;
        cb->get_current_framebuffer = get_fb; cb->get_proc_address = get_proc;
        g_hw = *cb; return true;
    }
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: g_pixfmt = *(enum retro_pixel_format*) data; return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        struct retro_variable* v = data;
        for (int i = 0; i < g_nopts; i++) if (!strcmp(v->key, g_opts_k[i])) { v->value = g_opts_v[i]; return true; }
        v->value = NULL; return false;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE: { static int n; *(bool*) data = (++n == 2); return true; } /* one update after start: the core only applies VMU/expansion options then */
    case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION: *(unsigned*) data = 0; return true;
    case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO: {
        struct retro_system_av_info* av = data;
        if (av->timing.fps != g_fps) { fprintf(stderr, "[harness] frame %d: video timing %.3f Hz\n", g_frame, av->timing.fps); g_fps = av->timing.fps; }
        return true;
    }
    case RETRO_ENVIRONMENT_SET_DISK_CONTROL_INTERFACE: g_disk = *(struct retro_disk_control_callback*) data; g_haveDisk = true; return true;
    case RETRO_ENVIRONMENT_GET_CAN_DUPE: *(bool*) data = true; return true;
    case RETRO_ENVIRONMENT_SET_GEOMETRY: return true;
    case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS: return false;
    default: return false;
    }
}

static void write_ppm(const char* path, unsigned w, unsigned h, const uint8_t* rgba, bool flip) {
    FILE* f = fopen(path, "wb"); if (!f) return;
    fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (unsigned y = 0; y < h; y++) {
        const uint8_t* row = rgba + (size_t)(flip ? h - 1 - y : y) * w * 4;
        for (unsigned x = 0; x < w; x++) fwrite(row + x * 4, 1, 3, f);
    }
    fclose(f);
}

static void video(const void* data, unsigned w, unsigned h, size_t pitch) {
    (void) pitch;
    if (w && h) { g_w = w; g_h = h; }
    for (int i = 0; i < g_nshot; i++) if (g_shot[i].frame == g_frame && data) {
        uint8_t* buf = malloc((size_t) w * h * 4);
        if (data == RETRO_HW_FRAME_BUFFER_VALID) {
            p_glBindFramebuffer(0x8D40, 0); p_glFinish();
            p_glReadPixels(0, 0, (int) w, (int) h, 0x1908 /*RGBA*/, 0x1401 /*UBYTE*/, buf);
            write_ppm(g_shot[i].path, w, h, buf, true);
        } else if (g_pixfmt == RETRO_PIXEL_FORMAT_XRGB8888) {
            for (unsigned y = 0; y < h; y++) for (unsigned x = 0; x < w; x++) {
                uint32_t p = ((const uint32_t*) ((const uint8_t*) data + y * pitch))[x];
                uint8_t* o = buf + ((size_t) y * w + x) * 4; o[0] = p >> 16; o[1] = p >> 8; o[2] = p; o[3] = 255;
            }
            write_ppm(g_shot[i].path, w, h, buf, false);
        }
        fprintf(stderr, "[harness] frame %d: screenshot %s (%ux%u)\n", g_frame, g_shot[i].path, w, h);
        free(buf);
    }
}
static FILE* g_wav;
static void audio(int16_t l, int16_t r) { if (g_wav) { int16_t b[2] = { l, r }; fwrite(b, 4, 1, g_wav); } }
static size_t audio_batch(const int16_t* d, size_t n) { if (g_wav) fwrite(d, 4, n, g_wav); return n; }
static void input_poll(void) {}
static int16_t input_state(unsigned port, unsigned device, unsigned index, unsigned id) {
    if (port != 0 || device != RETRO_DEVICE_JOYPAD || index) return 0;
    for (int i = 0; i < g_npress; i++)
        if ((int) id == g_press[i].btn && g_frame >= g_press[i].frame && g_frame < g_press[i].frame + g_press[i].len) return 1;
    return 0;
}

#define SYM(name) do { *(void**) &name = dlsym(h, #name); if (!name) { fprintf(stderr, "missing %s\n", #name); return 1; } } while (0)
int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: %s core.so image [options]\n", argv[0]); return 2; }
    int frames = 600;
    for (int i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--eject") && i + 1 < argc) g_ejectFrame = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--sysdir") && i + 1 < argc) snprintf(g_sysdir, sizeof g_sysdir, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--opt") && i + 1 < argc) {
            char* kv = argv[++i]; char* eq = strchr(kv, '='); if (!eq) continue; *eq = 0;
            g_opts_k[g_nopts] = kv; g_opts_v[g_nopts++] = eq + 1;
        } else if (!strcmp(argv[i], "--press") && i + 1 < argc) {
            char b[32]; int f, l = 6;
            if (sscanf(argv[++i], "%d:%31[^:]:%d", &f, b, &l) >= 2) { g_press[g_npress].frame = f; g_press[g_npress].btn = btn_id(b); g_press[g_npress++].len = l; }
        } else if (!strcmp(argv[i], "--shot") && i + 1 < argc) {
            char* a = argv[++i]; char* c = strchr(a, ':'); if (!c) continue; *c = 0;
            g_shot[g_nshot].frame = atoi(a); g_shot[g_nshot++].path = c + 1;
        }
    }
    void* h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!h) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 1; }
    void (*retro_set_environment)(retro_environment_t); void (*retro_set_video_refresh)(retro_video_refresh_t);
    void (*retro_set_audio_sample)(retro_audio_sample_t); void (*retro_set_audio_sample_batch)(retro_audio_sample_batch_t);
    void (*retro_set_input_poll)(retro_input_poll_t); void (*retro_set_input_state)(retro_input_state_t);
    void (*retro_init)(void); bool (*retro_load_game)(const struct retro_game_info*); void (*retro_run)(void);
    void (*retro_get_system_av_info)(struct retro_system_av_info*); void (*retro_set_controller_port_device)(unsigned, unsigned);
    void (*retro_unload_game)(void); void (*retro_deinit)(void);
    SYM(retro_set_environment); SYM(retro_set_video_refresh); SYM(retro_set_audio_sample); SYM(retro_set_audio_sample_batch);
    SYM(retro_set_input_poll); SYM(retro_set_input_state); SYM(retro_init); SYM(retro_load_game); SYM(retro_run);
    SYM(retro_get_system_av_info); SYM(retro_set_controller_port_device); SYM(retro_unload_game); SYM(retro_deinit);

    /* GL context */
    EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!eglInitialize(dpy, NULL, NULL)) { fprintf(stderr, "eglInitialize failed\n"); return 1; }
    static const EGLint ca[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
                                 EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8, EGL_NONE };
    EGLConfig cfg; EGLint n;
    if (!eglChooseConfig(dpy, ca, &cfg, 1, &n) || n < 1) { fprintf(stderr, "no EGL config\n"); return 1; }
    static const EGLint pa[] = { EGL_WIDTH, 1280, EGL_HEIGHT, 1024, EGL_NONE };
    EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pa);
    eglBindAPI(EGL_OPENGL_API);

    if (getenv("FC_PCM")) g_wav = fopen(getenv("FC_PCM"), "wb");
    retro_set_environment(env); retro_set_video_refresh(video); retro_set_audio_sample(audio);
    retro_set_audio_sample_batch(audio_batch); retro_set_input_poll(input_poll); retro_set_input_state(input_state);
    retro_init();
    struct retro_game_info gi = { argv[2], NULL, 0, NULL };
    if (!retro_load_game(&gi)) { fprintf(stderr, "retro_load_game failed\n"); return 1; }
    const EGLint cta[] = { 0x3098 /*MAJOR*/, (EGLint) (g_hw.version_major ? g_hw.version_major : 3), 0x30FB /*MINOR*/, (EGLint) g_hw.version_minor,
                           0x30FD /*PROFILE_MASK*/, g_hw.context_type == RETRO_HW_CONTEXT_OPENGL_CORE ? 1 : 2, EGL_NONE };
    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, cta);
    if (ctx == EGL_NO_CONTEXT) { fprintf(stderr, "eglCreateContext failed (GL %u.%u)\n", g_hw.version_major, g_hw.version_minor); return 1; }
    eglMakeCurrent(dpy, surf, surf, ctx);
    p_glReadPixels = (PFN_ReadPixels) eglGetProcAddress("glReadPixels"); p_glFinish = (PFN_Finish) eglGetProcAddress("glFinish");
    p_glBindFramebuffer = (PFN_BindFramebuffer) eglGetProcAddress("glBindFramebuffer");
    if (g_hw.context_reset) g_hw.context_reset();
    retro_set_controller_port_device(0, RETRO_DEVICE_JOYPAD);
    struct retro_system_av_info av; retro_get_system_av_info(&av);
    g_fps = av.timing.fps;
    fprintf(stderr, "[harness] loaded %s, video timing %.3f Hz, GL %u.%u\n", argv[2], av.timing.fps, g_hw.version_major, g_hw.version_minor);
    for (g_frame = 0; g_frame < frames; g_frame++) { if (g_frame % 50 == 0) { printf("@@frame %d\n", g_frame); }
        if (g_frame == g_ejectFrame && g_haveDisk && g_disk.set_eject_state) { g_disk.set_eject_state(true); fprintf(stderr, "[harness] frame %d: tray opened\n", g_frame); } retro_run(); fflush(stdout); }
    fprintf(stderr, "[harness] done after %d frames, last video timing %.3f Hz\n", frames, g_fps);
    fflush(stdout);
    _exit(0);
}
