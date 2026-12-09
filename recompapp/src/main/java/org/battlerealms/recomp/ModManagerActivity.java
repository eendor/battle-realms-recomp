package org.battlerealms.recomp;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.util.Arrays;
import java.util.UUID;

/** Chooses a data pack for the next guest process, never changes a running guest's files. */
public final class ModManagerActivity extends Activity {
    private static final String ACTION_IMPORT = "org.battlerealms.recomp.IMPORT_MOD";
    private static final int PICK_FILE = 1101;
    private static File runningPack;
    private static boolean sessionStarted;
    private TextView selection, message;
    private LinearLayout controls;

    private static File library(Context context) { return new File(context.getFilesDir(), "mods"); }
    private static SharedPreferences prefs(Context context) {
        return context.getSharedPreferences("recomp-mods", MODE_PRIVATE);
    }

    private static File selected(Context context) {
        String id = prefs(context).getString("next_pack", "");
        if (!id.matches("pack-[0-9a-f-]{36}")) return null;
        File pack = new File(library(context), id);
        return new File(pack, "data").isDirectory() ? pack : null;
    }

    static synchronized String beginSession(Context context) {
        sessionStarted = true;
        // Editions share an application ID and preferences across in-place updates.
        runningPack = context.getResources().getBoolean(R.bool.recomp_enable_mods) ? selected(context) : null;
        return runningPack == null ? "" : runningPack.getAbsolutePath();
    }

    static synchronized String activeLabel() {
        if (!sessionStarted) return "No game started in this process";
        return runningPack == null ? "Unmodified game" : ModPack.label(runningPack);
    }

