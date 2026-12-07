package org.battlerealms.recomp;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.SharedPreferences;
import android.os.Bundle;

/** App-icon entry point for display settings, including builds without a HUD. */
public final class DisplaySettingsActivity extends Activity {
    private static final String PREFS = "recomp-display";
    private static final String STRETCH = "stretch_to_fill";
    // FPS limit and counter are changed from the in-game HUD menu only (#23).
    private static final String FPS_LIMIT = "fps_limit";
    private static final String FPS_COUNTER = "fps_counter";
    private static final int[] FPS_LIMITS = {0, 30, 45, 60, 90, 120};
    private static final int THEME = android.R.style.Theme_DeviceDefault_Dialog_Alert;

    private static SharedPreferences preferences(Context context) {
        return context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    static boolean stretchEnabled(Context context) {
        return preferences(context).getBoolean(STRETCH, false);
    }

    /** 0 means Auto/VSync. */
    static int fpsLimit(Context context) {
        return preferences(context).getInt(FPS_LIMIT, 0);
    }

    static String fpsLimitLabel(int fps) {
        return fps == 0 ? "Auto (match the display)" : fps + " FPS";
    }

    static boolean fpsCounterEnabled(Context context) {
        return preferences(context).getBoolean(FPS_COUNTER, false);
    }

    static void setFpsCounterEnabled(Context context, boolean enabled) {
        preferences(context).edit().putBoolean(FPS_COUNTER, enabled).apply();
    }

    /** Picks the FPS limit; onDone runs after the dialog closes either way. */
    static void showFpsLimitPicker(Activity activity, Runnable onChanged, Runnable onDone) {
        String[] labels = new String[FPS_LIMITS.length];
        int checked = 0;
        for (int i = 0; i < FPS_LIMITS.length; ++i) {
            labels[i] = fpsLimitLabel(FPS_LIMITS[i]);
            if (FPS_LIMITS[i] == fpsLimit(activity)) checked = i;
        }
        new AlertDialog.Builder(activity, THEME)
            .setTitle("FPS limit")
            .setSingleChoiceItems(labels, checked, (dialog, which) -> {
                preferences(activity).edit().putInt(FPS_LIMIT, FPS_LIMITS[which]).apply();
                if (onChanged != null) onChanged.run();
                dialog.dismiss();
            })
            .setNegativeButton("Cancel", null)
            .setOnDismissListener(d -> { if (onDone != null) onDone.run(); })
            .show();
    }

    static AlertDialog showModePicker(Activity activity, Runnable onChanged) {
        String[] modes = {
            "Fit (original proportions, safe from the notch)",
            "Stretch to fill (the notch can cover part of the image)"
        };
        return new AlertDialog.Builder(activity, THEME)
            .setTitle(R.string.recomp_display_settings)
            .setSingleChoiceItems(modes, stretchEnabled(activity) ? 1 : 0, (dialog, which) -> {
                preferences(activity).edit().putBoolean(STRETCH, which == 1).apply();
                if (onChanged != null) onChanged.run();
                dialog.dismiss();
            })
            .setNegativeButton("Cancel", null)
            .show();
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        showModePicker(this, null).setOnDismissListener(dialog -> finish());
    }
}
