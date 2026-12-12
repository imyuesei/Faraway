// Android entry point: NativeActivity + native_app_glue. No Java/Kotlin code at all
// (android:hasCode="false"), so there is no Dalvik heap, no JNI calls per frame and
// the APK is tiny.
#include <android_native_app_glue.h>
#include <android/window.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <time.h>
#include "game.h"
#include "internal.h"

// Render-resolution cap: the surface buffer is at most this tall and the display
// hardware scaler upsamples it for free. Paired with 4x MSAA (nearly free on tilers)
// this keeps the soft painterly edges while cutting pixel work by roughly 2-4x.
#define MAX_RENDER_HEIGHT 720

typedef struct {
    struct android_app *app;
    EGLDisplay dpy; EGLSurface surf; EGLContext ctx; EGLConfig cfg;
    int win_w, win_h;
    int animating;
} Engine;

static double now_s(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}

static int choose_config(Engine *e) {
    for (int samples = 4; samples >= 0; samples -= 4) {
        EGLint attr[] = {EGL_RENDERABLE_TYPE, 0x40 /* EGL_OPENGL_ES3_BIT */, EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
                         EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_DEPTH_SIZE, 24,
                         EGL_SAMPLE_BUFFERS, samples ? 1 : 0, EGL_SAMPLES, samples, EGL_NONE};
        EGLint n = 0;
        if (eglChooseConfig(e->dpy, attr, &e->cfg, 1, &n) && n > 0) return 1;
    }
    return 0;
}

