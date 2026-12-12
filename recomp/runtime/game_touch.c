#include "game_touch.h"
#include "recomp_runtime.h"
#include "win32_abi.h"

#include <android/input.h>
#include <android/log.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <string.h>
#include <time.h>

// Battle_Realms_F.exe command entry points and data, documented in
// docs/RECOMP_INPUT.md. Only the guest frame thread accesses this state.
enum {
    WorldInput = 0x844640,
    WorldX = WorldInput + 4,
    WorldY = WorldInput + 8,
    BoxActive = WorldInput + 0x44,
    BoxX = WorldInput + 0x4c,
    BoxY = WorldInput + 0x50,
    Placing = WorldInput + 0x60,
    PlacementValid = WorldInput + 0x64,
    PlacementAngle = WorldInput + 0x80,
    WorldInteractive = 0x844514,
    DesksInteractive = 0x844518,
    Targeting = 0x844520,
    ModalDesk = 0x844530,
    DeskIndex = 0x8445ec,
    DeskFirst = 0x84453c,
    DeskStride = 0x38,
    MessageDialog = 0x7dd1c4,
    HudPassThrough = 0x84456c,
    Player = 0x8426d0,
    SelectedUnits = 0x842720,
    SelectedBuilding = 0x8427d8,
    GroupLocked = 0x841a6c,
    Terrain = 0x87361c,
    CameraX = 0x842ffc,
    CameraY = 0x843000,
    CameraZoom = 0x843008,
    CameraPitch = 0x84300c,
    CameraRotation = 0x843010,
    CameraEnabled = 0x842ff0,
    CameraLocked = 0x84301c,
    CameraPitchPending = 0x843048,
    CameraRotatePending = 0x84304c,
    CameraNextPitch = 0x843058,
    CameraNextRotation = 0x84305c,
    CameraZoomNear = 0x843070,
    CameraZoomFar = 0x843074,
    UserSkipEnabled = 0x7dd720,
    // Toggled by the original G (guard) and F (force attack) commands and
    // consumed by the next order (0x53231b); reset with the order state (0x530776).
    GuardMode = 0x844934,
    ForceAttackMode = 0x844938,
};

typedef struct { float x, y; } Point;
typedef GlesPixel Pixel;
typedef struct {
    int action, count;
    Point first, second;
    int64_t time_ms;
    bool mouse;  // primary mouse button rather than a finger
    bool pan;    // middle mouse button: camera pan only
    bool orbit;  // Alt/Shift + middle mouse button: 3D orbit & tilt
} TouchEvent;

typedef struct {
    int kind;
    uint32_t ch;
} TouchKey;

enum { QUEUE_SIZE = 64, KEY_QUEUE_SIZE = 64 };
static pthread_mutex_t event_lock = PTHREAD_MUTEX_INITIALIZER;
static TouchEvent events[QUEUE_SIZE];
static unsigned event_count;
static TouchKey key_events[KEY_QUEUE_SIZE];
static unsigned key_event_count;
// Mouse secondary clicks; the wheel is accumulated into one value per frame.
enum { MOUSE_ORDER_QUEUE_SIZE = 8 };
typedef struct { Point at; uint32_t modifiers; } MouseOrder;
static MouseOrder mouse_orders[MOUSE_ORDER_QUEUE_SIZE];
static unsigned mouse_order_count;
static float mouse_wheel_steps;
static Point mouse_hover;
static bool hover_changed;
static _Atomic bool touch_enabled;
static _Atomic bool back_pending;
static _Atomic uint32_t text_input_serial;
static _Atomic float dp_scale = 1.0f;
static bool trace_touch;
// Zero means hidden; bits 0..9 mark occupied slots, bits 12..15 selected+1,
// bit 16 has_selection, bit 17 targeting, bits 18..20 order modifiers,
// bit 21 paused, bit 31 active.
static _Atomic unsigned group_snapshot;
static _Atomic bool gles_bar_enabled = false;
static _Atomic bool map_rotation_enabled = true;
static _Atomic bool camera_3d_enabled = true;
static _Atomic bool camera_reset_pending = false;
static _Atomic uint32_t order_mods = 0;
static int64_t next_group_sample;

typedef enum { Idle, Desk, World, Group, Camera, CutsceneSkip, WaitForUp } GestureMode;
static struct {
    GestureMode mode;
    TouchEvent previous;
    Point start;
    Pixel start_pixel;
    uint32_t desk, panel;
    int slot;
    int64_t start_ms;
    int64_t hold_start_ms;
    bool dragged, box, panning, orbiting, deferred_press, hud_hover, hud_reading, mouse, pan_button;
    bool skip_armed;  // a Desk press during a skippable cutscene: holding still skips
    Point pan_prev;
    bool placing, place_has_world, place_rotating;
    Pixel place_pixel;
    Point place_world;
    bool two_finger_tap;
    int64_t two_start_ms;
    Point two_a, two_b;
    float twist_pending;
    bool twisting;
} gesture;
static int last_group = -1;
static int64_t last_group_ms;

void recomp_touch_enable(float density) {
    if (isfinite(density) && density > 0) atomic_store(&dp_scale, density);
    atomic_store(&touch_enabled, true);
}

bool recomp_touch_enabled(void) {
    return atomic_load(&touch_enabled);
}

void recomp_touch_trace(bool enabled) {
    trace_touch = enabled;
}

void recomp_touch_back(void) {
    if (!recomp_touch_enabled()) return;
    atomic_store(&back_pending, true);
}

void recomp_touch_key(int kind, uint32_t ch) {
    if (!recomp_touch_enabled()) return;
    pthread_mutex_lock(&event_lock);
    if (key_event_count < KEY_QUEUE_SIZE) {
        key_events[key_event_count++] = (TouchKey){ kind, ch };
    }
    pthread_mutex_unlock(&event_lock);
}

uint32_t recomp_touch_text_input_serial(void) {
    return atomic_load(&text_input_serial);
}

void recomp_touch_set_gles_bar(bool enabled) {
    atomic_store(&gles_bar_enabled, enabled);
}

void recomp_touch_set_order_mods(uint32_t mods) {
    atomic_store(&order_mods, mods & (TOUCH_MOD_SHIFT | TOUCH_MOD_CTRL | TOUCH_MOD_ALT));
}

void recomp_touch_set_map_rotation(bool enabled) {
    atomic_store(&map_rotation_enabled, enabled);
}

void recomp_touch_set_camera_3d(bool enabled) {
    atomic_store(&camera_3d_enabled, enabled);
}

void recomp_touch_reset_camera(void) {
    atomic_store(&camera_reset_pending, true);
}

uint32_t recomp_touch_hud_state(void) {
    uint32_t snap = atomic_load(&group_snapshot);
    uint32_t mods = atomic_load(&order_mods);
    if (mods & TOUCH_MOD_CTRL)  snap |= (1u << 18);
    if (mods & TOUCH_MOD_ALT)   snap |= (1u << 19);
    if (mods & TOUCH_MOD_SHIFT) snap |= (1u << 20);
    return snap;
}

void recomp_touch_cancel(void) {
    pthread_mutex_lock(&event_lock);
    events[0] = (TouchEvent){ .action = AMOTION_EVENT_ACTION_CANCEL };
    event_count = 1;
    mouse_order_count = 0;
    mouse_wheel_steps = 0;
    hover_changed = false;
    pthread_mutex_unlock(&event_lock);
}

// Coalesce hover samples; guest UI state is only touched on the guest thread.
void recomp_touch_mouse_hover(float x, float y) {
    pthread_mutex_lock(&event_lock);
    mouse_hover = (Point){x, y};
    hover_changed = true;
    pthread_mutex_unlock(&event_lock);
}

void recomp_touch_mouse_order(float x, float y, uint32_t modifiers) {
    if (!recomp_touch_enabled()) return;
    pthread_mutex_lock(&event_lock);
    if (mouse_order_count < MOUSE_ORDER_QUEUE_SIZE)
        mouse_orders[mouse_order_count++] = (MouseOrder){ {x, y}, modifiers };
    pthread_mutex_unlock(&event_lock);
}

void recomp_touch_mouse_wheel(float steps) {
    if (!recomp_touch_enabled() || !isfinite(steps)) return;
    pthread_mutex_lock(&event_lock);
    mouse_wheel_steps += steps;
    pthread_mutex_unlock(&event_lock);
}

static void queue_event(TouchEvent event) {
    if (!recomp_touch_enabled()) return;
    pthread_mutex_lock(&event_lock);
    if (event.action == AMOTION_EVENT_ACTION_MOVE && event_count &&
        events[event_count - 1].action == event.action &&
        events[event_count - 1].count == event.count &&
        events[event_count - 1].mouse == event.mouse &&
        events[event_count - 1].pan == event.pan &&
        events[event_count - 1].orbit == event.orbit) {
        events[event_count - 1] = event;
    } else {
        if (event_count == QUEUE_SIZE) {
            events[0] = (TouchEvent){ .action = AMOTION_EVENT_ACTION_CANCEL };
            event_count = 1;
        }
        events[event_count++] = event;
    }
    pthread_mutex_unlock(&event_lock);
}

void recomp_touch_event(int action, int pointers, float x, float y,
                        float second_x, float second_y, int64_t time_ms) {
    queue_event((TouchEvent){ action, pointers, {x, y}, {second_x, second_y}, time_ms, false, false, false });
}

