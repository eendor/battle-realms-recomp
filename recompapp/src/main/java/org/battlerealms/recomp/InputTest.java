package org.battlerealms.recomp;

import android.app.Activity;
import android.app.AlertDialog;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.widget.TextView;
import java.util.Locale;

/** Exercises the same Android input source and key mapping as the game, without issuing orders. */
final class InputTest {
    private InputTest() {}

    static void show(Activity activity, Runnable done) {
        TextView pad = new TextView(activity);
        int margin = Math.round(16 * activity.getResources().getDisplayMetrics().density);
        pad.setPadding(margin, margin, margin, margin);
        pad.setMinLines(5);
        pad.setText("Move or click inside this area, turn the wheel, or press a mapped physical key. "
            + "This test reports Android input; verify game actions in a match.");
        pad.setOnTouchListener((v, e) -> mouse(pad, e));
        pad.setOnHoverListener((v, e) -> mouse(pad, e));
        pad.setOnGenericMotionListener((v, e) -> mouse(pad, e));
        new AlertDialog.Builder(activity)
            .setTitle("Mouse and keyboard test")
            .setView(pad)
            .setPositiveButton("Done", null)
            .setOnKeyListener((d, code, e) -> {
                int dik = HardwareKeys.directInputCode(code);
                if (dik == 0 || !HardwareKeys.isHardware(e)) return false;
                pad.setText(String.format(Locale.US, "%s: %s (DirectInput 0x%02X)",
                    KeyEvent.keyCodeToString(code), e.getAction() == KeyEvent.ACTION_UP ? "up" : "down", dik));
                return true;
            })
            .setOnDismissListener(d -> done.run())
            .show();
    }

    private static boolean mouse(TextView pad, MotionEvent e) {
        if (!MouseCursorView.isMouse(e)) return false;
        pad.setText(String.format(Locale.US, "%s at %.0f, %.0f\nHeld: %s   Changed: %s   Wheel: %.2f",
            MotionEvent.actionToString(e.getActionMasked()), e.getX(), e.getY(),
            buttons(e.getButtonState()), buttons(e.getActionButton()), e.getAxisValue(MotionEvent.AXIS_VSCROLL)));
        return true;
    }

    private static String buttons(int mask) {
        if (mask == 0) return "none";
        StringBuilder names = new StringBuilder();
        if ((mask & MotionEvent.BUTTON_PRIMARY) != 0) names.append("left ");
        if ((mask & MotionEvent.BUTTON_SECONDARY) != 0) names.append("right ");
        if ((mask & MotionEvent.BUTTON_TERTIARY) != 0) names.append("middle ");
        return names.length() == 0 ? Integer.toHexString(mask) : names.toString().trim();
    }
}
