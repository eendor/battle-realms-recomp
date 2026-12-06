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

void recomp_touch_enable(float density);
bool recomp_touch_enabled(void);
void recomp_touch_trace(bool enabled);
void recomp_touch_event(int action, int pointers, float x, float y,
                        float second_x, float second_y, int64_t time_ms);
void recomp_touch_back(void);
void recomp_touch_cancel(void);
void recomp_touch_frame(struct Cpu *cpu);
TouchGroupBar recomp_touch_group_bar(GlesRect safe);

#endif