void recomp_touch_mouse_button(int action, float x, float y, int64_t time_ms) {
    queue_event((TouchEvent){ action, 1, {x, y}, {0, 0}, time_ms, true, false, false });
}

void recomp_touch_mouse_pan(int action, float x, float y, int64_t time_ms) {
    queue_event((TouchEvent){ action, 1, {x, y}, {0, 0}, time_ms, false, true, false });
}

void recomp_touch_mouse_orbit(int action, float x, float y, int64_t time_ms) {
    queue_event((TouchEvent){ action, 1, {x, y}, {0, 0}, time_ms, false, false, true });
}

static bool contains(GlesRect rect, Point p) {
    return gles_rect_contains(rect, p.x, p.y);
}

static Pixel map_point(GlesFrame frame, Point p) {
    return gles_frame_map_point(frame, p.x, p.y);
}

static uint32_t call(Cpu *cpu, uint32_t address, uint32_t self,
                     unsigned argc, const uint32_t *args) {
    cpu->ecx = self;
    return recomp_call_guest(cpu, address, argc, args);
}

static uint32_t active_desk(void) {
    uint32_t index = recomp_read32(DeskIndex);
    return recomp_read32(DesksInteractive) && index < 3 ? DeskFirst + index * DeskStride : 0;
}

// 0x650E82 resolves the panel at the head of the desk's stack. We only need
// its handle to detect a popup and to bind a tap to the panel it started on.
static uint32_t top_panel(uint32_t desk) {
    if (!desk || !recomp_read32(desk + 0x18)) return 0;
    uint32_t head = recomp_read32(desk + 4);
    return head ? recomp_read32(head + 8) : 0;
}

static bool message_dialog(uint32_t panel) {
    // The settings and campaign prompts both push this panel, sometimes on
    // different desks. The script can leave the world input enable flag set.
    return panel && panel == recomp_read32(MessageDialog);
}

enum {
    DeskPress = 0x650ead,
    DeskRelease = 0x650f15,
    DeskMove = 0x651159,
    DeskTick = 0x64d827,
    UiViewportX = 0x82bf94,
    UiViewportW = 0x82bf98,
};
static const Pixel off_desk = {-10000, -10000};

void win32_set_cursor_pos(int32_t x, int32_t y);
void win32_clear_cursor_pos(void);
static float guest_float(uint32_t address);

// Panel per-frame tick (0x64d827) normalizes GetCursorPos by full backbuffer
// width, whereas DeskPress/DeskRelease normalize X via 0x650aee using the
// pillarboxed 4:3 menu viewport (UiViewportX/UiViewportW) when active.
// Remapping cursor X here ensures sliders, scrollbars, and hover hit-tests in
// 0x64d827 see the exact same normalized coordinates as DeskPress.
static void desk_set_cursor_inset(GlesFrame frame, Pixel p, int inset);
static void desk_set_cursor(GlesFrame frame, Pixel p) {
    desk_set_cursor_inset(frame, p, 0);
}

// A finger held on the match HUD shows the control's description. `inset`
// keeps that pointer off the window border, where the game edge-scrolls.
static void desk_set_cursor_inset(GlesFrame frame, Pixel p, int inset) {
    if (p.x != off_desk.x || p.y != off_desk.y) {
        float ow = guest_float(UiViewportW);
        if (ow > 0.0f && isfinite(ow)) {
            float ox = guest_float(UiViewportX);
            int w = frame.source.right - frame.source.left;
            if (w > 0 && isfinite(ox)) {
                float norm_x = ((float)p.x - ox) / ow;
                p.x = (int)lroundf(norm_x * (float)w);
            }
        }
    }
    if (inset && (p.x != off_desk.x || p.y != off_desk.y)) {
        int w = frame.source.right - frame.source.left;
        int h = frame.source.bottom - frame.source.top;
        if (w > 2 * inset && h > 2 * inset) {
            p.x = p.x < inset ? inset : p.x > w - 1 - inset ? w - 1 - inset : p.x;
            p.y = p.y < inset ? inset : p.y > h - 1 - inset ? h - 1 - inset : p.y;
        }
    }
    win32_set_cursor_pos(p.x, p.y);
}

enum { HUD_INFO_HOLD_MS = 450, HUD_EDGE_INSET = 1 };
static int64_t monotonic_ms(void);

static void desk_event(Cpu *cpu, uint32_t fn, Pixel p) {
    if (gesture.desk && gesture.desk == active_desk() &&
        gesture.panel == top_panel(gesture.desk)) {
        const uint32_t args[] = { (uint32_t)p.x, (uint32_t)p.y, 0 };
        call(cpu, fn, gesture.desk, 3, args);
    }
}

static void desk_tick(Cpu *cpu) {
    if (gesture.desk && gesture.desk == active_desk() &&
        gesture.panel == top_panel(gesture.desk)) {
        uint32_t panel = call(cpu, 0x650e82, gesture.desk, 0, NULL);
        if (panel >= 0x10000u) {
            call(cpu, DeskTick, panel, 0, NULL);
        }
    }
}

static bool world_ready(uint32_t panel) {
    return recomp_read32(WorldInteractive) && recomp_read32(WorldInput) &&
           recomp_read32(Terrain) && !recomp_read32(ModalDesk) && !message_dialog(panel);
}

static bool world_paused(uint32_t panel) {
    return recomp_read32(Terrain) && recomp_read32(GroupLocked) &&
           recomp_read32(WorldInteractive) &&
           !recomp_read32(ModalDesk) && !message_dialog(panel);
}

static bool hud_hit(Cpu *cpu, Pixel p) {
    const uint32_t args[] = { (uint32_t)p.x, (uint32_t)p.y };
    return !recomp_read32(HudPassThrough) && call(cpu, 0x52f6d1, 0, 2, args);
}

static void world_point(Pixel p) {
    recomp_write32(WorldX, (uint32_t)p.x);
    recomp_write32(WorldY, (uint32_t)p.y);
}

static bool has_selection(void) {
    return recomp_read32(SelectedUnits) || recomp_read32(SelectedBuilding);
}

// A targeting cursor, or the G/F order toggles: the next click is an order,
// even on the player's own unit (guard it, or force-attack it).
static bool order_pending(void) {
    return recomp_read32(Targeting) ||
           (has_selection() && (recomp_read32(GuardMode) || recomp_read32(ForceAttackMode)));
}

static uint32_t pick_unit(Cpu *cpu) {
    const uint32_t args[] = { 0, 0 };
    return call(cpu, 0x536100, WorldInput, 2, args);
}

// A friendly building under the touch, or 0.
static uint32_t friendly_building(Cpu *cpu) {
    uint32_t building = call(cpu, 0x536137, WorldInput, 0, NULL);
    return building && recomp_read32(building + 0x84) == recomp_read32(Player) ? building : 0;
}

static bool friendly_hit(Cpu *cpu) {
    uint32_t unit = pick_unit(cpu);
    if (unit) return recomp_read32(unit + 0x240) == recomp_read32(Player);
    return friendly_building(cpu) != 0;
}

// With units selected, a tap on one of the player's buildings is the
// original right-click on it (enter a training building, repair, deliver,
// garrison). A second tap on the same building within DOUBLE_TAP_MS selects
// it instead, the touch stand-in for the original's left-click.
enum { DOUBLE_TAP_MS = 400 };
static uint32_t last_building_tap;
static int64_t last_building_tap_ms;
static uint32_t last_deselect_ptr;
static int64_t last_deselect_ms;

static void clear_selection(Cpu *cpu) {
    call(cpu, 0x5a73cb, 0, 0, NULL);
    const uint32_t keep_hud = 0;
    call(cpu, 0x5a7826, 0, 1, &keep_hud);
}

static bool double_tap_deselect(Cpu *cpu, int64_t now_ms) {
    uint32_t target = 0;
    uint32_t building = recomp_read32(SelectedBuilding);
    if (building) {
        if (call(cpu, 0x536137, WorldInput, 0, NULL) == building) target = building;
    } else if (recomp_read32(SelectedUnits)) {
        uint32_t unit = pick_unit(cpu);
        if (unit && recomp_read32(unit + 0x240) == recomp_read32(Player) &&
            recomp_read32(unit + 0x3a8)) {
            target = unit;
        }
    }
    if (!target) {
        last_deselect_ptr = 0;
        return false;
    }
    bool second = target == last_deselect_ptr && now_ms - last_deselect_ms <= DOUBLE_TAP_MS;
    if (second) {
        last_deselect_ptr = 0;
        clear_selection(cpu);
        return true;
    }
    last_deselect_ptr = target;
    last_deselect_ms = now_ms;
    return false;
}

static bool selection_has_peasant(Cpu *cpu) {
    if (!recomp_read32(SelectedUnits)) return false;
    cpu->esp -= 4;
    uint32_t iter_addr = cpu->esp;
    recomp_write32(iter_addr, 0);
    bool found = false;
    for (uint32_t unit = call(cpu, 0x5a75d5, 0, 1, &iter_addr); unit;
         unit = call(cpu, 0x5a75f7, 0, 1, &iter_addr)) {
        if (unit < 0x10000u) break;
        uint32_t def = recomp_read32(unit + 0x74);
        if (def >= 0x10000u && recomp_read32(def + 0x54) == 1u) {
            found = true;
            break;
        }
    }
    cpu->esp += 4;
    return found;
}

