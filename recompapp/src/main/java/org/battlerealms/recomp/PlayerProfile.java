package org.battlerealms.recomp;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.text.InputFilter;
import android.widget.EditText;
import android.widget.Toast;
import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

/** Local nickname only; does not change the account ID or other runtime settings. */
final class PlayerProfile {
    private static final String PREFS = "recomp-player-profile";
    private static final String NAME = "nickname";

    static String name(Context context) {
        return context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getString(NAME, "");
    }

    static void edit(Activity activity, Runnable done) {
        EditText input = new EditText(activity);
        input.setSingleLine(true);
        input.setFilters(new InputFilter[]{new InputFilter.LengthFilter(32)});
        input.setText(name(activity));
        input.setHint("Enter LAN player name");
        AlertDialog dialog = new AlertDialog.Builder(activity)
            .setTitle("LAN player name")
            .setMessage("The name is applied the next time Battle Realms starts.")
            .setView(input)
            .setPositiveButton("Save", null)
            .setNegativeButton("Cancel", null).create();
        dialog.setOnShowListener(d -> dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
            String value = input.getText().toString().trim();
            if (value.isEmpty() || value.codePoints().anyMatch(c -> Character.isISOControl(c) || c == ';' || c == '#')) {
                input.setError("Enter a non-empty name without control characters, # or ;");
                return;
            }
            activity.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putString(NAME, value).apply();
            Toast.makeText(activity, "Player name saved for next launch", Toast.LENGTH_SHORT).show();
            dialog.dismiss();
        }));
        if (done != null) dialog.setOnDismissListener(d -> done.run());
        dialog.show();
    }

    private static List<String> readLines(File file) throws IOException {
        List<String> lines = new ArrayList<>();
        try (java.io.BufferedReader reader = new java.io.BufferedReader(new java.io.InputStreamReader(
                 new java.io.FileInputStream(file), StandardCharsets.UTF_8))) {
            String line;
            while ((line = reader.readLine()) != null) lines.add(line);
        }
        return lines;
    }

    static void apply(Context context, File root) throws IOException {
        String nickname = name(context);
        if (nickname.isEmpty()) return;
        File settings = new File(root, "steam_settings");
        if (!settings.isDirectory() && !settings.mkdirs()) throw new IOException("Cannot create player settings directory");
        File ini = new File(settings, "configs.user.ini");
        List<String> lines = ini.isFile()
            ? readLines(ini) : new ArrayList<>();
        boolean inGeneral = false, foundGeneral = false, written = false;
        for (int i = 0; i < lines.size(); ++i) {
            String line = lines.get(i).trim();
            if (line.startsWith("[") && line.endsWith("]")) {
                if (inGeneral && !written) {
                    lines.add(i++, "account_name=" + nickname);
                    written = true;
                }
                inGeneral = line.equalsIgnoreCase("[user::general]");
                foundGeneral |= inGeneral;
            } else if (inGeneral && line.matches("(?i)account_name\\s*=.*")) {
                lines.set(i, "account_name=" + nickname);
                written = true;
            }
        }
        if (!written) {
            if (!foundGeneral) lines.add("[user::general]");
            lines.add("account_name=" + nickname);
        }
        // API 24 supports java.io, while Files is only native from API 26.
        android.util.AtomicFile atomic = new android.util.AtomicFile(ini);
        java.io.FileOutputStream out = atomic.startWrite();
        try {
            for (String line : lines) out.write((line + "\n").getBytes(StandardCharsets.UTF_8));
            atomic.finishWrite(out);
        } catch (IOException | RuntimeException ex) {
            atomic.failWrite(out);
            throw ex;
        }
    }
}
