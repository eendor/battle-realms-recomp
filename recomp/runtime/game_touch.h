#ifndef RECOMP_GAME_TOUCH_H
#define RECOMP_GAME_TOUCH_H

#include "gles_platform.h"

struct Cpu;

// The original group shortcuts dispatch IDs 0 through 8 (keys 1–9).
enum { TOUCH_GROUP_COUNT = 9 };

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
};

void recomp_touch_enable(float density);
bool recomp_touch_enabled(void);
void recomp_touch_trace(bool enabled);
void recomp_touch_event(int action, int pointers, float x, float y,
                        float second_x, float second_y, int64_t time_ms);
void recomp_touch_back(void);
void recomp_touch_key(int kind, uint32_t ch);
uint32_t recomp_touch_text_input_serial(void);
void recomp_touch_cancel(void);
void recomp_touch_frame(struct Cpu *cpu);
TouchGroupBar recomp_touch_group_bar(GlesRect safe);

#endif