// True when the touch sits on a rice patch or water source (0x53632f / 0x5361d2)
// so peasants ordered to harvest still farm even when another friendly peasant
// is already standing on that rice or water spot.
static bool resource_harvest_hit(Cpu *cpu) {
    uint32_t prop = call(cpu, 0x53632f, WorldInput, 0, NULL);
    if (prop >= 0x10000u && recomp_read32(prop + 0x74) == 0 && recomp_read32(prop + 0x6c) == 0x37u)
        return true;
    uint32_t terrain_obj = call(cpu, 0x5361d2, WorldInput, 0, NULL);
    if (terrain_obj >= 0x10000u) {
        uint32_t kind = recomp_read32(terrain_obj + 0x5c);
        if (kind == 0x32u || kind == 0x38u) return true;
    }
    return false;
}

static bool order_onto_building(Cpu *cpu, int64_t now_ms) {
    uint32_t sel_units = recomp_read32(SelectedUnits);
    uint32_t sel_bldg = recomp_read32(SelectedBuilding);
    if (!sel_units && !sel_bldg) return false;
    uint32_t unit = pick_unit(cpu);
    // When peasants are selected, allow ordering onto a friendly Water Well /
    // Hut / Keep even if another friendly peasant is walking in front of it.
    if (unit && (!selection_has_peasant(cpu) || recomp_read32(unit + 0x240) != recomp_read32(Player)))
        return false;
    uint32_t building = friendly_building(cpu);
    if (!building || (sel_bldg && !sel_units && building == sel_bldg)) return false;
    bool second = building == last_building_tap && now_ms - last_building_tap_ms <= DOUBLE_TAP_MS;
    last_building_tap = second ? 0 : building;
    last_building_tap_ms = now_ms;
    return !second;
}

static void box_select(void) {
    recomp_write32(BoxX, (uint32_t)gesture.start_pixel.x);
    recomp_write32(BoxY, (uint32_t)gesture.start_pixel.y);
    recomp_write32(BoxActive, 1);
    gesture.box = true;
}

static void clear_box(void) {
    if (gesture.box) {
        recomp_write32(BoxActive, 0);
        recomp_write32(BoxX, 0);
        recomp_write32(BoxY, 0);
        gesture.box = false;
    }
}

// A second order at the same place within DOUBLE_TAP_MS is a run order, as a
// double click is on PC: the game's double-click handler (0x531139) translates
// the modifiers with EDX = 1, which sets the run bits. Further quick taps keep
// running (#33).
static struct { int64_t ms; Point at; bool valid; } last_order;

static bool repeat_order(Point at) {
    int64_t now = monotonic_ms();
    const float slop = 24 * atomic_load(&dp_scale);
    bool again = last_order.valid && now - last_order.ms <= DOUBLE_TAP_MS &&
                 fabsf(at.x - last_order.at.x) <= slop && fabsf(at.y - last_order.at.y) <= slop;
    last_order.valid = true;
    last_order.ms = now;
    last_order.at = at;
    return again;
}

static void smart_order(Cpu *cpu, uint32_t key_modifiers, bool run) {
    const uint32_t hover[] = { 0, 0 };
    call(cpu, 0x533509, WorldInput, 2, hover);
    uint32_t raw_mods = atomic_load(&order_mods) | key_modifiers;
    cpu->edx = run ? 1u : 0u;
    const uint32_t modifiers = call(cpu, 0x530ef1, raw_mods, 0, NULL);
    call(cpu, 0x533571, WorldInput, 1, &modifiers);
}

static void finish_world(Cpu *cpu, int64_t now_ms) {
    if (recomp_read32(Placing)) {
        last_deselect_ptr = 0;
        call(cpu, 0x533feb, 0, 0, NULL);
        call(cpu, 0x53433a, 0, 0, NULL);
        const uint32_t modifiers = 0;
        if (recomp_read32(PlacementValid))
            call(cpu, 0x5347a4, WorldInput, 1, &modifiers);
    } else if (gesture.box) {
        last_deselect_ptr = 0;
        call(cpu, 0x533f0d, WorldInput, 0, NULL);
    } else if (gesture.panning) {
        // 1-finger camera pan: never issue an order or click on release.
    } else if (order_pending()) {
        last_deselect_ptr = 0;
        smart_order(cpu, 0, false);
    } else if (gesture.mouse) {
        // Desktop rules: left click selects; right click (mouse_order) orders.
        last_deselect_ptr = 0;
        call(cpu, 0x533ec9, WorldInput, 0, NULL);
    } else if ((!gesture.dragged && selection_has_peasant(cpu) && resource_harvest_hit(cpu)) ||
               (!gesture.dragged && order_onto_building(cpu, now_ms)) ||
               (has_selection() && !friendly_hit(cpu))) {
        last_deselect_ptr = 0;
        smart_order(cpu, 0, !gesture.dragged && repeat_order(gesture.start));
    } else if (!gesture.dragged && double_tap_deselect(cpu, now_ms)) {
        // Already deselected by double-tap on the selected unit or building.
    } else {
        call(cpu, 0x533ec9, WorldInput, 0, NULL);
    }
}

static int64_t monotonic_ms(void) {
    struct timespec time;
    clock_gettime(CLOCK_MONOTONIC, &time);
    return (int64_t)time.tv_sec * 1000 + time.tv_nsec / 1000000;
}

static void clear_control_group(Cpu *cpu, int slot) {
    if (recomp_read32(GroupLocked) || slot < 0 || slot >= TOUCH_GROUP_COUNT) return;
    const uint32_t args[] = { recomp_read32(Player), cpu->esp - 4 };
    cpu->esp -= 4;
    recomp_write32(cpu->esp, 0);
    for (uint32_t unit = call(cpu, 0x5d5ae6, 0, 2, args); unit;
         unit = call(cpu, 0x5d5aff, 0, 2, args)) {
        if (recomp_read32(unit + 0x36c) == (uint32_t)slot)
            recomp_write32(unit + 0x36c, 0xFFFFFFFFu);
    }
    for (uint32_t building = call(cpu, 0x4db3b7, 0, 2, args); building;
         building = call(cpu, 0x4db3d0, 0, 2, args)) {
        if (recomp_read32(building + 0x25c) == (uint32_t)slot)
            recomp_write32(building + 0x25c, 0xFFFFFFFFu);
    }
    cpu->esp += 4;
    next_group_sample = 0;
}

static void sample_groups(Cpu *cpu) {
    uint32_t panel = top_panel(active_desk());
    if (world_paused(panel)) {
        // Keep the HUD visible while paused via P so the user can resume or open ESC Menu.
        atomic_store(&group_snapshot, (1u << 31) | (1u << 21));
        next_group_sample = 0;
        return;
    }
    if (!world_ready(panel) || recomp_read32(GroupLocked)) {
        atomic_store(&group_snapshot, 0);
        next_group_sample = 0;
        return;
    }
    int64_t now = monotonic_ms();
    if (now < next_group_sample) return;
    next_group_sample = now + 200;

    unsigned occupied = 0;
    const uint32_t args[] = { recomp_read32(Player), cpu->esp - 4 };
    cpu->esp -= 4;
    recomp_write32(cpu->esp, 0);
    for (uint32_t unit = call(cpu, 0x5d5ae6, 0, 2, args); unit;
         unit = call(cpu, 0x5d5aff, 0, 2, args)) {
        uint32_t slot = recomp_read32(unit + 0x36c);
        if (slot < TOUCH_GROUP_COUNT && !recomp_read32(unit + 0x3bc))
            occupied |= 1u << slot;
    }
    // Control groups hold units only (#22). A building put in a group would
    // take over the group's selection and leave its troops uncontrollable,
    // so drop any building's group number however it was assigned.
    for (uint32_t building = call(cpu, 0x4db3b7, 0, 2, args); building;
         building = call(cpu, 0x4db3d0, 0, 2, args)) {
        if (recomp_read32(building + 0x25c) < TOUCH_GROUP_COUNT)
            recomp_write32(building + 0x25c, 0xFFFFFFFFu);
    }
    cpu->esp += 4;
    uint32_t selected = call(cpu, 0x5a7bfd, 0, 0, NULL);
    if (selected < TOUCH_GROUP_COUNT) occupied |= (selected + 1u) << 12;
    if (has_selection()) occupied |= (1u << 16);
    if (recomp_read32(Targeting)) occupied |= (1u << 17);
    atomic_store(&group_snapshot, (1u << 31) | occupied);
}

TouchGroupBar recomp_touch_group_bar(GlesRect safe) {
    if (!atomic_load(&gles_bar_enabled)) return (TouchGroupBar){0};
    unsigned snapshot = atomic_load(&group_snapshot);
    if (!snapshot) return (TouchGroupBar){0};
    float density = atomic_load(&dp_scale);
    int cell = (int)ceilf(30 * density);
    int height = (int)ceilf(38 * density); // forgiving vertical hit area
    int margin = (int)ceilf(4 * density);
    int space = safe.right - safe.left - margin;
    // Keep all ten compact slots (1-9, 0) in one row without clipping.
    if (cell * TOUCH_GROUP_COUNT > space) cell = space / TOUCH_GROUP_COUNT;
    if (cell <= 0 || safe.bottom - safe.top < height + margin) return (TouchGroupBar){0};
    int left = safe.left + margin; // top-left corner
    int top = safe.top + margin;
    return (TouchGroupBar){
        .rect = {left, top, left + cell * TOUCH_GROUP_COUNT, top + height},
        .occupied = snapshot & ((1u << TOUCH_GROUP_COUNT) - 1u),
        .selected = (int)((snapshot >> 12) & 15u) - 1,
        .cell_size = cell,
    };
}

