// Platform-independent game API. The Android layer (android_main.c) and the
// desktop screenshot harness (tools/desktop_main.c) both drive this.
#pragma once

enum { TOUCH_DOWN = 0, TOUCH_MOVE = 1, TOUCH_UP = 2 };

void game_init(void);                  // CPU-side world generation + light baking (once)
void game_gl_init(void);               // create every GL resource (call after each new GL context)
void game_resize(int w, int h);        // render target size in pixels
void game_set_default_framebuffer(int is_default); // enables depth-discard on the window surface
void game_touch(int id, int action, float x, float y); // x,y normalised 0..1, origin top-left
void game_frame(float dt);             // update + render one frame

// debug / screenshot helpers
void game_debug_camera(float yaw, float pitch, float dist);
void game_debug_player(float x, float z, float yaw);
void game_debug_joystick(float x, float y, int active);
