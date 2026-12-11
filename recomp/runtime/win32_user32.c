// Host implementations of the USER32 imports.
//
// On Android there is exactly one window: the activity's surface, always
// fullscreen. So window creation, sizing, z-order and activation collapse to
// bookkeeping on a single record, and the functions that would move or restack
// a desktop window succeed without doing anything, which is accurate here.
//
// Input is deliberately absent from this file. The port drives the game
// through its own command functions rather than by synthesizing mouse and
// keyboard messages, so the message pump carries only real window events and
// the cursor and key-state queries report a neutral, unused device. See
// docs/TOUCH_UX.md.
#include "recomp_runtime.h"
#include "win32_abi.h"
#include "gles_platform.h"

#include <pthread.h>
#include <stdio.h>
#include <stdatomic.h>
#include <string.h>

uint32_t guest_alloc_zeroed(uint32_t size);

// ---------------------------------------------------------------------------
// The window
// ---------------------------------------------------------------------------
#define MAIN_WINDOW 0x00010001u
#define WM_ACTIVATEAPP 0x001cu

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t wndproc;     // guest WNDPROC registered by RegisterClassA
    bool     created;
} Window;

static Window g_window = { 1920, 1080, 0, 0 };
static _Atomic bool g_active = true;
static _Atomic bool g_cursor_override = false;
static _Atomic int32_t g_cursor_x = 0;
static _Atomic int32_t g_cursor_y = 0;

void win32_set_cursor_pos(int32_t x, int32_t y) {
    atomic_store(&g_cursor_x, x);
    atomic_store(&g_cursor_y, y);
    atomic_store(&g_cursor_override, true);
}

void win32_clear_cursor_pos(void) {
    atomic_store(&g_cursor_override, false);
}

static void post_message(uint32_t hwnd, uint32_t message, uint32_t wparam, uint32_t lparam);

// WNDCLASSA on x86: style, lpfnWndProc, cbClsExtra, cbWndExtra, hInstance,
// hIcon, hCursor, hbrBackground, lpszMenuName, lpszClassName.
WIN32_IMPORT(user32, RegisterClassA) {
    uint32_t wndclass = ARG32(0);
    g_window.wndproc = recomp_read32(wndclass + 4);
    return_stdcall(cpu, 1, 1);   // a non-zero class atom
}

WIN32_IMPORT(user32, CreateWindowExA) {
    gles_display_size(&g_window.width, &g_window.height);
    int32_t width = ARG32(6), height = ARG32(7);
    if (width > 0) g_window.width = width;
    if (height > 0) g_window.height = height;
    g_window.created = true;
    post_message(MAIN_WINDOW, WM_ACTIVATEAPP, atomic_load(&g_active), 0);
    return_stdcall(cpu, MAIN_WINDOW, 12);
}

WIN32_IMPORT(user32, DestroyWindow) {
    g_window.created = 0;
    return_stdcall(cpu, 1, 1);
}

WIN32_IMPORT(user32, FindWindowA) {
    // Reporting no existing window is what a first launch sees, and is what
    // the guest's single-instance check expects.
    return_stdcall(cpu, 0, 2);
}

WIN32_IMPORT(user32, GetActiveWindow) {
    return_stdcall(cpu, g_window.created && atomic_load(&g_active) ? MAIN_WINDOW : 0, 0);
}
WIN32_IMPORT(user32, GetForegroundWindow) {
    return_stdcall(cpu, g_window.created && atomic_load(&g_active) ? MAIN_WINDOW : 0, 0);
}
WIN32_IMPORT(user32, SetActiveWindow)     { return_stdcall(cpu, MAIN_WINDOW, 1); }
WIN32_IMPORT(user32, SetForegroundWindow) { return_stdcall(cpu, 1, 1); }
WIN32_IMPORT(user32, BringWindowToTop)    { return_stdcall(cpu, 1, 1); }
WIN32_IMPORT(user32, ShowWindow)          { return_stdcall(cpu, 1, 2); }
WIN32_IMPORT(user32, UpdateWindow)        { return_stdcall(cpu, 1, 1); }
WIN32_IMPORT(user32, EnableWindow)        { return_stdcall(cpu, 0, 2); }
WIN32_IMPORT(user32, SetWindowPos) {
    if (ARG32(0) != MAIN_WINDOW) { return_stdcall(cpu, 0, 7); return; }
    if (!(ARG32(6) & 1u)) {  // SWP_NOSIZE
        g_window.width = (int32_t)ARG32(4) > 0 ? ARG32(4) : 0;
        g_window.height = (int32_t)ARG32(5) > 0 ? ARG32(5) : 0;
    }
    return_stdcall(cpu, 1, 7);
}
WIN32_IMPORT(user32, FlashWindow)         { return_stdcall(cpu, 0, 2); }
WIN32_IMPORT(user32, DrawMenuBar)         { return_stdcall(cpu, 1, 1); }
WIN32_IMPORT(user32, RedrawWindow)        { return_stdcall(cpu, 1, 4); }
WIN32_IMPORT(user32, GetWindow)           { return_stdcall(cpu, 0, 2); }