static int group_at(TouchGroupBar bar, Point position) {
    return contains(bar.rect, position) ? (int)(position.x - bar.rect.left) / bar.cell_size : -1;
}

static void group_command(Cpu *cpu, uint32_t command, int slot) {
    if (recomp_read32(GroupLocked)) return;
    // Assign (0x5a793e) and add (0x5a7a3d) take units only, never a building (#22).
    if ((command == 0x5a793e || command == 0x5a7a3d) && !recomp_read32(SelectedUnits)) return;
    uint32_t group = (uint32_t)slot;
    call(cpu, command, 0, 1, &group);
    next_group_sample = 0;
}

static void finish_group(Cpu *cpu, TouchEvent event, int slot,
                         GlesFrame frame, TouchGroupBar bar) {
    if (slot == gesture.slot) {
        bool occupied = (bar.occupied & (1u << slot)) != 0;
        if (event.time_ms - gesture.start_ms >= 450) {
            // Hold: when control group is unselected, holding removes/clears the group;
            // if empty and units are selected, assigns them.
            if (occupied && bar.selected != slot) {
                clear_control_group(cpu, slot);
            } else if (has_selection()) {
                group_command(cpu, 0x5a793e, slot);
            }
            last_group = -1;
            sample_groups(cpu);
        } else if (!occupied) {
            // Empty control group: tap assigns currently selected units to this group.
            if (has_selection()) {
                group_command(cpu, 0x5a793e, slot);
                sample_groups(cpu);
            }
            last_group = -1;
        } else if (has_selection() && bar.selected != slot) {
            // Occupied group + other units selected: tap adds them to this control group.
            group_command(cpu, 0x5a7a3d, slot);
            sample_groups(cpu);
            last_group = -1;
        } else {
            // Occupied group + no selection (or already selected): select / double-tap center.
            if (last_group == slot && event.time_ms - last_group_ms <= 350) {
                uint32_t group = (uint32_t)slot;
                call(cpu, 0x515208, 0, 1, &group);
                last_group = -1;
            } else {
                last_group = slot;
                last_group_ms = event.time_ms;
            }
            group_command(cpu, 0x5a7ab5, slot);
            sample_groups(cpu);
        }
    } else if (slot < 0 && contains(frame.destination, event.first) &&
               (bar.occupied & (1u << gesture.slot))) {
        Pixel p = map_point(frame, event.first);
        if (!hud_hit(cpu, p)) {
            group_command(cpu, 0x5a7ab5, gesture.slot);
            world_point(p);
            if (has_selection()) smart_order(cpu, 0, false);
        }
        last_group = -1;
    }
}

static Point midpoint(TouchEvent event) {
    return (Point){ (event.first.x + event.second.x) * 0.5f,
                    (event.first.y + event.second.y) * 0.5f };
}

static float guest_float(uint32_t address) {
    float value;
    memcpy(&value, guest_ptr(address), sizeof(value));
    return value;
}

static bool terrain_point(Cpu *cpu, Pixel p, Point *out) {
    cpu->esp -= 12;
    const uint32_t args[] = { (uint32_t)p.x, (uint32_t)p.y, cpu->esp };
    bool hit = call(cpu, 0x536072, 0, 3, args) != 0;
    if (hit) *out = (Point){ guest_float(cpu->esp), guest_float(cpu->esp + 4) };
    cpu->esp += 12;
    return hit && isfinite(out->x) && isfinite(out->y);
}

static void pan_camera_points(Cpu *cpu, GlesFrame frame, Point a, Point b) {
    if (!recomp_read32(CameraEnabled) || recomp_read32(CameraLocked)) return;
    if (a.x == b.x && a.y == b.y) return;
    Point from, to;
    if (terrain_point(cpu, map_point(frame, a), &from) &&
        terrain_point(cpu, map_point(frame, b), &to)) {
        cpu->xmm[1].f32[0] = guest_float(CameraX) + from.x - to.x;
        cpu->xmm[2].f32[0] = guest_float(CameraY) + from.y - to.y;
        call(cpu, 0x4c3c6f, 0, 0, NULL);
    }
}

static void set_camera_pitch(float deg) {
    if (!isfinite(deg)) return;
    deg = fminf(fmaxf(deg, 25.0f), 74.0f);
    memcpy(guest_ptr(CameraNextPitch), &deg, sizeof(deg));
    recomp_write32(CameraPitchPending, 1);
}

static void apply_zoom_3d_pitch(float zoom, float lo, float hi) {
    if (!atomic_load(&camera_3d_enabled) || !(hi > lo)) return;
    float u = fminf(fmaxf((hi - zoom) / (hi - lo), 0.0f), 1.0f);
    float s = u * u * (3.0f - 2.0f * u);
    // 40 deg classic RTS overhead at farthest zoom -> smoothly tilts down to
    // 70 deg low-angle 3D perspective when zoomed in (#35).
    set_camera_pitch(40.0f + 30.0f * s);
}

static void orbit_camera_delta(float dx, float dy) {
    if (!recomp_read32(CameraEnabled) || recomp_read32(CameraLocked)) return;
    if (dx != 0.0f) {
        float rotation = guest_float(recomp_read32(CameraRotatePending) ?
                                     CameraNextRotation : CameraRotation);
        rotation = remainderf(rotation + dx * 0.25f, 360.0f);
        memcpy(guest_ptr(CameraNextRotation), &rotation, sizeof(rotation));
        recomp_write32(CameraRotatePending, 1);
    }
    if (dy != 0.0f) {
        float pitch = guest_float(recomp_read32(CameraPitchPending) ?
                                  CameraNextPitch : CameraPitch);
        set_camera_pitch(pitch - dy * 0.2f);
    }
}

static void camera_motion(Cpu *cpu, GlesFrame frame, TouchEvent now) {
    if (!recomp_read32(CameraEnabled) || recomp_read32(CameraLocked)) return;
    TouchEvent before = gesture.previous;
    pan_camera_points(cpu, frame, midpoint(before), midpoint(now));
    Point old_span = { before.second.x - before.first.x, before.second.y - before.first.y };
    Point new_span = { now.second.x - now.first.x, now.second.y - now.first.y };
    float old_dist = hypotf(old_span.x, old_span.y), new_dist = hypotf(new_span.x, new_span.y);
    if (old_dist < 16 || new_dist < 16) return;
    if (atomic_load(&map_rotation_enabled)) {
        float angle = remainderf(atan2f(new_span.y, new_span.x) - atan2f(old_span.y, old_span.x),
                                 6.2831853f);
        // Ignore small changes in finger spacing angle while pinching or panning.
        if (!gesture.twisting) {
            gesture.twist_pending += angle;
            if (fabsf(gesture.twist_pending) >= 0.24f) { // about 14 degrees
                gesture.twisting = true;
                angle = gesture.twist_pending;
            }
        }
        if (gesture.twisting && angle != 0) {
            float rotation = guest_float(recomp_read32(CameraRotatePending) ?
                                         CameraNextRotation : CameraRotation);
            rotation = remainderf(rotation + angle * 57.29578f, 360);
            memcpy(guest_ptr(CameraNextRotation), &rotation, sizeof(rotation));
            recomp_write32(CameraRotatePending, 1);
        }
    }
    if (old_dist != new_dist) {
        // Stay within the game's own zoom range (the one the wheel handler at
        // 0x515599 lerps between). 0x515902 only enforces the much wider
        // script limits, and zooming past them lets the projection builder
        // assert "Vertical FOV is too small" and exit.
        float a = guest_float(CameraZoomNear), b = guest_float(CameraZoomFar);
        float lo = fminf(a, b), hi = fmaxf(a, b);
        float zoom = guest_float(CameraZoom) * old_dist / new_dist;
        if (!(lo > 0 && hi >= lo && isfinite(hi))) return;
        zoom = fminf(fmaxf(isfinite(zoom) ? zoom : hi, lo), hi);
        if (zoom != guest_float(CameraZoom)) {
            cpu->xmm[1].f32[0] = zoom;
            call(cpu, 0x515902, 0, 0, NULL);
            apply_zoom_3d_pitch(zoom, lo, hi);
        }
    }
}

static bool cutscene_skippable(Cpu *cpu) {
    return recomp_read32(UserSkipEnabled) != 0 && call(cpu, 0x4c379a, 0, 0, NULL) != 0;
}

static void trigger_cutscene_skip(Cpu *cpu) {
    const uint32_t args[] = { 1u, 0u, 0u, 0x844510u }; // DIK_ESCAPE
    call(cpu, 0x52c50d, 0, 4, args);
}

