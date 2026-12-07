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

    private static SharedPreferences preferences(Context context) {
        return context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    static boolean stretchEnabled(Context context) {
        return preferences(context).getBoolean(STRETCH, false);
    }

    static AlertDialog showModePicker(Activity activity, Runnable onChanged) {
        String[] modes = {
            "Fit (original proportions, safe from the notch)",
            "Stretch to fill (the notch can cover part of the image)"
        };
        return new AlertDialog.Builder(activity, android.R.style.Theme_DeviceDefault_Dialog_Alert)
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