static void write_rect(uint32_t rect, int32_t left, int32_t top,
                       int32_t right, int32_t bottom) {
    recomp_write32(rect + 0,  (uint32_t)left);
    recomp_write32(rect + 4,  (uint32_t)top);
    recomp_write32(rect + 8,  (uint32_t)right);
    recomp_write32(rect + 12, (uint32_t)bottom);
}

WIN32_IMPORT(user32, GetClientRect) {
    write_rect(ARG32(1), 0, 0, (int32_t)g_window.width, (int32_t)g_window.height);
    return_stdcall(cpu, 1, 2);
}

WIN32_IMPORT(user32, GetWindowRect) {
    write_rect(ARG32(1), 0, 0, (int32_t)g_window.width, (int32_t)g_window.height);
    return_stdcall(cpu, 1, 2);
}

WIN32_IMPORT(user32, SetRect) {
    write_rect(ARG32(0), (int32_t)ARG32(1), (int32_t)ARG32(2),
               (int32_t)ARG32(3), (int32_t)ARG32(4));
    return_stdcall(cpu, 1, 5);
}

// The window is borderless and fullscreen, so the client area already equals
// the window area and the requested rectangle needs no adjustment.
WIN32_IMPORT(user32, AdjustWindowRect) {
    return_stdcall(cpu, 1, 3);
}

// Client and screen coordinates coincide for a fullscreen window at the origin.
WIN32_IMPORT(user32, ClientToScreen) { return_stdcall(cpu, 1, 2); }
WIN32_IMPORT(user32, ScreenToClient) { return_stdcall(cpu, 1, 2); }

WIN32_IMPORT(user32, GetWindowLongA) { return_stdcall(cpu, 0, 2); }
WIN32_IMPORT(user32, SetWindowLongA) { return_stdcall(cpu, 0, 3); }

// ---------------------------------------------------------------------------
// Monitors and metrics
// ---------------------------------------------------------------------------
#define MAIN_MONITOR 0x00020001u

WIN32_IMPORT(user32, MonitorFromWindow) {
    return_stdcall(cpu, MAIN_MONITOR, 2);
}

// MONITORINFO: cbSize, rcMonitor, rcWork, dwFlags
static void get_monitor_info(Cpu *cpu, bool wide) {
    uint32_t info = ARG32(1);
    uint32_t size = info ? recomp_read32(info) : 0;
    uint32_t extended_size = wide ? 104u : 72u;
    if (ARG32(0) != MAIN_MONITOR || (size != 40 && size != extended_size)) {
        win32_set_last_error(ERROR_INVALID_PARAMETER);
        return_stdcall(cpu, 0, 2);
        return;
    }
    uint32_t width, height;
    gles_display_size(&width, &height);
    write_rect(info + 4,  0, 0, (int32_t)width, (int32_t)height);
    write_rect(info + 20, 0, 0, (int32_t)width, (int32_t)height);
    recomp_write32(info + 36, 1u);   // MONITORINFOF_PRIMARY
    if (size == extended_size) {
        static const char name[] = "\\\\.\\DISPLAY1";
        memset(guest_ptr(info + 40), 0, wide ? 64 : 32);
        if (wide) {
            for (unsigned i = 0; i < sizeof(name); ++i)
                recomp_write16(info + 40 + 2 * i, (uint8_t)name[i]);
        } else memcpy(guest_ptr(info + 40), name, sizeof(name));
    }
    return_stdcall(cpu, 1, 2);
}

