#ifndef RECOMP_GAME_TOUCH_H
#define RECOMP_GAME_TOUCH_H

#include "gles_platform.h"

struct Cpu;

// Control groups 1..9 and 0 (IDs 0 through 9).
enum { TOUCH_GROUP_COUNT = 10 };

typedef struct {
    GlesRect rect;
    uint32_t occupied;
    int selected;
    int cell_size;
} TouchGroupBar;

enum {
    TOUCH_KEY_CHAR = 1,
    TOUCH_KEY_BACKSPACE = 2,
    TOUCH_KEY_DELETE = 3,
    TOUCH_KEY_ENTER = 4,
    TOUCH_KEY_GROUP_TAP = 5,
    TOUCH_KEY_GROUP_HOLD = 6,
    TOUCH_KEY_HOTKEY = 7,
};

enum {
    TOUCH_MOD_SHIFT = 0x03u, // Run / Walk override
    TOUCH_MOD_CTRL  = 0x0Cu, // Queue Waypoints / Chained Orders
    TOUCH_MOD_ALT   = 0x30u, // Attack-Move
};

void recomp_touch_enable(float density);
bool recomp_touch_enabled(void);
void recomp_touch_trace(bool enabled);
void recomp_touch_event(int action, int pointers, float x, float y,
                        float second_x, float second_y, int64_t time_ms);
void recomp_touch_back(void);
void recomp_touch_key(int kind, uint32_t ch);
void recomp_touch_set_gles_bar(bool enabled);
void recomp_touch_set_order_mods(uint32_t mods);
void recomp_touch_set_map_rotation(bool enabled);
void recomp_touch_set_camera_3d(bool enabled);
void recomp_touch_reset_camera(void);
uint32_t recomp_touch_hud_state(void);
uint32_t recomp_touch_text_input_serial(void);
void recomp_touch_cancel(void);
// Mouse-only actions in Android surface pixels, applied on the next frame.
// Secondary click issues the original contextual order for the selection;
// wheel steps (positive = away from the user) zoom within the game's range.
// Primary mouse button: press/move/release with desktop rules (drag = box select,
// click = select). Android MotionEvent action values.
void recomp_touch_mouse_button(int action, float x, float y, int64_t time_ms);
// Middle mouse button: drag pans the camera; Alt/Shift+Middle orbits and tilts 3D view.
void recomp_touch_mouse_pan(int action, float x, float y, int64_t time_ms);
void recomp_touch_mouse_orbit(int action, float x, float y, int64_t time_ms);
void recomp_touch_mouse_hover(float x, float y);
void recomp_touch_mouse_order(float x, float y, uint32_t modifiers);
void recomp_touch_mouse_wheel(float steps);
void recomp_touch_frame(struct Cpu *cpu);
TouchGroupBar recomp_touch_group_bar(GlesRect safe);

#endif
