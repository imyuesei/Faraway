// Headless screenshot harness: runs the exact Android game code on desktop Mesa
// (surfaceless EGL + GLES 3) into an offscreen FBO and writes PPM screenshots.
// usage: faraway_shot out.ppm W H yaw pitch dist px pz pyaw joyx joyy seconds
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "../app/src/main/cpp/game.h"

int main(int argc, char **argv) {
    if (argc < 13) { fprintf(stderr, "usage: out W H yaw pitch dist px pz pyaw joyx joyy seconds\n"); return 1; }
    int W = atoi(argv[2]), H = atoi(argv[3]);
    PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLDisplay dpy = gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
    if (!eglInitialize(dpy, NULL, NULL)) { fprintf(stderr, "egl init failed\n"); return 1; }
    eglBindAPI(EGL_OPENGL_ES_API);
    EGLint cattr[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE};
    EGLConfig cfg; EGLint n;
    eglChooseConfig(dpy, cattr, &cfg, 1, &n);
    EGLint xattr[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext ctx = eglCreateContext(dpy, n ? cfg : NULL, EGL_NO_CONTEXT, xattr);
    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx);

    GLuint fbo, rb[2];
    glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glGenRenderbuffers(2, rb);
    glBindRenderbuffer(GL_RENDERBUFFER, rb[0]); glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_RGBA8, W, H);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb[0]);
    glBindRenderbuffer(GL_RENDERBUFFER, rb[1]); glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_DEPTH_COMPONENT24, W, H);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rb[1]);
    GLuint rfbo, rcol;
    glGenFramebuffers(1, &rfbo); glGenRenderbuffers(1, &rcol);
    glBindRenderbuffer(GL_RENDERBUFFER, rcol); glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, H);
    glBindFramebuffer(GL_FRAMEBUFFER, rfbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rcol);

    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    game_init();
    clock_gettime(CLOCK_MONOTONIC, &t1);
    fprintf(stderr, "world generation: %.0f ms\n", (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6);
    game_gl_init();
    game_resize(W, H);
    game_debug_player(atof(argv[7]), atof(argv[8]), atof(argv[9]));
    float jx = atof(argv[10]), jy = atof(argv[11]), secs = atof(argv[12]);
    int frames = (int)(secs * 30) + 1;
    for (int i = 0; i < frames; i++) {
        game_debug_camera(atof(argv[4]), atof(argv[5]), atof(argv[6]));
        game_debug_joystick(jx, jy, jx != 0 || jy != 0);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        game_frame(1.0f / 30);
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, rfbo);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, rfbo);
    unsigned char *px = malloc(W * H * 4);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
    GLenum err = glGetError();
    if (err) fprintf(stderr, "GL error 0x%x\n", err);
    FILE *f = fopen(argv[1], "wb");
    fprintf(f, "P6 %d %d 255\n", W, H);
    for (int y = H - 1; y >= 0; y--)
        for (int x = 0; x < W; x++) fwrite(px + (y * W + x) * 4, 1, 3, f);
    fclose(f);
    return 0;
}