WIN32_IMPORT(user32, GetMonitorInfoA) { get_monitor_info(cpu, false); }
WIN32_IMPORT(user32, GetMonitorInfoW) { get_monitor_info(cpu, true); }

WIN32_IMPORT(user32, EnumDisplayMonitors) {
    uint32_t callback = ARG32(2);
    if (!callback) { return_stdcall(cpu, 0, 4); return; }
    uint32_t width, height;
    gles_display_size(&width, &height);
    int32_t left = 0, top = 0, right = (int32_t)width, bottom = (int32_t)height;
    uint32_t clip = ARG32(1);
    if (clip) {
        int32_t rect[4];
        memcpy(rect, guest_ptr(clip), sizeof(rect));
        if (rect[0] > left) left = rect[0];
        if (rect[1] > top) top = rect[1];
        if (rect[2] < right) right = rect[2];
        if (rect[3] < bottom) bottom = rect[3];
    }
    if (right <= left || bottom <= top) { return_stdcall(cpu, 1, 4); return; }
    uint32_t args[] = { MAIN_MONITOR, ARG32(0), cpu->esp - 16, ARG32(3) };
    cpu->esp -= 16;
    write_rect(args[2], left, top, right, bottom);
    uint32_t result = recomp_call_guest(cpu, callback, 4, args);
    cpu->esp += 16;
    return_stdcall(cpu, result != 0, 4);
}

// DEVMODEA is 156 bytes; only the fields describing the current mode matter.
WIN32_IMPORT(user32, EnumDisplaySettingsA) {
    uint32_t mode_index = ARG32(1), devmode = ARG32(2);
    if (!devmode || (mode_index != 0xFFFFFFFFu && mode_index != 0xfffffffeu && mode_index > 0)) {
        return_stdcall(cpu, 0, 3);   // only one mode is offered
        return;
    }
    uint32_t width, height;
    gles_display_size(&width, &height);
    recomp_write32(devmode + 40, 0x5c0000u);        // dmFields
    recomp_write32(devmode + 104, 32u);             // dmBitsPerPel
    recomp_write32(devmode + 108, width);           // dmPelsWidth
    recomp_write32(devmode + 112, height);          // dmPelsHeight
    recomp_write32(devmode + 120, 60u);             // dmDisplayFrequency
    return_stdcall(cpu, 1, 3);
}

WIN32_IMPORT(user32, GetSystemMetrics) {
    uint32_t width, height;
    gles_display_size(&width, &height);
    uint32_t index = ARG32(0);
    uint32_t value;
    switch (index) {
        case 0:  value = width;  break;           // SM_CXSCREEN
        case 1:  value = height; break;           // SM_CYSCREEN
        case 4:  value = 0;  break;               // SM_CYCAPTION: borderless
        case 7:  case 8: value = 0; break;        // SM_CXBORDER/SM_CYBORDER
        case 32: case 33: value = 0; break;       // SM_CXDRAG/SM_CYDRAG
        case 43: value = 3;  break;               // SM_CMOUSEBUTTONS
        case 80: value = 1;  break;               // SM_CMONITORS
        default: value = 0;  break;
    }
    return_stdcall(cpu, value, 1);
}

WIN32_IMPORT(user32, SystemParametersInfoA) {
    return_stdcall(cpu, 1, 4);
}

// ---------------------------------------------------------------------------
// Message pump
// ---------------------------------------------------------------------------
// A real queue, but one fed by the Android side with genuine window lifecycle
// events only. It never carries synthesized input: touch is delivered by
// calling the game's command functions, not by inventing WM_LBUTTONDOWN.
#define MSG_QUEUE_SIZE 256

typedef struct {
    uint32_t hwnd;
    uint32_t message;
    uint32_t wparam;
    uint32_t lparam;
} GuestMessage;

static GuestMessage g_queue[MSG_QUEUE_SIZE];
static unsigned g_queue_count;
static pthread_mutex_t g_queue_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_queue_ready = PTHREAD_COND_INITIALIZER;