static void cancel_gesture(Cpu *cpu) {
    if (gesture.mode == Desk && !gesture.deferred_press && !gesture.hud_hover)
        desk_event(cpu, DeskRelease, off_desk);
    win32_clear_cursor_pos();
    clear_box();
    gesture.panning = false;
    gesture.orbiting = false;
    gesture.placing = false;
    gesture.place_rotating = false;
    gesture.hud_hover = false;
    gesture.hud_reading = false;
    gesture.mode = Idle;
}

static void update_placement_rotation(Cpu *cpu, Pixel finger_pixel, Point finger_screen) {
    world_point(gesture.place_pixel);
    Point target;
    bool rotated = false;
    if (gesture.place_has_world && terrain_point(cpu, finger_pixel, &target)) {
        float dx = target.x - gesture.place_world.x;
        float dy = target.y - gesture.place_world.y;
        if (dx * dx + dy * dy > 0.0625f) {
            float angle = atan2f(dy, dx);
            uint32_t bits;
            memcpy(&bits, &angle, sizeof(bits));
            recomp_write32(PlacementAngle, bits);
            rotated = true;
        }
    }
    if (!rotated) {
        float dx = finger_screen.x - gesture.start.x;
        float dy = finger_screen.y - gesture.start.y;
        if (dx * dx + dy * dy > 1.0f) {
            float angle = atan2f(-dy, dx);
            uint32_t bits;
            memcpy(&bits, &angle, sizeof(bits));
            recomp_write32(PlacementAngle, bits);
        }
    }
    call(cpu, 0x533feb, 0, 0, NULL);
}

static void process(Cpu *cpu, GlesFrame frame, TouchEvent event) {
    if (event.action == AMOTION_EVENT_ACTION_CANCEL) {
        cancel_gesture(cpu);
        return;
    }
    if (frame.destination.right <= frame.destination.left ||
        frame.destination.bottom <= frame.destination.top) {
        cancel_gesture(cpu);
        return;
    }

    bool on_frame = contains(frame.destination, event.first);
    Pixel p = map_point(frame, event.first);
    TouchGroupBar bar = recomp_touch_group_bar(frame.safe);
    int slot = group_at(bar, event.first);
    uint32_t desk = active_desk(), panel = top_panel(desk);
    bool popup = message_dialog(panel);
    bool world = world_ready(panel);
    if (trace_touch && event.action != AMOTION_EVENT_ACTION_MOVE)
        __android_log_print(ANDROID_LOG_INFO, "recomp-touch",
                            "act=%d n=%d at=%.0f,%.0f px=%d,%d frame=%d mode=%d "
                            "desk=%#x panel=%#x popup=%d world=%d deferred=%d",
                            event.action, event.count, event.first.x, event.first.y, p.x, p.y,
                            on_frame, gesture.mode, desk, panel, popup, world,
                            gesture.deferred_press);
    switch (event.action) {
    case AMOTION_EVENT_ACTION_DOWN:
        cancel_gesture(cpu);
        if (!gles_frame_accepts_touch(frame, event.first.x, event.first.y)) break;
        gesture.start = event.first;
        gesture.start_pixel = p;
        gesture.start_ms = event.time_ms;
        gesture.hold_start_ms = monotonic_ms();
        gesture.dragged = false;
        gesture.panning = false;
        gesture.orbiting = false;
        gesture.pan_prev = event.first;
        gesture.placing = false;
        gesture.place_rotating = false;
        gesture.mouse = event.mouse;
        gesture.pan_button = event.pan;
        // A control shown during a skippable cutscene (the campaign scroll's
        // buttons, #30) still gets the tap; only a still hold skips.
        bool skippable = !event.pan && !event.orbit && !popup && cutscene_skippable(cpu);
        gesture.skip_armed = false;
        if (event.orbit) {
            if (world && on_frame && slot < 0 && !hud_hit(cpu, p)) {
                gesture.mode = World;
                gesture.orbiting = true;
            } else {
                gesture.mode = WaitForUp;
            }
        } else if (event.pan) {
            // Middle drag moves the camera over the map and nothing else.
            if (world && on_frame && slot < 0 && !hud_hit(cpu, p)) {
                gesture.mode = World;
                gesture.panning = true;
            } else {
                gesture.mode = WaitForUp;
            }
        } else if (skippable && !(on_frame && panel && (!world || hud_hit(cpu, p)))) {
            gesture.mode = CutsceneSkip;
        } else if (world && slot >= 0) {
            gesture.mode = Group;
            gesture.slot = slot;
        } else if (on_frame) {
            if (panel && (!world || hud_hit(cpu, p))) {
                last_deselect_ptr = 0;
                gesture.mode = Desk;
                gesture.desk = desk;
                gesture.panel = panel;
                gesture.skip_armed = skippable;
                // Only defer press until lift on modal yes/no popups; normal menus
                // (Settings, Skirmish, Main Menu, Options) need immediate press + live
                // motion so sliders (Game Speed, audio) and scrollbars drag & jump properly.
                gesture.deferred_press = popup;
                gesture.hud_hover = !popup && world && !event.mouse;
                gesture.hud_reading = false;
                if (gesture.hud_hover) {
                    // Hover match HUD controls without pressing yet: DeskPress sets
                    // panel+0x10c and dismisses native upgrade/Yin tooltips (0x64bd3b).
                    // Quick tap fires the click on lift; hold or slide reads tooltips.
                    desk_set_cursor_inset(frame, p, HUD_EDGE_INSET);
                    desk_event(cpu, DeskMove, p);
                    desk_tick(cpu);
                } else if (!gesture.deferred_press) {
                    desk_set_cursor_inset(frame, p, world && !event.mouse ? HUD_EDGE_INSET : 0);
                    desk_event(cpu, DeskMove, p);
                    desk_event(cpu, DeskPress, p);
                    desk_tick(cpu);
                }
            } else if (world && !call(cpu, 0x4e49bf, 0, 0, NULL)) {
                gesture.mode = World;
                world_point(p);
                if (recomp_read32(Placing)) {
                    gesture.placing = true;
                    gesture.place_pixel = p;
                    gesture.place_has_world = terrain_point(cpu, p, &gesture.place_world);
                    call(cpu, 0x533feb, 0, 0, NULL);
                }
            }
        }
        break;
    case AMOTION_EVENT_ACTION_POINTER_DOWN:
        if (gesture.mode == Desk && gesture.deferred_press) {
            gesture.mode = WaitForUp;
        } else if (gesture.mode == CutsceneSkip) {
            gesture.mode = WaitForUp;
        } else if (world && event.count == 2 && gesture.mode == World) {
            clear_box();
            gesture.panning = false;
            gesture.placing = false;
            gesture.place_rotating = false;
            gesture.mode = Camera;
            gesture.previous = event;
            gesture.two_finger_tap = true;
            gesture.two_start_ms = event.time_ms;
            gesture.two_a = event.first;
            gesture.two_b = event.second;
            gesture.twist_pending = 0;
            gesture.twisting = false;
        } else if (gesture.mode == Camera) {
            gesture.two_finger_tap = false;
            gesture.mode = WaitForUp;
        }
        break;
    case AMOTION_EVENT_ACTION_POINTER_UP:
        if (gesture.mode == Camera) {
            if (world && gesture.two_finger_tap &&
                event.time_ms - gesture.two_start_ms <= 300 && has_selection()) {
                last_deselect_ptr = 0;
                clear_selection(cpu);
            }
            gesture.two_finger_tap = false;
            gesture.mode = WaitForUp;
        }
        break;
    case AMOTION_EVENT_ACTION_MOVE:
    case AMOTION_EVENT_ACTION_UP: {
        bool ended = event.action == AMOTION_EVENT_ACTION_UP;
        const float slop = 8 * atomic_load(&dp_scale);
        gesture.dragged |= fabsf(event.first.x - gesture.start.x) > slop ||
                           fabsf(event.first.y - gesture.start.y) > slop;
        switch (gesture.mode) {
        case Desk: {
            Pixel target = on_frame ? p : off_desk;
            if (gesture.hud_hover) {
                int64_t held_ms = monotonic_ms() - gesture.hold_start_ms;
                if (!ended) {
                    if (gesture.dragged && !gesture.hud_reading && held_ms < 250) {
                        // Immediate drag on match HUD (e.g. minimap pan): engage press now.
                        gesture.hud_hover = false;
                        desk_set_cursor_inset(frame, gesture.start_pixel, HUD_EDGE_INSET);
                        desk_event(cpu, DeskMove, gesture.start_pixel);
                        desk_event(cpu, DeskPress, gesture.start_pixel);
                        desk_set_cursor_inset(frame, target, HUD_EDGE_INSET);
                        desk_event(cpu, DeskMove, target);
                        desk_tick(cpu);
                    } else {
                        if (held_ms >= HUD_INFO_HOLD_MS) gesture.hud_reading = true;
                        desk_set_cursor_inset(frame, target, HUD_EDGE_INSET);
                        desk_event(cpu, DeskMove, target);
                        desk_tick(cpu);
                    }
                } else {
                    bool read_only = gesture.hud_reading || gesture.dragged || held_ms >= HUD_INFO_HOLD_MS;
                    if (read_only || !on_frame) {
                        desk_set_cursor(frame, off_desk);
                        desk_event(cpu, DeskMove, off_desk);
                        desk_tick(cpu);
                        win32_clear_cursor_pos();
                    } else {
                        desk_set_cursor(frame, target);
                        desk_event(cpu, DeskMove, target);
                        desk_event(cpu, DeskPress, target);
                        desk_tick(cpu);
                        desk_event(cpu, DeskRelease, target);
                        win32_clear_cursor_pos();
                    }
                    gesture.hud_hover = false;
                    gesture.hud_reading = false;
                }
            } else if (gesture.deferred_press) {
                if (ended && on_frame) {
                    desk_set_cursor(frame, gesture.start_pixel);
                    desk_event(cpu, DeskMove, gesture.start_pixel);
                    desk_event(cpu, DeskPress, gesture.start_pixel);
                    desk_tick(cpu);
                    desk_set_cursor(frame, p);
                    desk_event(cpu, DeskRelease, p);
                }
                if (ended) win32_clear_cursor_pos();
            } else if (ended) {
                // Holding a match HUD button shows its description; lifting
                // after that must not press it, so release away from it.
                bool read_only = world && !gesture.mouse && !gesture.dragged &&
                                 monotonic_ms() - gesture.hold_start_ms >= HUD_INFO_HOLD_MS;
                if (read_only) {
                    desk_event(cpu, DeskRelease, off_desk);
                    win32_clear_cursor_pos();
                } else {
                    desk_set_cursor(frame, target);
                    desk_event(cpu, DeskMove, target);
                    desk_tick(cpu);
                    desk_event(cpu, DeskRelease, target);
                    if (!gesture.mouse) win32_clear_cursor_pos();
                }
            } else {
                desk_set_cursor_inset(frame, target, world && !gesture.mouse ? HUD_EDGE_INSET : 0);
                desk_event(cpu, DeskMove, target);
                desk_tick(cpu);
            }
            break;
        }
        case World:
            if (!world) break;
            if (gesture.placing && recomp_read32(Placing)) {
                world_point(gesture.place_pixel);
                if (gesture.dragged && !ended) {
                    gesture.place_rotating = true;
                    update_placement_rotation(cpu, p, event.first);
                }
                if (ended && on_frame && !hud_hit(cpu, p) &&
                    !call(cpu, 0x4e49bf, 0, 0, NULL)) {
                    finish_world(cpu, event.time_ms);
                }
                break;
            }
            if (gesture.mouse && gesture.dragged && !gesture.box && !order_pending())
                box_select();
            if (gesture.box) {
                world_point(p);
                if (ended && !call(cpu, 0x4e49bf, 0, 0, NULL)) {
                    finish_world(cpu, event.time_ms);
                }
                break;
            }
            if (gesture.orbiting) {
                if (!ended) {
                    orbit_camera_delta(event.first.x - gesture.pan_prev.x,
                                       event.first.y - gesture.pan_prev.y);
                    gesture.pan_prev = event.first;
                }
                break;
            }
            if (gesture.pan_button ||
                (gesture.dragged && !recomp_read32(Placing) && !order_pending())) {
                gesture.panning = true;
                if (!ended) {
                    pan_camera_points(cpu, frame, gesture.pan_prev, event.first);
                    gesture.pan_prev = event.first;
                }
                break;
            }
            world_point(p);
            if (ended && slot >= 0 && has_selection()) {
                group_command(cpu, 0x5a7a3d, slot);
            } else if (slot < 0 && on_frame && !hud_hit(cpu, p) &&
                       !call(cpu, 0x4e49bf, 0, 0, NULL)) {
                if (ended) finish_world(cpu, event.time_ms);
            }
            break;
        case Group:
            if (ended && world) finish_group(cpu, event, slot, frame, bar);
            break;
        case Camera:
            if (!ended && world && event.count == 2) {
                if (gesture.two_finger_tap) {
                    const float tap_slop = 16 * atomic_load(&dp_scale);
                    if (fabsf(event.first.x - gesture.two_a.x) > tap_slop ||
                        fabsf(event.first.y - gesture.two_a.y) > tap_slop ||
                        fabsf(event.second.x - gesture.two_b.x) > tap_slop ||
                        fabsf(event.second.y - gesture.two_b.y) > tap_slop) {
                        gesture.two_finger_tap = false;
                    }
                }
                if (!gesture.two_finger_tap) {
                    camera_motion(cpu, frame, event);
                }
                gesture.previous = event;
            }
            break;
        case CutsceneSkip: {
            const float hold_slop = 24 * atomic_load(&dp_scale);
            if (fabsf(event.first.x - gesture.start.x) > hold_slop ||
                fabsf(event.first.y - gesture.start.y) > hold_slop) {
                gesture.mode = WaitForUp;
            }
            break;
        }
        default: break;
        }
        if (ended) {
            clear_box();
            gesture.panning = false;
            gesture.orbiting = false;
            gesture.placing = false;
            gesture.place_rotating = false;
            gesture.mode = Idle;
        }
        break;
    }
    default: break;
    }
}

