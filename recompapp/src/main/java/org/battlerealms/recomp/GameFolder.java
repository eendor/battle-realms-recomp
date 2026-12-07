package org.battlerealms.recomp;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.util.Locale;
import java.util.StringJoiner;
import java.util.zip.CRC32;

/** Finds the actual on-disk files and checks the executable this port was lifted from. */
final class GameFolder {
    static final String EXE_NAME = "Battle_Realms_F.exe";
    private static final long EXE_SIZE = 4_523_008L;
    private static final long EXE_CRC32 = 0x6f1745edL;

    private static final String WORKBOOK = "Battle Realms.xlsx";
    private static final String[] REQUIRED_DIRS = {
        "Interface", "Levels", "Models", "Sound", "Terrain", "Textures", "Scripts"
    };

    private GameFolder() {}

    static File findExecutable(File dir) {
        return dir == null ? null : findChild(dir.listFiles(), EXE_NAME, false);
    }

    private static File findChild(File[] children, String name, boolean wantDir) {
        File match = null;
        if (children != null) {
            for (File child : children) {
                if (child.getName().equalsIgnoreCase(name)
                        && (wantDir ? child.isDirectory() : child.isFile())) {
                    if (child.getName().equals(name)) return child;
                    if (match == null) match = child;
                }
            }
        }
        return match;
    }

    static String validate(File dir) {
        return validate(dir, EXE_SIZE, EXE_CRC32);
    }

    static String validate(File dir, long expectedSize, long expectedCrc) {
        if (dir == null || !dir.isDirectory()) return "Folder does not exist.";
        File[] children = dir.listFiles();
        if (children == null) return "Cannot read folder. Check storage access.";

        File exe = findChild(children, EXE_NAME, false);
        StringJoiner missing = new StringJoiner(", ");
        if (exe == null) missing.add(EXE_NAME);
        if (findChild(children, WORKBOOK, false) == null) missing.add(WORKBOOK);
        for (String sub : REQUIRED_DIRS) {
            if (findChild(children, sub, true) == null) missing.add(sub + "/");
        }
        if (missing.length() > 0) return "Missing: " + missing;

        CRC32 crc = new CRC32();
        try (FileInputStream in = new FileInputStream(exe)) {
            long size = in.getChannel().size();
            if (size != expectedSize) {
                return String.format(Locale.US,
                    "Incompatible %s: found %,d bytes; requires %,d bytes "
                    + "(Battle Realms: Zen Edition 1.60.1, 32-bit DirectX 9).",
                    exe.getName(), size, expectedSize);
            }
            byte[] buffer = new byte[128 * 1024];
            int n;
            while ((n = in.read(buffer)) != -1) {
                crc.update(buffer, 0, n);
            }
        } catch (IOException e) {
            return "Cannot read " + exe.getName() + ". Check storage access or copy the file again.";
        }
        if (crc.getValue() != expectedCrc) {
            return String.format(Locale.US,
                "Incompatible %s: found CRC32 %08x; requires %08x. "
                + "Use the exact, unmodified Battle Realms: Zen Edition 1.60.1 (32-bit DirectX 9) executable.",
                exe.getName(), crc.getValue(), expectedCrc);
        }
        return null;
    }
}