#define WM_QUIT 0x0012u

static void post_message(uint32_t hwnd, uint32_t message, uint32_t wparam, uint32_t lparam) {
    pthread_mutex_lock(&g_queue_lock);
    if (g_queue_count < MSG_QUEUE_SIZE) {
        g_queue[g_queue_count++] = (GuestMessage){ hwnd, message, wparam, lparam };
        pthread_cond_signal(&g_queue_ready);
    }
    pthread_mutex_unlock(&g_queue_lock);
}

bool win32_window_active(void) { return atomic_load(&g_active); }

void win32_set_window_active(bool active) {
    if (atomic_exchange(&g_active, active) != active)
        post_message(MAIN_WINDOW, WM_ACTIVATEAPP, active, 0);
}

// Caller holds g_queue_lock. WM_QUIT bypasses the message filters.
static bool queue_read(GuestMessage *out, uint32_t hwnd, uint32_t low, uint32_t high,
                       bool remove) {
    for (unsigned i = 0; i < g_queue_count; ++i) {
        GuestMessage item = g_queue[i];
        if (item.message != WM_QUIT &&
            ((hwnd && item.hwnd != (hwnd == UINT32_MAX ? 0 : hwnd)) ||
             ((low || high) && (item.message < low || item.message > high)))) continue;
        *out = item;
        if (remove) {
            --g_queue_count;
            memmove(g_queue + i, g_queue + i + 1, (g_queue_count - i) * sizeof(item));
        }
        return true;
    }
    return false;
}

// MSG on x86: hwnd, message, wParam, lParam, time, pt.x, pt.y
static void write_message(uint32_t msg, const GuestMessage *source) {
    recomp_write32(msg + 0,  source->hwnd);
    recomp_write32(msg + 4,  source->message);
    recomp_write32(msg + 8,  source->wparam);
    recomp_write32(msg + 12, source->lparam);
    recomp_write32(msg + 16, 0);
    recomp_write32(msg + 20, 0);
    recomp_write32(msg + 24, 0);
}

WIN32_IMPORT(user32, PeekMessageA) {
    uint32_t msg = ARG32(0), remove_flag = ARG32(4);
    if (!msg) { return_stdcall(cpu, 0, 5); return; }
    GuestMessage message;
    uint32_t hwnd = ARG32(1), low = ARG32(2), high = ARG32(3);
    pthread_mutex_lock(&g_queue_lock);
    bool available = queue_read(&message, hwnd, low, high, remove_flag & 1u);
    pthread_mutex_unlock(&g_queue_lock);
    if (available) write_message(msg, &message);
    return_stdcall(cpu, available, 5);
}

WIN32_IMPORT(user32, GetMessageA) {
    uint32_t msg = ARG32(0);
    if (!msg) { return_stdcall(cpu, UINT32_MAX, 4); return; }
    uint32_t hwnd = ARG32(1), low = ARG32(2), high = ARG32(3);
    GuestMessage message;
    pthread_mutex_lock(&g_queue_lock);
    while (!queue_read(&message, hwnd, low, high, true))
        pthread_cond_wait(&g_queue_ready, &g_queue_lock);
    pthread_mutex_unlock(&g_queue_lock);
    write_message(msg, &message);
    // Zero tells the guest loop to exit, which is correct only for WM_QUIT.
    return_stdcall(cpu, message.message == WM_QUIT ? 0u : 1u, 4);
}

WIN32_IMPORT(user32, TranslateMessage) {
    return_stdcall(cpu, 0, 1);
}

// Dispatching means calling the guest's own window procedure, which is
// recompiled code. This is the host calling back into the guest, and it uses
// the same stack discipline the guest would: push the arguments, push a
// return address, then run the procedure.
WIN32_IMPORT(user32, DispatchMessageA) {
    uint32_t msg = ARG32(0);
    uint32_t args[4];
    if (!msg || !g_window.wndproc || recomp_read32(msg) != MAIN_WINDOW) {
        return_stdcall(cpu, 0, 1);
        return;
    }
    memcpy(args, guest_ptr(msg), sizeof(args));
    return_stdcall(cpu, recomp_call_guest(cpu, g_window.wndproc, 4, args), 1);
}