static uint32_t focused_edit_box(Cpu *cpu) {
    uint32_t desk = active_desk();
    if (!desk) return 0;
    uint32_t panel = call(cpu, 0x650e82, desk, 0, NULL);
    if (panel < 0x10000u) return 0;
    uint32_t ctrl = recomp_read32(panel + 0x100);
    if (ctrl < 0x10000u) return 0;
    uint32_t vtable = recomp_read32(ctrl);
    uint32_t get_type = vtable >= 0x10000u ? recomp_read32(vtable + 4) : 0;
    if (get_type < 0x10000u) return 0;
    if (call(cpu, get_type, ctrl, 0, NULL) != 3u) return 0;
    if (recomp_read32(ctrl + 0x170) != 0) return 0; // read-only
    if (recomp_read32(ctrl + 0x358) == 0) return 0; // inactive / no font
    return ctrl;
}

static uint32_t last_edit_ctrl;
static uint32_t next_text_serial = 1;

static void update_text_input(Cpu *cpu, bool tapped_edit_area) {
    uint32_t edit = focused_edit_box(cpu);
    if (!edit) {
        last_edit_ctrl = 0;
        atomic_store(&text_input_serial, 0);
        return;
    }
    if (edit != last_edit_ctrl || tapped_edit_area) {
        last_edit_ctrl = edit;
        uint32_t s = next_text_serial++;
        if (next_text_serial == 0) next_text_serial = 1;
        atomic_store(&text_input_serial, s);
    }
}

static bool point_near_control(uint32_t ctrl, GlesFrame frame, Pixel p) {
    int sw = frame.source.right - frame.source.left;
    int sh = frame.source.bottom - frame.source.top;
    if (sw <= 0 || sh <= 0) return true;
    float ex = guest_float(ctrl + 0x1c);
    float ey = guest_float(ctrl + 0x20);
    float ew = guest_float(ctrl + 0x74);
    float eh = guest_float(ctrl + 0x78);
    if (!(isfinite(ex) && isfinite(ey) && isfinite(ew) && isfinite(eh) &&
          ew > 0.01f && ew <= 1.0f && eh > 0.005f && eh <= 1.0f)) {
        return true;
    }
    float nx = (float)(p.x - frame.source.left) / (float)sw;
    float ny = (float)(p.y - frame.source.top) / (float)sh;
    return nx >= ex - 0.02f && nx <= ex + ew + 0.02f &&
           ny >= ey - 0.02f && ny <= ey + eh + 0.02f;
}

// On displays wider than 16:9, the game's 0x545fb1 moves the five main-menu
// labels toward the centre: x = (x - 0.5) * s + 0.5 with s = (16/9) / aspect.
// It scales the label box's left edge but not its width, so the text lands
// (w/2)(1 - s) right of its icon. It also reads the current position, and
// the main menu runs it again when you come back from a mission or skirmish,
// so the labels crept further in each time ("Quit" ended up against
// "Options", #28). This keeps each label's original position and places it
// where scaling its centre would: x = g(x0) - (w/2)(1 - s).
enum { VideoWidthGlobal = 0x7d8b94, VideoHeightGlobal = 0x7d8b98 };
static struct { uint32_t ctrl; float original, placed; } menu_labels[5];

// About 4 px at 2280 wide: allows for pixel snapping in the setter, and is far
// below the 0.02+ step one rescale makes.
static bool near_x(float a, float b) { return fabsf(a - b) < 0.002f; }