    static void openImport(Activity activity) {
        activity.startActivity(new Intent(activity, ModManagerActivity.class).setAction(ACTION_IMPORT));
    }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        setTitle("Mods and custom maps");
        ScrollView scroll = new ScrollView(this);
        controls = new LinearLayout(this);
        controls.setOrientation(LinearLayout.VERTICAL);
        int pad = Math.round(16 * getResources().getDisplayMetrics().density);
        controls.setPadding(pad, pad, pad, pad);
        selection = new TextView(this);
        controls.addView(selection);
        TextView help = new TextView(this);
        help.setText("Import a compatible Zen Edition 1.60.1 data ZIP from ModDB or Nexus Mods, "
            + "or transfer a map from an installed Steam Workshop item (.bre/.sam, gameplay .xlsx or data ZIP). "
            + "Choose one pack for your next game start. Windows installers, DLLs and Steam subscriptions are not loaded.");
        controls.addView(help);
        button(getString(R.string.recomp_import_mod), v -> pickFile());
        button("Choose active pack", v -> choose(false));
        button("Remove an installed pack", v -> choose(true));
        button("Browse mod sources", v -> new AlertDialog.Builder(this).setTitle("Open in browser")
            .setItems(new String[]{"ModDB", "Nexus Mods", "Steam Workshop"}, (d, which) -> {
                String[] urls = {"https://www.moddb.com/games/battle-realms/mods",
                    "https://www.nexusmods.com/battlerealmszenedition",
                    "https://steamcommunity.com/app/1025600/workshop/"};
                try { startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(urls[which]))); }
                catch (android.content.ActivityNotFoundException e) { message.setText("No web browser is installed."); }
            }).show());
        message = new TextView(this);
        controls.addView(message);
        button("Done", v -> finish());
        scroll.addView(controls);
        setContentView(scroll);
        refresh();
        if (state == null && ACTION_IMPORT.equals(getIntent().getAction())) pickFile();
    }

    private void pickFile() {
        Intent open = new Intent(Intent.ACTION_OPEN_DOCUMENT)
            .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
        try { startActivityForResult(open, PICK_FILE); }
        catch (android.content.ActivityNotFoundException e) { message.setText("No system file picker is available."); }
    }

    private void button(String text, View.OnClickListener action) {
        Button button = new Button(this);
        button.setText(text);
        button.setAllCaps(false);
        button.setOnClickListener(action);
        controls.addView(button);
    }

    private void refresh() {
        File pack = selected(this);
        selection.setText("Next game start: " + (pack == null ? "Unmodified game" : ModPack.label(pack)));
    }

    private void choose(boolean remove) {
        File[] packs = library(this).listFiles((dir, name) -> name.startsWith("pack-")
            && new File(new File(dir, name), "data").isDirectory());
        if (packs == null) packs = new File[0];
        Arrays.sort(packs, (a,b) -> ModPack.label(a).compareToIgnoreCase(ModPack.label(b)));
        if (remove && packs.length == 0) { message.setText("No packs to remove."); return; }
        final File[] options = packs;
        int first = remove ? 0 : 1;
        int checked = 0;
        String[] names = new String[packs.length + first];
        if (!remove) names[0] = "Unmodified game";
        File selected = selected(this);
        for (int i = 0; i < packs.length; ++i) {
            names[i + first] = ModPack.label(packs[i]);
            if (packs[i].equals(selected)) checked = i + first;
        }
        AlertDialog.Builder dialog = new AlertDialog.Builder(this)
            .setTitle(remove ? "Remove which pack?" : "Pack for next game start")
            .setNegativeButton("Cancel", null);
        if (remove) dialog.setItems(names, (d,i) -> new AlertDialog.Builder(this)
            .setMessage("Remove " + names[i] + " from this app?")
            .setPositiveButton("Remove", (confirm,w) -> runJob("Removing pack...", () -> {
                retire(this, options[i]);
                return "Pack removed.";
            })).setNegativeButton("Cancel", null).show());
        else dialog.setSingleChoiceItems(names, checked, (d,i) -> {
            synchronized (ModManagerActivity.class) {
                prefs(this).edit().putString("next_pack", i == 0 ? "" : options[i-1].getName()).apply();
            }
            refresh();
            message.setText("Quit the game and relaunch to use this selection.");
            d.dismiss();
        });
        dialog.show();
    }

    private static void retire(Context context, File pack) throws IOException {
        File retired = new File(library(context), ".retired-" + UUID.randomUUID());
        synchronized (ModManagerActivity.class) {
            if (pack.equals(runningPack))
                throw new IOException("This game session is using that pack. Choose Unmodified game, quit and relaunch first.");
            if (!pack.renameTo(retired)) throw new IOException("Could not remove the selected pack.");
            if (pack.getName().equals(prefs(context).getString("next_pack", "")))
                prefs(context).edit().remove("next_pack").apply();
        }
        ModPack.remove(retired);
    }

    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request != PICK_FILE || result != RESULT_OK || data == null || data.getData() == null) return;
        Uri uri = data.getData();
        runJob("Importing and checking files...", () -> {
            String name = "mod.zip";
            try (Cursor c = getContentResolver().query(uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
                if (c != null && c.moveToFirst() && !c.isNull(0)) name = c.getString(0);
            }
            try (InputStream in = getContentResolver().openInputStream(uri)) {
                if (in == null) throw new IOException("Cannot read the selected document.");
                ModPack.install(library(this), name, in);
            }
            return "Imported " + name + ". Use Choose active pack to enable it.";
        });
    }

    private interface Job { String run() throws IOException; }

    private void runJob(String status, Job job) {
        message.setText(status);
        for (int i = 0; i < controls.getChildCount(); ++i) controls.getChildAt(i).setEnabled(false);
        new Thread(() -> {
            String result;
            try { result = job.run(); }
            catch (IOException | RuntimeException e) { result = "Mod manager: " + e.getMessage(); }
            String text = result;
            runOnUiThread(() -> {
                if (isFinishing() || isDestroyed()) return;
                for (int i = 0; i < controls.getChildCount(); ++i) controls.getChildAt(i).setEnabled(true);
                refresh();
                message.setText(text);
            });
        }, "mod-manager").start();
    }
}