static void create_context(Engine *e) {
    EGLint attr[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    e->ctx = eglCreateContext(e->dpy, e->cfg, EGL_NO_CONTEXT, attr);
}

static void init_display(Engine *e) {
    if (e->dpy == EGL_NO_DISPLAY) {
        e->dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        eglInitialize(e->dpy, NULL, NULL);
        if (!choose_config(e)) { LOGI("no EGL config"); return; }
    }
    ANativeWindow *win = e->app->window;
    EGLint fmt; eglGetConfigAttrib(e->dpy, e->cfg, EGL_NATIVE_VISUAL_ID, &fmt);
    e->win_w = ANativeWindow_getWidth(win); e->win_h = ANativeWindow_getHeight(win);
    int w = e->win_w, h = e->win_h;
    if (h > MAX_RENDER_HEIGHT) { w = (int)((float)w * MAX_RENDER_HEIGHT / h + 0.5f); h = MAX_RENDER_HEIGHT; }
    ANativeWindow_setBuffersGeometry(win, w, h, fmt);
    e->surf = eglCreateWindowSurface(e->dpy, e->cfg, win, NULL);

    int fresh = 0;
    if (e->ctx == EGL_NO_CONTEXT) { create_context(e); fresh = 1; }
    if (!eglMakeCurrent(e->dpy, e->surf, e->surf, e->ctx)) {
        // context lost while paused: rebuild every GL object from the CPU-side data
        eglDestroyContext(e->dpy, e->ctx);
        create_context(e); fresh = 1;
        eglMakeCurrent(e->dpy, e->surf, e->surf, e->ctx);
    }
    eglSwapInterval(e->dpy, 1);
    EGLint sw, sh;
    eglQuerySurface(e->dpy, e->surf, EGL_WIDTH, &sw);
    eglQuerySurface(e->dpy, e->surf, EGL_HEIGHT, &sh);
    if (fresh) game_gl_init();
    game_set_default_framebuffer(1);
    game_resize(sw, sh);
    LOGI("window %dx%d, rendering %dx%d", e->win_w, e->win_h, sw, sh);
}

static void term_surface(Engine *e) {
    if (e->surf != EGL_NO_SURFACE) {
        eglMakeCurrent(e->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroySurface(e->dpy, e->surf);
        e->surf = EGL_NO_SURFACE;
    }
}

static void term_display(Engine *e) {
    term_surface(e);
    if (e->ctx != EGL_NO_CONTEXT) eglDestroyContext(e->dpy, e->ctx);
    if (e->dpy != EGL_NO_DISPLAY) eglTerminate(e->dpy);
    e->ctx = EGL_NO_CONTEXT; e->dpy = EGL_NO_DISPLAY;
}

static void handle_cmd(struct android_app *app, int32_t cmd) {
    Engine *e = (Engine *)app->userData;
    switch (cmd) {
    case APP_CMD_INIT_WINDOW:
        if (app->window) { init_display(e); e->animating = 1; }
        break;
    case APP_CMD_TERM_WINDOW:
        e->animating = 0; term_surface(e);
        break;
    case APP_CMD_WINDOW_RESIZED:
    case APP_CMD_CONFIG_CHANGED:
        if (app->window && e->surf != EGL_NO_SURFACE &&
            (ANativeWindow_getWidth(app->window) != e->win_w || ANativeWindow_getHeight(app->window) != e->win_h)) {
            term_surface(e); init_display(e);
        }
        break;
    case APP_CMD_GAINED_FOCUS:
        if (e->surf != EGL_NO_SURFACE) e->animating = 1;
        break;
    case APP_CMD_LOST_FOCUS:
    case APP_CMD_PAUSE:
        e->animating = 0;   // stop rendering entirely in the background: zero battery use
        break;
    case APP_CMD_RESUME:
        if (e->surf != EGL_NO_SURFACE) e->animating = 1;
        break;
    }
}

static int32_t handle_input(struct android_app *app, AInputEvent *ev) {
    Engine *e = (Engine *)app->userData;
    if (AInputEvent_getType(ev) != AINPUT_EVENT_TYPE_MOTION || e->win_w <= 0) return 0;
    int32_t a = AMotionEvent_getAction(ev);
    int act = a & AMOTION_EVENT_ACTION_MASK;
    int idx = (a & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
    float iw = 1.0f / e->win_w, ih = 1.0f / e->win_h;
    size_t n = AMotionEvent_getPointerCount(ev);
    switch (act) {
    case AMOTION_EVENT_ACTION_DOWN:
    case AMOTION_EVENT_ACTION_POINTER_DOWN:
        game_touch(AMotionEvent_getPointerId(ev, idx), TOUCH_DOWN, AMotionEvent_getX(ev, idx) * iw, AMotionEvent_getY(ev, idx) * ih);
        break;
    case AMOTION_EVENT_ACTION_UP:
    case AMOTION_EVENT_ACTION_POINTER_UP:
        game_touch(AMotionEvent_getPointerId(ev, idx), TOUCH_UP, AMotionEvent_getX(ev, idx) * iw, AMotionEvent_getY(ev, idx) * ih);
        break;
    case AMOTION_EVENT_ACTION_MOVE:
        for (size_t i = 0; i < n; i++)
            game_touch(AMotionEvent_getPointerId(ev, i), TOUCH_MOVE, AMotionEvent_getX(ev, i) * iw, AMotionEvent_getY(ev, i) * ih);
        break;
    case AMOTION_EVENT_ACTION_CANCEL:
        for (size_t i = 0; i < n; i++) game_touch(AMotionEvent_getPointerId(ev, i), TOUCH_UP, 0, 0);
        break;
    }
    return 1;
}

void android_main(struct android_app *app) {
    static Engine e;
    e.app = app; e.dpy = EGL_NO_DISPLAY; e.surf = EGL_NO_SURFACE; e.ctx = EGL_NO_CONTEXT;
    app->userData = &e;
    app->onAppCmd = handle_cmd;
    app->onInputEvent = handle_input;
    ANativeActivity_setWindowFlags(app->activity, AWINDOW_FLAG_KEEP_SCREEN_ON | AWINDOW_FLAG_FULLSCREEN, 0);

    game_init();   // ~100 ms: terrain, ruins, grass, character + all light baking
    double last = now_s();
    for (;;) {
        int events; struct android_poll_source *src;
        while (ALooper_pollOnce(e.animating ? 0 : -1, NULL, &events, (void **)&src) >= 0) {
            if (src) src->process(app, src);
            if (app->destroyRequested) { term_display(&e); return; }
        }
        if (app->destroyRequested) { term_display(&e); return; }
        double t = now_s();
        float dt = (float)(t - last);
        last = t;
        if (e.animating && e.surf != EGL_NO_SURFACE) {
            game_frame(dt);
            eglSwapBuffers(e.dpy, e.surf);
        }
    }
}