static void fix_main_menu_labels(Cpu *cpu) {
    uint32_t menu_id = recomp_read32(0x7ddcb8);
    if (!menu_id) return;
    if (!call(cpu, 0x651628, 0, 1, &menu_id)) return;

    // The same mode size the game's scaling read (0x67eac5 for the mobile mode).
    uint32_t width = recomp_read32(VideoWidthGlobal), height = recomp_read32(VideoHeightGlobal);
    if (!width || !height) return;
    float aspect = (float)width / (float)height;
    if (aspect <= 1.778777838f) return;  // the game leaves 16:9 and narrower alone
    const float scale = 1.777777791f / aspect;

    // The Yin Yang gear radius is ~0.240 of screen height; reserve 0.252/aspect
    // from screen center x = 0.5 on each side so the labels have clean margin.
    const float half_gap = 0.252f / aspect;
    const uint32_t label_globals[5] = {
        0x7ddd54u, 0x7ddd58u, 0x7ddd50u, 0x7ddd48u, 0x7ddd4cu
    };
    for (int i = 0; i < 5; ++i) {
        uint32_t wrapper = recomp_read32(label_globals[i]);
        uint32_t ctrl = wrapper ? recomp_read32(wrapper + 8) : 0;
        if (!ctrl) {
            menu_labels[i].ctrl = 0;
            continue;
        }
        float x = guest_float(ctrl + 0x1c);
        float y = guest_float(ctrl + 0x20);
        float w = guest_float(ctrl + 0x74);
        if (!(isfinite(x) && isfinite(y) && isfinite(w) && w > 0.0f && w < 0.5f)) continue;
        float original;
        if (menu_labels[i].ctrl == ctrl &&
            (near_x(x, menu_labels[i].placed) ||
             near_x(x, (menu_labels[i].placed - 0.5f) * scale + 0.5f) ||
             near_x(x, (menu_labels[i].original - 0.5f) * scale + 0.5f))) {
            // Ours, ours scaled again, or the same layout scaled once more.
            original = menu_labels[i].original;
        } else {
            // A new layout the game has scaled once.
            original = (x - 0.5f) / scale + 0.5f;
        }
        float new_x = (original - 0.5f) * scale + 0.5f - 0.5f * w * (1.0f - scale);
        if (y >= 0.42f && y <= 0.62f) {  // middle row: Multiplayer and Load Game
            if (new_x + w * 0.5f < 0.5f) {
                float max_right = 0.5f - half_gap;
                if (new_x + w > max_right) new_x = max_right - w;
            } else {
                float min_left = 0.5f + half_gap;
                if (new_x < min_left) new_x = min_left;
            }
        }
        menu_labels[i].ctrl = ctrl;
        menu_labels[i].original = original;
        menu_labels[i].placed = new_x;
        if (fabsf(new_x - x) > 0.0005f) {
            uint32_t vt = recomp_read32(ctrl);
            uint32_t set_pos = vt ? recomp_read32(vt + 0x18) : 0;
            if (set_pos) {
                uint32_t xb, yb;
                memcpy(&xb, &new_x, sizeof(xb));
                memcpy(&yb, &y, sizeof(yb));
                const uint32_t args[] = { xb, yb };
                call(cpu, set_pos, ctrl, 2, args);
            }
        }
    }
}

// Zoom by wheel steps inside the same range the pinch gesture uses.
static void mouse_wheel_zoom(Cpu *cpu, float steps) {
    uint32_t panel = top_panel(active_desk());
    if (!steps || !world_ready(panel) || !recomp_read32(CameraEnabled) ||
        recomp_read32(CameraLocked))
        return;
    float a = guest_float(CameraZoomNear), b = guest_float(CameraZoomFar);
    float lo = fminf(a, b), hi = fmaxf(a, b);
    if (!(lo > 0 && hi >= lo && isfinite(hi))) return;
    float current = guest_float(CameraZoom);
    float zoom = current * powf(0.9f, steps);  // wheel up zooms in
    zoom = fminf(fmaxf(isfinite(zoom) ? zoom : hi, lo), hi);
    if (zoom != current) {
        cpu->xmm[1].f32[0] = zoom;
        call(cpu, 0x515902, 0, 0, NULL);
        apply_zoom_3d_pitch(zoom, lo, hi);
    }
}

// Right click: the original contextual order for the current selection at the
// pointer. Ignored over the HUD, during placement, or mid-gesture.
static void mouse_order(Cpu *cpu, GlesFrame frame, MouseOrder order) {
    Point at = order.at;
    uint32_t panel = top_panel(active_desk());
    if (gesture.mode != Idle || !world_ready(panel) || recomp_read32(Placing)) return;
    if (!contains(frame.destination, at) || !gles_frame_accepts_touch(frame, at.x, at.y)) return;
    Pixel p = map_point(frame, at);
    if (hud_hit(cpu, p)) return;
    // As on PC, a right click while an ability or command cursor is armed
    // cancels it (the game's own reset, 0x52fd44(0, 0xFFFF)) instead of aiming
    // it. Aiming stays on the left button; an armed cursor that is never
    // cancelled turns every left click into an order (#32).
    if (recomp_read32(Targeting)) {
        const uint32_t reset[] = { 0u, 0xFFFFu };
        call(cpu, 0x52fd44, 0, 2, reset);
        return;
    }
    world_point(p);
    if (has_selection()) {
        last_deselect_ptr = 0;
        smart_order(cpu, order.modifiers, repeat_order(at));
    }
}

