package org.battlerealms.recomp;

import android.app.Activity;
import android.app.ActivityManager;
import android.content.Intent;
import android.app.AlertDialog;
import android.content.Context;
import android.content.SharedPreferences;
import android.os.Bundle;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/** App-icon entry point for display settings, including builds without a HUD. */
public final class DisplaySettingsActivity extends Activity {
    private static final String PREFS = "recomp-display";
    private static final String STRETCH = "stretch_to_fill";
    private static final String GRAPHICS = "graphics_provider";
    // Matches GpuProvider in gles_provider.h. The active driver is in diagnostics.
    private static final String[] GPU_OPTIONS = {
        "Auto", "Android system GLES", "ANGLE on Vulkan", "Mesa Zink on Vulkan"
    };
    private static final String SCALE = "render_scale";
    private static final int[] SCALES = {0, 100, 75, 60};
    private static final String FPS_LIMIT = "fps_limit";
    private static final String FPS_MIGRATED = "fps_limit_unlimited_v0111";
    private static final String FPS_COUNTER = "fps_counter";
    private static final String CAMERA_3D = "camera_3d_zoom";
    private static final String CAMERA_RESET = "camera_reset_pending";
    private static final int UNLIMITED = -1;
    private static final int[] FPS_LIMITS = {UNLIMITED, 0, 30, 45, 60, 90, 120};
    private static final int THEME = android.R.style.Theme_DeviceDefault_Dialog_Alert;

