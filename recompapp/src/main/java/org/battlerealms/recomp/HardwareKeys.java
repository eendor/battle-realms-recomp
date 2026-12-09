package org.battlerealms.recomp;

import android.view.InputDevice;
import android.view.KeyEvent;

/** Maps Android key identities, not Linux scan codes or typed characters, to DIK. */
final class HardwareKeys {
    private HardwareKeys() {}

    private static final int[] LETTERS = {
        0x1e, 0x30, 0x2e, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17,
        0x24, 0x25, 0x26, 0x32, 0x31, 0x18, 0x19, 0x10, 0x13,
        0x1f, 0x14, 0x16, 0x2f, 0x11, 0x2d, 0x15, 0x2c
    };
    private static final int[] NUMPAD = {
        0x52, 0x4f, 0x50, 0x51, 0x4b, 0x4c, 0x4d, 0x47, 0x48, 0x49
    };

    static boolean isHardware(KeyEvent event) {
        return event.isFromSource(InputDevice.SOURCE_KEYBOARD)
            && (event.getFlags() & KeyEvent.FLAG_SOFT_KEYBOARD) == 0;
    }

    static int directInputCode(int code) {
        if (code >= KeyEvent.KEYCODE_A && code <= KeyEvent.KEYCODE_Z)
            return LETTERS[code - KeyEvent.KEYCODE_A];
        if (code >= KeyEvent.KEYCODE_1 && code <= KeyEvent.KEYCODE_9)
            return 0x02 + code - KeyEvent.KEYCODE_1;
        if (code >= KeyEvent.KEYCODE_NUMPAD_0 && code <= KeyEvent.KEYCODE_NUMPAD_9)
            return NUMPAD[code - KeyEvent.KEYCODE_NUMPAD_0];
        if (code >= KeyEvent.KEYCODE_F1 && code <= KeyEvent.KEYCODE_F10)
            return 0x3b + code - KeyEvent.KEYCODE_F1;
        return switch (code) {
            case KeyEvent.KEYCODE_ESCAPE -> 0x01;
            case KeyEvent.KEYCODE_0 -> 0x0b;
            case KeyEvent.KEYCODE_MINUS -> 0x0c;
            case KeyEvent.KEYCODE_EQUALS -> 0x0d;
            case KeyEvent.KEYCODE_DEL -> 0x0e;
            case KeyEvent.KEYCODE_TAB -> 0x0f;
            case KeyEvent.KEYCODE_LEFT_BRACKET -> 0x1a;
            case KeyEvent.KEYCODE_RIGHT_BRACKET -> 0x1b;
            case KeyEvent.KEYCODE_ENTER -> 0x1c;
            case KeyEvent.KEYCODE_CTRL_LEFT -> 0x1d;
            case KeyEvent.KEYCODE_SEMICOLON -> 0x27;
            case KeyEvent.KEYCODE_APOSTROPHE -> 0x28;
            case KeyEvent.KEYCODE_GRAVE -> 0x29;
            case KeyEvent.KEYCODE_SHIFT_LEFT -> 0x2a;
            case KeyEvent.KEYCODE_BACKSLASH -> 0x2b;
            case KeyEvent.KEYCODE_COMMA -> 0x33;
            case KeyEvent.KEYCODE_PERIOD -> 0x34;
            case KeyEvent.KEYCODE_SLASH -> 0x35;
            case KeyEvent.KEYCODE_SHIFT_RIGHT -> 0x36;
            case KeyEvent.KEYCODE_NUMPAD_MULTIPLY -> 0x37;
            case KeyEvent.KEYCODE_ALT_LEFT -> 0x38;
            case KeyEvent.KEYCODE_SPACE -> 0x39;
            case KeyEvent.KEYCODE_CAPS_LOCK -> 0x3a;
            case KeyEvent.KEYCODE_NUM_LOCK -> 0x45;
            case KeyEvent.KEYCODE_SCROLL_LOCK -> 0x46;
            case KeyEvent.KEYCODE_NUMPAD_SUBTRACT -> 0x4a;
            case KeyEvent.KEYCODE_NUMPAD_ADD -> 0x4e;
            case KeyEvent.KEYCODE_NUMPAD_DOT -> 0x53;
            case KeyEvent.KEYCODE_F11 -> 0x57;
            case KeyEvent.KEYCODE_F12 -> 0x58;
            case KeyEvent.KEYCODE_NUMPAD_EQUALS -> 0x8d;
            case KeyEvent.KEYCODE_NUMPAD_ENTER -> 0x9c;
            case KeyEvent.KEYCODE_CTRL_RIGHT -> 0x9d;
            case KeyEvent.KEYCODE_NUMPAD_DIVIDE -> 0xb5;
            case KeyEvent.KEYCODE_SYSRQ -> 0xb7;
            case KeyEvent.KEYCODE_ALT_RIGHT -> 0xb8;
            case KeyEvent.KEYCODE_BREAK -> 0xc5;
            case KeyEvent.KEYCODE_MOVE_HOME -> 0xc7;
            case KeyEvent.KEYCODE_DPAD_UP -> 0xc8;
            case KeyEvent.KEYCODE_PAGE_UP -> 0xc9;
            case KeyEvent.KEYCODE_DPAD_LEFT -> 0xcb;
            case KeyEvent.KEYCODE_DPAD_RIGHT -> 0xcd;
            case KeyEvent.KEYCODE_MOVE_END -> 0xcf;
            case KeyEvent.KEYCODE_DPAD_DOWN -> 0xd0;
            case KeyEvent.KEYCODE_PAGE_DOWN -> 0xd1;
            case KeyEvent.KEYCODE_INSERT -> 0xd2;
            case KeyEvent.KEYCODE_FORWARD_DEL -> 0xd3;
            default -> 0;
        };
    }
}