void recomp_touch_frame(Cpu *cpu) {
    if (!recomp_touch_enabled()) return;
    TouchEvent batch[QUEUE_SIZE];
    TouchKey key_batch[KEY_QUEUE_SIZE];
    MouseOrder order_batch[MOUSE_ORDER_QUEUE_SIZE];
    pthread_mutex_lock(&event_lock);
    unsigned ocount = mouse_order_count;
    memcpy(order_batch, mouse_orders, ocount * sizeof(*mouse_orders));
    mouse_order_count = 0;
    bool moved = hover_changed;
    Point hover = mouse_hover;
    hover_changed = false;
    float wheel = mouse_wheel_steps;
    mouse_wheel_steps = 0;
    unsigned count = event_count;
    memcpy(batch, events, count * sizeof(*events));
    event_count = 0;
    unsigned kcount = key_event_count;
    memcpy(key_batch, key_events, kcount * sizeof(*key_events));
    key_event_count = 0;
    pthread_mutex_unlock(&event_lock);

    // Inserted between guest instructions. Keep the caller's whole register
    // file, including the lazy flags, just as it was before the touch tick.
    Cpu saved = *cpu;
    fix_main_menu_labels(cpu);
    sample_groups(cpu);
    bool tapped_edit = false;
    if (count) {
        GlesFrame frame = gles_presented_frame();
        for (unsigned i = 0; i < count; ++i) {
            bool was_desk_up = (batch[i].action == AMOTION_EVENT_ACTION_UP &&
                                gesture.mode == Desk);
            process(cpu, frame, batch[i]);
            if (was_desk_up) {
                uint32_t edit = focused_edit_box(cpu);
                if (edit && contains(frame.destination, batch[i].first)) {
                    Pixel p = map_point(frame, batch[i].first);
                    if (point_near_control(edit, frame, p)) tapped_edit = true;
                }
            }
        }
        sample_groups(cpu);
    }
    if (atomic_exchange(&camera_reset_pending, false) &&
        world_ready(top_panel(active_desk())) &&
        recomp_read32(CameraEnabled) && !recomp_read32(CameraLocked)) {
        float zero = 0.0f;
        set_camera_pitch(40.0f);
        memcpy(guest_ptr(CameraNextRotation), &zero, sizeof(zero));
        recomp_write32(CameraRotatePending, 1);
    }
    if (moved && gesture.mode == Idle) {
        GlesFrame frame = gles_presented_frame();
        // (-1, -1) is the pointer leaving the window. Elsewhere outside the
        // image (black bars, a display cutout) or within an edge margin, snap
        // to the exact edge pixel so pushing the pointer to the screen edge
        // reliably scrolls the camera as on PC (#32, #36).
        if (hover.x >= 0 && hover.y >= 0 &&
            frame.destination.right > frame.destination.left &&
            frame.destination.bottom > frame.destination.top) {
            Pixel p = map_point(frame, hover);
            if (world_ready(top_panel(active_desk()))) {
                float edge_x = 16.0f * atomic_load(&dp_scale);
                float edge_y = 12.0f * atomic_load(&dp_scale);
                int left_edge = frame.destination.left;
                int right_edge = frame.destination.right;
                int top_edge = frame.destination.top;
                int bottom_edge = frame.destination.bottom;
                if (frame.safe.right > frame.safe.left) {
                    if (frame.safe.left > left_edge) left_edge = frame.safe.left;
                    if (frame.safe.right < right_edge) right_edge = frame.safe.right;
                }
                if (frame.safe.bottom > frame.safe.top) {
                    if (frame.safe.top > top_edge) top_edge = frame.safe.top;
                    if (frame.safe.bottom < bottom_edge) bottom_edge = frame.safe.bottom;
                }
                if (hover.x <= left_edge + edge_x) p.x = frame.source.left;
                else if (hover.x >= right_edge - 1.0f - edge_x) {
                    p.x = frame.source.right - 1;
                    int vw = (int)recomp_read32(VideoWidthGlobal);
                    if (vw - 1 > p.x) p.x = vw - 1;
                }
                if (hover.y <= top_edge + edge_y) p.y = frame.source.top;
                else if (hover.y >= bottom_edge - 1.0f - edge_y) {
                    p.y = frame.source.bottom - 1;
                    int vh = (int)recomp_read32(VideoHeightGlobal);
                    if (vh - 1 > p.y) p.y = vh - 1;
                }
                win32_set_cursor_pos(p.x, p.y);
                world_point(p);
                if (gesture.mode == Idle && !hud_hit(cpu, p) && !call(cpu, 0x4e49bf, 0, 0, NULL)) {
                    // Move the building preview (and its validity) with the pointer.
                    if (recomp_read32(Placing)) call(cpu, 0x533feb, 0, 0, NULL);
                }
            } else desk_set_cursor(frame, p);
        } else {
            win32_clear_cursor_pos();
            if (world_ready(top_panel(active_desk())) &&
                frame.source.right > frame.source.left &&
                frame.source.bottom > frame.source.top) {
                world_point((Pixel){
                    (frame.source.left + frame.source.right) / 2,
                    (frame.source.top + frame.source.bottom) / 2
                });
            }
        }
    }
    if (ocount) {
        GlesFrame frame = gles_presented_frame();
        for (unsigned i = 0; i < ocount; ++i) mouse_order(cpu, frame, order_batch[i]);
        sample_groups(cpu);
    }
    mouse_wheel_zoom(cpu, wheel);
    for (unsigned i = 0; i < kcount; ++i) {
        TouchKey k = key_batch[i];
        switch (k.kind) {
        case TOUCH_KEY_CHAR: {
            const uint32_t args[] = { k.ch, 0x844510u };
            call(cpu, 0x52f079, 0, 2, args);
            break;
        }
        case TOUCH_KEY_BACKSPACE: {
            const uint32_t args[] = { 0u, 0u, 0u, 0x844510u };
            call(cpu, 0x52f0c1, 0, 4, args);
            break;
        }
        case TOUCH_KEY_DELETE: {
            const uint32_t args[] = { 0u, 0u, 0u, 0x844510u };
            call(cpu, 0x52f0fe, 0, 4, args);
            break;
        }
        case TOUCH_KEY_ENTER: {
            const uint32_t down[] = { 0x1cu, 1u, 0u, 0x844510u };
            const uint32_t up[]   = { 0x1cu, 0u, 0u, 0x844510u };
            call(cpu, 0x52f1f2, 0, 4, down);
            call(cpu, 0x52f238, 0, 4, up);
            break;
        }
        case TOUCH_KEY_GROUP_TAP:
        case TOUCH_KEY_GROUP_HOLD: {
            int slot = (int)k.ch;
            if (slot < 0 || slot >= TOUCH_GROUP_COUNT) break;
            if (!world_ready(top_panel(active_desk())) || recomp_read32(GroupLocked)) break;
            next_group_sample = 0;
            sample_groups(cpu);
            unsigned snap = atomic_load(&group_snapshot);
            bool occupied = (snap & (1u << slot)) != 0;
            int selected = (int)((snap >> 12) & 15u) - 1;
            int64_t now_ms = monotonic_ms();
            if (k.kind == TOUCH_KEY_GROUP_HOLD) {
                // When control group is unselected, holding removes/clears it;
                // if empty and units are selected, assigns them.
                if (occupied && selected != slot) {
                    clear_control_group(cpu, slot);
                } else if (!occupied && has_selection()) {
                    group_command(cpu, 0x5a793e, slot);
                }
                last_group = -1;
            } else if (!occupied) {
                // Empty control group: tap assigns selected units.
                if (has_selection()) {
                    group_command(cpu, 0x5a793e, slot);
                }
                last_group = -1;
            } else if (has_selection() && selected != slot) {
                // Occupied group + other units selected: tap adds them to the group.
                group_command(cpu, 0x5a7a3d, slot);
                last_group = -1;
            } else if (selected == slot) {
                // Already selected: rapid second tap after selecting centers camera,
                // otherwise tapping the selected group again deselects it.
                if (slot == last_group && now_ms - last_group_ms <= 380) {
                    call(cpu, 0x515208, 0, 0, NULL);
                    last_group = -1;
                } else {
                    clear_selection(cpu);
                    last_group = -1;
                }
            } else {
                // Occupied group with nothing selected: tap selects it (next tap within 380ms centers).
                group_command(cpu, 0x5a7ab5, slot);
                last_group = slot;
                last_group_ms = now_ms;
            }
            next_group_sample = 0;
            sample_groups(cpu);
            break;
        }
        case TOUCH_KEY_HOTKEY: {
            uint32_t panel = top_panel(active_desk());
            bool paused = world_paused(panel);
            if (k.ch == 29u) { // ESC - Open In-Game Menu (or close active modal menu)
                cancel_gesture(cpu);
                if (world_ready(panel) || paused) {
                    const uint32_t args[4] = { 0u, 0u, 0u, 0u };
                    call(cpu, 0x51ab58u, 0, 4, args); // PC in-game ESC -> System/Options Menu
                } else {
                    const uint32_t esc_args[] = { 1u, 0u, 0u, 0x844510u }; // DIK_ESCAPE -> DeskManager
                    call(cpu, 0x52c50d, 0, 4, esc_args);
                }
                next_group_sample = 0;
                sample_groups(cpu);
                break;
            }
            if (k.ch == 20u && paused) { // P - Resume from Pause
                const uint32_t pargs[4] = { 0u, 0u, 0u, 0u };
                call(cpu, 0x51a81cu, 0, 4, pargs);
                next_group_sample = 0;
                sample_groups(cpu);
                break;
            }
            if (!world_ready(panel)) break;
            static const uint32_t kHotkeyVa[] = {
                0x000000u,
                0x519fc0u, //  1: B        - Toggle Battle Gear
                0x51a659u, //  2: F        - Force Attack
                0x51a695u, //  3: G        - Guard
                0x51a989u, //  4: S        - Stop
                0x51a7afu, //  5: N        - Stand Ground
                0x51a7e1u, //  6: O        - Make Passive
                0x51a635u, //  7: D        - Dismount
                0x51a925u, //  8: R        - Repair Cursor
                0x51a9d6u, //  9: W        - Water Rice Cursor
                0x51a727u, // 10: I        - Cycle Idle Peasants
                0x51af7au, // 11: Ctrl+I   - Select All Idle Peasants
                0x51a6d1u, // 12: H        - Cycle Peasant Huts
                0x51aedcu, // 13: Shift+A  - Select All Units on Screen
                0x51af69u, // 14: Shift+C  - Select All Combat Units on Screen
                0x51a78au, // 15: M        - Cycle Combat Alerts
                0x51a648u, // 16: E        - Cycle Fire Alerts
                0x51ab91u, // 17: Space    - Cycle Recent Message Locations
                0x51aba2u, // 18: Bksp     - Center on Selected Object
                0x51a9bbu, // 19: T        - Tech Tree
                0x51a81cu, // 20: P        - Pause
                0x51a440u, // 21: V        - Toggle Auto Peasant Creation
                0x51a58au, // 22: U        - Cancel Training
                0x51a5efu, // 23: Shift+D  - Demolish Building
                0x51b1c8u, // 24: Shift+S  - Quick Save
                0x51b288u, // 25: Shift+L  - Quick Load
                0x51a538u, // 26: Q        - Buy Technique 1
                0x51a54cu, // 27: A        - Buy Technique 2
                0x51a560u, // 28: Z        - Buy Technique 3
            };
            if (k.ch >= 1 && k.ch < (uint32_t)(sizeof(kHotkeyVa) / sizeof(kHotkeyVa[0]))) {
                const uint32_t args[4] = { 0u, 0u, 0u, 0u };
                call(cpu, kHotkeyVa[k.ch], 0, 4, args);
                next_group_sample = 0;
                sample_groups(cpu);
            }
            break;
        }
        default: break;
        }
    }
    if (atomic_exchange(&back_pending, false)) {
        cancel_gesture(cpu);
        uint32_t panel = top_panel(active_desk());
        if (cutscene_skippable(cpu)) {
            const uint32_t args[] = { 1u, 0u, 0u, 0x844510u }; // DIK_ESCAPE -> skip cutscene
            call(cpu, 0x52c50d, 0, 4, args);
        } else if (world_paused(panel)) {
            const uint32_t pargs[4] = { 0u, 0u, 0u, 0u };
            call(cpu, 0x51a81cu, 0, 4, pargs);
        } else if (world_ready(panel)) {
            const uint32_t args[4] = { 0u, 0u, 0u, 0u };
            call(cpu, 0x51ab58u, 0, 4, args); // Open In-Game Menu
        } else {
            const uint32_t args[] = { 1u, 0u, 0u, 0x844510u }; // DIK_ESCAPE -> DeskManager
            call(cpu, 0x52c50d, 0, 4, args);
        }
        next_group_sample = 0;
        sample_groups(cpu);
    }
    update_text_input(cpu, tapped_edit);
    // Touch only: a mouse draws its box as soon as it drags.
    if (gesture.mode == World && !gesture.mouse && !gesture.dragged && !gesture.panning &&
        !gesture.box && !gesture.placing && !recomp_read32(Placing) &&
        !order_pending()) {
        uint32_t desk = active_desk(), panel = top_panel(desk);
        if (world_ready(panel) && monotonic_ms() - gesture.hold_start_ms >= 240) {
            box_select();
        }
    }
    if (gesture.mode == Desk && gesture.skip_armed) {
        if (gesture.dragged || !cutscene_skippable(cpu)) {
            gesture.skip_armed = false;
        } else if (monotonic_ms() - gesture.hold_start_ms >= 750) {
            // Let go of the control without clicking it, then skip.
            desk_event(cpu, DeskRelease, off_desk);
            win32_clear_cursor_pos();
            trigger_cutscene_skip(cpu);
            gesture.mode = WaitForUp;
        }
    }
    if (gesture.mode == CutsceneSkip) {
        if (!cutscene_skippable(cpu)) {
            gesture.mode = Idle;
        } else if (monotonic_ms() - gesture.hold_start_ms >= 750) {
            trigger_cutscene_skip(cpu);
            gesture.mode = WaitForUp;
        }
    }
    *cpu = saved;
}