    private static SharedPreferences preferences(Context context) {
        return context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    static int graphicsProvider(Context context) {
        int saved = preferences(context).getInt(GRAPHICS, 0);
        return saved >= 0 && saved < GPU_OPTIONS.length ? saved : 0;
    }

    static boolean stretchEnabled(Context context) {
        return preferences(context).getBoolean(STRETCH, false);
    }

    static int renderScale(Context context) {
        int saved = preferences(context).getInt(SCALE, 0);
        if (saved == 60 || saved == 75 || saved == 100) return saved;
        return autoRenderScale(context);
    }

    private static int autoRenderScale(Context context) {
        if (context.getResources().getBoolean(R.bool.enable_launcher_hud)) return 100;
        ActivityManager manager = context.getSystemService(ActivityManager.class);
        ActivityManager.MemoryInfo memory = new ActivityManager.MemoryInfo();
        manager.getMemoryInfo(memory);
        return manager.isLowRamDevice() || memory.totalMem <= (4L << 30) ? 75 : 100;
    }

    /**
     * VSync (0) was the default before v0.11 and rounds every late frame up to
     * the next refresh, so v0.11.1 moves it to Unlimited once. A VSync choice
     * made after that, and any numeric cap, is kept.
     */
    static int fpsLimit(Context context) {
        SharedPreferences prefs = preferences(context);
        if (!prefs.getBoolean(FPS_MIGRATED, false)) {
            SharedPreferences.Editor edit = prefs.edit().putBoolean(FPS_MIGRATED, true);
            if (prefs.getInt(FPS_LIMIT, UNLIMITED) == 0) edit.putInt(FPS_LIMIT, UNLIMITED);
            edit.apply();
        }
        return prefs.getInt(FPS_LIMIT, UNLIMITED);
    }

    static String fpsLimitLabel(int fps) {
        if (fps == UNLIMITED) return "Unlimited";
        return fps == 0 ? "VSync (match the display)" : fps + " FPS";
    }

    static boolean fpsCounterEnabled(Context context) {
        return preferences(context).getBoolean(FPS_COUNTER, false);
    }

    static void setFpsCounterEnabled(Context context, boolean enabled) {
        preferences(context).edit().putBoolean(FPS_COUNTER, enabled).apply();
    }

    static boolean camera3dEnabled(Context context) {
        return preferences(context).getBoolean(CAMERA_3D, true);
    }

    static void setCamera3dEnabled(Context context, boolean enabled) {
        preferences(context).edit().putBoolean(CAMERA_3D, enabled).apply();
    }

    static void requestCameraReset(Context context) {
        preferences(context).edit().putBoolean(CAMERA_RESET, true).apply();
    }

    static boolean consumeCameraReset(Context context) {
        SharedPreferences prefs = preferences(context);
        if (!prefs.getBoolean(CAMERA_RESET, false)) return false;
        prefs.edit().putBoolean(CAMERA_RESET, false).apply();
        return true;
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
        showSettings();
    }

    private void showSettings() {
        List<String> options = new ArrayList<>(Arrays.asList(
            "Display mode: " + (stretchEnabled(this) ? "Stretch to fill" : "Fit"),
            "Render resolution: " + renderScale(this) + "%",
            "FPS limit: " + fpsLimitLabel(fpsLimit(this)),
            "FPS counter: " + (fpsCounterEnabled(this) ? "On" : "Off"),
            "3D camera zoom: " + (camera3dEnabled(this) ? "On" : "Off"),
            "Reset camera angle",
            "Test mouse and keyboard",
            "Share performance diagnostics",
            "Graphics driver: " + GPU_OPTIONS[graphicsProvider(this)]
        ));
        options.add("LAN player name: " + (PlayerProfile.name(this).isEmpty() ? "Default" : PlayerProfile.name(this)));
        options.add("Online PvP (Experimental): " + OnlinePvp.statusShort());
        if (getResources().getBoolean(R.bool.recomp_enable_mods)) options.add("Mods and custom maps");
        new AlertDialog.Builder(this, THEME)
            .setTitle(R.string.recomp_display_settings)
            .setItems(options.toArray(new String[0]), (d, which) -> {
                switch (which) {
                    case 0 -> showModePicker(this, null).setOnDismissListener(done -> showSettings());
                    case 1 -> showResolutionPicker();
                    case 2 -> showFpsLimitPicker(this, null, this::showSettings);
                    case 3 -> {
                        setFpsCounterEnabled(this, !fpsCounterEnabled(this));
                        showSettings();
                    }
                    case 4 -> {
                        setCamera3dEnabled(this, !camera3dEnabled(this));
                        showSettings();
                    }
                    case 5 -> {
                        requestCameraReset(this);
                        finish();
                    }
                    case 6 -> InputTest.show(this, this::showSettings);
                    case 7 -> BootActivity.showDiagnostics(this, this::showSettings);
                    case 8 -> showGraphicsPicker();
                    case 9 -> PlayerProfile.edit(this, this::showSettings);
                    case 10 -> OnlinePvp.show(this, this::showSettings);
                    case 11 -> { startActivity(new Intent(this, ModManagerActivity.class)); finish(); }
                }
            })
            .setNegativeButton("Done", (d, w) -> finish())
            .setOnCancelListener(d -> finish())
            .show();
    }

    private void showGraphicsPicker() {
        new AlertDialog.Builder(this, THEME)
            .setTitle("Graphics driver (next game start)")
            .setSingleChoiceItems(GPU_OPTIONS, graphicsProvider(this), (dialog, which) -> {
                preferences(this).edit().putInt(GRAPHICS, which).apply();
                dialog.dismiss();
            })
            .setNegativeButton("Cancel", null)
            .setOnDismissListener(d -> showSettings())
            .show();
    }

    private void showResolutionPicker() {
        String[] labels = {"Auto (" + autoRenderScale(this) + "% on this device)", "100% - Native",
                           "75% - Balanced", "60% - Lower GPU load"};
        int saved = preferences(this).getInt(SCALE, 0);
        int checked = 0;
        for (int i = 0; i < SCALES.length; ++i) if (SCALES[i] == saved) checked = i;
        new AlertDialog.Builder(this, THEME)
            .setTitle("Render resolution (next game start)")
            .setSingleChoiceItems(labels, checked, (d, which) -> {
                preferences(this).edit().putInt(SCALE, SCALES[which]).apply();
                d.dismiss();
            })
            .setNegativeButton("Cancel", null)
            .setOnDismissListener(d -> showSettings())
            .show();
    }
}
