package org.battlerealms.recomp;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.provider.Settings;
import android.widget.Toast;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Locale;
import java.util.zip.CRC32;

/**
 * In-app filesystem browser & Battle Realms: Zen Edition 1.60.1 (DX9) folder validator.
 * Avoids Android SAF root restrictions and validates Battle_Realms_F.exe size & CRC32
 * before launching so incompatible Steam builds (e.g. DX11 / Build 25568087) show a
 * clear, actionable message instead of failing at PE load time.
 */
final class LocalFolderBrowser {
    static final long EXPECTED_EXE_SIZE = 4523008L;
    static final long EXPECTED_EXE_CRC32 = 0x6f1745edL;
    static final int REQ_STORAGE_PERMISSION = 4102;

    private static final String[] REQUIRED_DIRS = {
        "Interface", "Levels", "Models", "Sound", "Terrain", "Textures", "Scripts"
    };

    interface Callback {
        void onFolderSelected(File dir);
        void onRequestDownloadFallback(); // nullable (null on BYO-folder edition)
    }

    static boolean hasStoragePermission(Activity activity) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            return Environment.isExternalStorageManager();
        }
        return activity.checkSelfPermission(Manifest.permission.READ_EXTERNAL_STORAGE)
            == PackageManager.PERMISSION_GRANTED;
    }

    static void requestStoragePermission(Activity activity) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            try {
                Intent i = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                    Uri.parse("package:" + activity.getPackageName()));
                activity.startActivityForResult(i, REQ_STORAGE_PERMISSION);
            } catch (Exception e) {
                activity.startActivityForResult(
                    new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION),
                    REQ_STORAGE_PERMISSION);
            }
        } else {
            activity.requestPermissions(
                new String[] { Manifest.permission.READ_EXTERNAL_STORAGE },
                REQ_STORAGE_PERMISSION);
        }
    }

    static String validateFolder(File dir) {
        if (dir == null || !dir.isDirectory()) return "Folder does not exist.";
        if (!dir.canRead()) return "Cannot read folder (grant storage permission first).";
        File exe = new File(dir, "Battle_Realms_F.exe");
        if (!exe.isFile()) return "Missing Battle_Realms_F.exe. Choose Zen Edition 1.60.1 (DX9); "
            + "the GOG classic Battle Realms + Winter of the Wolf is a different release.";
        File xlsx = new File(dir, "Battle Realms.xlsx");
        if (!xlsx.isFile()) return "Missing Battle Realms.xlsx in this folder.";
        for (String sub : REQUIRED_DIRS) {
            if (!new File(dir, sub).isDirectory()) {
                return "Missing required game folder: " + sub + "/";
            }
        }
        long size = exe.length();
        if (size != EXPECTED_EXE_SIZE) {
            return String.format(Locale.US,
                "Incompatible Battle_Realms_F.exe!\n\n"
                + "Found: %,d bytes\n"
                + "Required: %,d bytes (Battle Realms: Zen Edition 1.60.1, 32-bit x86 DirectX 9).\n\n"
                + "Newer Steam builds (such as Build 25568087 / DirectX 11) have a different executable layout and cannot be loaded by this recompilation.",
                size, EXPECTED_EXE_SIZE);
        }
        long crc = computeCrc32(exe);
        if (crc != EXPECTED_EXE_CRC32) {
            return String.format(Locale.US,
                "Incompatible Battle_Realms_F.exe (checksum mismatch)!\n\n"
                + "Found CRC32: %08x\n"
                + "Required CRC32: %08x (Battle Realms: Zen Edition 1.60.1, 32-bit x86 DirectX 9).\n\n"
                + "Make sure the executable is an unmodified 1.60.1 DX9 copy.",
                crc, EXPECTED_EXE_CRC32);
        }
        return null; // Valid!
    }

    static boolean isValidFolderQuick(File dir) {
        if (dir == null || !dir.isDirectory()) return false;
        File exe = new File(dir, "Battle_Realms_F.exe");
        if (!exe.isFile() || exe.length() != EXPECTED_EXE_SIZE) return false;
        if (!new File(dir, "Battle Realms.xlsx").isFile()) return false;
        for (String sub : REQUIRED_DIRS) {
            if (!new File(dir, sub).isDirectory()) return false;
        }
        return true;
    }

    static void open(Activity activity, File startDir, boolean allowDownloadFallback, Callback callback) {
        if (!hasStoragePermission(activity)) {
            new AlertDialog.Builder(activity, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle("Storage Access Needed")
                .setMessage("To browse and load a local Battle Realms: Zen Edition 1.60.1 (DX9) folder from your phone storage (e.g. Download / SHAREit), allow All Files Access on the next screen.")
                .setPositiveButton("Grant Permission", (d, w) -> requestStoragePermission(activity))
                .setNegativeButton("Cancel", null)
                .show();
            return;
        }
        File dir = (startDir != null && startDir.isDirectory() && startDir.canRead())
            ? startDir : Environment.getExternalStorageDirectory();
        showBrowserDialog(activity, dir, allowDownloadFallback, callback);
    }

    private static void showBrowserDialog(Activity activity, File currentDir,
                                          boolean allowDownloadFallback, Callback callback) {
        File[] children = currentDir.listFiles();
        List<File> dirs = new ArrayList<>();
        boolean hasExe = new File(currentDir, "Battle_Realms_F.exe").isFile();
        if (children != null) {
            Arrays.sort(children, (a, b) -> a.getName().compareToIgnoreCase(b.getName()));
            for (File f : children) {
                if (f.isDirectory() && !f.getName().startsWith(".")) dirs.add(f);
            }
        }

        List<String> labels = new ArrayList<>();
        final List<File> targets = new ArrayList<>();
        File parent = currentDir.getParentFile();
        if (parent != null && parent.canRead()) {
            labels.add("⬆  .. (Up one level)");
            targets.add(parent);
        }
        for (File d : dirs) {
            boolean looksLikeGame = new File(d, "Battle_Realms_F.exe").isFile();
            labels.add((looksLikeGame ? "⚔  " : "📁  ") + d.getName()
                + (looksLikeGame ? "  [Game Found]" : ""));
            targets.add(d);
        }
        if (labels.isEmpty()) {
            labels.add("(No subfolders here)");
            targets.add(null);
        }

        String title = currentDir.getAbsolutePath();
        if (title.startsWith("/storage/emulated/0")) {
            title = "Internal Storage" + title.substring("/storage/emulated/0".length());
        }

        AlertDialog.Builder builder = new AlertDialog.Builder(
                activity, android.R.style.Theme_DeviceDefault_Dialog_Alert)
            .setTitle(hasExe ? "⚔ " + title : title)
            .setItems(labels.toArray(new String[0]), (d, which) -> {
                File next = targets.get(which);
                if (next != null) showBrowserDialog(activity, next, allowDownloadFallback, callback);
            })
            .setPositiveButton("Use This Folder", (d, w) -> {
                String error = validateFolder(currentDir);
                if (error == null) {
                    callback.onFolderSelected(currentDir);
                } else {
                    AlertDialog.Builder err = new AlertDialog.Builder(
                            activity, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                        .setTitle("Incompatible Game Folder")
                        .setMessage(error)
                        .setPositiveButton("Browse Again",
                            (d2, w2) -> showBrowserDialog(activity, currentDir, allowDownloadFallback, callback))
                        .setNegativeButton("Close", null);
                    if (allowDownloadFallback) {
                        err.setNeutralButton("Auto-Download 1.60.1",
                            (d2, w2) -> callback.onRequestDownloadFallback());
                    }
                    err.show();
                }
            })
            .setNegativeButton("Cancel", null);
        builder.show();
    }

    private static long computeCrc32(File file) {
        CRC32 crc = new CRC32();
        byte[] buf = new byte[128 * 1024];
        try (FileInputStream in = new FileInputStream(file)) {
            int n;
            while ((n = in.read(buf)) != -1) {
                crc.update(buf, 0, n);
            }
            return crc.getValue();
        } catch (IOException e) {
            return -1L;
        }
    }
}