WIN32_IMPORT(user32, DefWindowProcA) {
    return_stdcall(cpu, 0, 4);
}

WIN32_IMPORT(user32, SendMessageA) {
    uint32_t args[] = { ARG32(0), ARG32(1), ARG32(2), ARG32(3) };
    uint32_t result = 0;
    if (args[0] == MAIN_WINDOW && g_window.wndproc)
        result = recomp_call_guest(cpu, g_window.wndproc, 4, args);
    return_stdcall(cpu, result, 4);
}

WIN32_IMPORT(user32, PostQuitMessage) {
    post_message(0, WM_QUIT, ARG32(0), 0);
    return_stdcall_void(cpu, 1);
}

WIN32_IMPORT(user32, RegisterWindowMessageA) {
    // Private message ids live at or above 0xC000.
    static uint32_t next = 0xC000u;
    return_stdcall(cpu, next++, 1);
}

// ---------------------------------------------------------------------------
// Cursor and key state
// ---------------------------------------------------------------------------
// There is no mouse and no keyboard. These report a neutral device when idle,
// while allowing the touch layer to expose the active finger position to the
// UI panel tick (0x64d827) so sliders, scrollbars, and held scroll buttons work.
WIN32_IMPORT(user32, GetCursorPos) {
    uint32_t point = ARG32(0);
    if (atomic_load(&g_cursor_override)) {
        recomp_write32(point, (uint32_t)atomic_load(&g_cursor_x));
        recomp_write32(point + 4, (uint32_t)atomic_load(&g_cursor_y));
    } else {
        recomp_write32(point, g_window.width / 2u);
        recomp_write32(point + 4, g_window.height / 2u);
    }
    return_stdcall(cpu, 1, 1);
}

WIN32_IMPORT(user32, SetCursorPos)   { return_stdcall(cpu, 1, 2); }
WIN32_IMPORT(user32, ClipCursor)     { return_stdcall(cpu, 1, 1); }
WIN32_IMPORT(user32, ShowCursor)     { return_stdcall(cpu, 0, 1); }
WIN32_IMPORT(user32, LoadCursorA)    { return_stdcall(cpu, 0x00030001u, 2); }
WIN32_IMPORT(user32, LoadIconA)      { return_stdcall(cpu, 0x00040001u, 2); }
WIN32_IMPORT(user32, GetKeyState)      { return_stdcall(cpu, 0, 1); }
WIN32_IMPORT(user32, GetAsyncKeyState) { return_stdcall(cpu, 0, 1); }
WIN32_IMPORT(user32, GetKeyboardLayout) {
    return_stdcall(cpu, 0x04090409u, 1);   // en-US
}

// ---------------------------------------------------------------------------
// Device contexts, clipboard, dialogs
// ---------------------------------------------------------------------------
WIN32_IMPORT(user32, GetDC)      { return_stdcall(cpu, 0x00050001u, 1); }
WIN32_IMPORT(user32, ReleaseDC)  { return_stdcall(cpu, 1, 2); }

WIN32_IMPORT(user32, OpenClipboard)  { return_stdcall(cpu, 1, 1); }
WIN32_IMPORT(user32, CloseClipboard) { return_stdcall(cpu, 1, 0); }
WIN32_IMPORT(user32, EmptyClipboard) { return_stdcall(cpu, 1, 0); }
WIN32_IMPORT(user32, IsClipboardFormatAvailable) { return_stdcall(cpu, 0, 1); }
WIN32_IMPORT(user32, GetClipboardData) { return_stdcall(cpu, 0, 1); }
WIN32_IMPORT(user32, SetClipboardData) { return_stdcall(cpu, ARG32(1), 2); }

// A message box has no equivalent during startup on Android, and silently
// swallowing one would hide a fatal error the guest is trying to report, so
// the text is logged where it can be seen.
WIN32_IMPORT(user32, MessageBoxA) {
    uint32_t text = ARG32(1), caption = ARG32(2);
    fprintf(stderr, "guest MessageBox: [%s] %s\n",
            caption ? (const char *)recomp_ptr(caption) : "",
            text ? (const char *)recomp_ptr(text) : "");
    return_stdcall(cpu, 1, 4);   // IDOK
}
