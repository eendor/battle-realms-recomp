package org.battlerealms.recomp;

import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.Arrays;
import java.util.Enumeration;
import java.util.List;
import java.util.UUID;
import java.util.zip.CRC32;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/** Imports data into an app-private pack. Only a fully validated pack is published. */
final class ModPack {
    private static final long MAX_BYTES = 2L << 30;
    private static final int MAX_ENTRIES = 8192;
    private static final List<String> DATA_DIRS = Arrays.asList(
        "levels", "effects", "interface", "models", "sound", "terrain", "textures", "aiprofiles");
    private static final List<String> CODE_TYPES = Arrays.asList(
        "exe", "dll", "so", "apk", "msi", "asi", "bat", "cmd", "ps1");
    private static final List<String> DATA_TYPES = Arrays.asList(
        "h2o", "bre", "sam", "wbr", "tts", "dds", "tga", "bmp", "wav", "ogg", "ini");

    private ModPack() {}

    static String label(File pack) {
        try (DataInputStream in = new DataInputStream(new FileInputStream(new File(pack, "name")))) {
            return in.readUTF();
        } catch (IOException ignored) {
            return pack.getName();
        }
    }

    /** Secondary layer is restricted to Levels so it cannot replace the gameplay workbook. */
    static boolean isMapOnly(File pack) {
        File[] entries = new File(pack, "data").listFiles();
        return entries != null && entries.length == 1 && entries[0].isDirectory()
            && entries[0].getName().equals("levels") && containsMap(entries[0]);
    }

    private static boolean containsMap(File directory) {
        File[] entries = directory.listFiles();
        if (entries == null) return false;
        for (File entry : entries) {
            if (entry.isDirectory() && containsMap(entry)) return true;
            if (entry.isFile() && (entry.getName().endsWith(".bre") || entry.getName().endsWith(".sam"))) return true;
        }
        return false;
    }

    // Called on a worker thread. Concurrent pickers cannot clean each other's staging.
    static synchronized File install(File library, String name, InputStream input) throws IOException {
        mkdir(library);
        File[] abandoned = library.listFiles((dir, child) -> child.startsWith(".staging-"));
        if (abandoned != null) for (File dir : abandoned) remove(dir);
        String id = UUID.randomUUID().toString();
        File pending = new File(library, ".staging-" + id);
        File data = new File(pending, "data");
        File pack = new File(library, "pack-" + id);
        byte[] buffer = new byte[64 * 1024];
        try {
            mkdir(data);
            String lower = asciiLower(name);
            if (lower.endsWith(".bre") || lower.endsWith(".sam")) {
                validateName(name);
                if (name.indexOf('/') >= 0 || name.indexOf('\\') >= 0) throw new IOException("Invalid map name.");
                File levels = new File(data, "levels");
                mkdir(levels);
                copy(input, new File(levels, lower), MAX_BYTES, buffer, null);
            } else if (lower.endsWith(".xlsx")) {
                File workbook = new File(data, "battle realms.xlsx");
                copy(input, workbook, MAX_BYTES, buffer, null);
            } else if (lower.endsWith(".zip")) {
                File archive = new File(pending, "import.zip");
                copy(input, archive, MAX_BYTES, buffer, null);
                unpack(archive, data, buffer);
                if (!archive.delete()) throw new IOException("Could not release the temporary ZIP.");
            } else {
                throw new IOException("Choose a data ZIP, a .bre/.sam map, or a gameplay .xlsx. Unpack RAR/7z files first.");
            }
            File workbook = new File(data, "battle realms.xlsx");
            if (workbook.isFile()) {
                try (ZipFile sheet = new ZipFile(workbook)) {
                    if (sheet.getEntry("xl/workbook.xml") == null || sheet.getEntry("[Content_Types].xml") == null)
                        throw new IOException("The selected file is not an OpenXML game workbook.");
                }
            }
            try (DataOutputStream out = new DataOutputStream(new FileOutputStream(new File(pending, "name")))) {
                out.writeUTF(name.length() > 160 ? name.substring(0, 160) : name);
            }
            if (!pending.renameTo(pack)) throw new IOException("Could not publish the imported pack.");
            return pack;
        } finally {
            if (pending.exists()) remove(pending);
        }
    }

    private static void unpack(File archive, File data, byte[] buffer) throws IOException {
        int installed = 0;
        long remaining = MAX_BYTES;
        try (ZipFile zip = new ZipFile(archive)) {
            if (zip.size() > MAX_ENTRIES) throw new IOException("Too many files in this mod.");
            Enumeration<? extends ZipEntry> entries = zip.entries();
            while (entries.hasMoreElements()) {
                ZipEntry entry = entries.nextElement();
                String name = entry.getName().replace('\\', '/');
                while (name.startsWith("./")) name = name.substring(2);
                if (entry.isDirectory()) {
                    if (name.isEmpty()) continue;
                    if (name.endsWith("/")) name = name.substring(0, name.length() - 1);
                }
                validateName(name);
                if (entry.isDirectory() || name.startsWith("__MACOSX/") || name.startsWith("._") || name.contains("/._"))
                    continue;
                String relative = gamePath(asciiLower(name));
                if (relative == null) continue;  // documentation, previews and workshop metadata
                long size = entry.getSize();
                if (size < 1 || size > remaining) throw new IOException("Empty or oversized mod entry: " + name);
                File target = new File(data, relative);
                mkdir(target.getParentFile());
                CRC32 crc = new CRC32();
                try (InputStream in = zip.getInputStream(entry)) {
                    long written = copy(in, target, size, buffer, crc);
                    if (written != size || crc.getValue() != entry.getCrc())
                        throw new IOException("Incomplete mod entry: " + name);
                }
                remaining -= size;
                ++installed;
            }
        }
        if (installed == 0) throw new IOException("No compatible Zen 1.60.1 game data or maps in this ZIP.");
    }

    private static String gamePath(String name) throws IOException {
        String[] parts = name.split("/");
        String leaf = parts[parts.length - 1];
        String ext = leaf.substring(leaf.lastIndexOf('.') + 1);
        if (leaf.equals("battle realms.dat") || leaf.equals("battlerealms.dat"))
            throw new IOException("Classic Battle Realms database mods are not Zen 1.60.1 workbooks.");
        if (CODE_TYPES.contains(ext))
            throw new IOException("This pack includes executable code (" + leaf + "). Choose a data-only pack.");
        if (leaf.equals("battle realms.xlsx") || leaf.equals("battlerealms.xlsx")) return "battle realms.xlsx";
        int offset = 0;
        for (int i = 0; i < parts.length - 1; ++i) {
            if (DATA_DIRS.contains(parts[i])) return DATA_TYPES.contains(ext) ? name.substring(offset) : null;
            offset += parts[i].length() + 1;
        }
        if (ext.equals("bre") || ext.equals("sam")) return "levels/" + leaf;
        return null;
    }

    // The Win32 overlay uses the same ASCII fold; original non-ASCII bytes are preserved.
    private static String asciiLower(String name) {
        StringBuilder result = new StringBuilder(name);
        for (int i = 0; i < result.length(); ++i) {
            char ch = result.charAt(i);
            if (ch >= 'A' && ch <= 'Z') result.setCharAt(i, (char)(ch + ('a' - 'A')));
        }
        return result.toString();
    }

    private static void validateName(String name) throws IOException {
        String[] parts = name.split("/", -1);
        if (name.length() > 480 || parts.length > 24 || name.indexOf(':') >= 0)
            throw new IOException("Unsupported path in mod.");
        for (String part : parts) {
            if (part.isEmpty() || part.equals(".") || part.equals("..") || part.length() > 240)
                throw new IOException("Invalid path in mod.");
            for (int i = 0; i < part.length(); ++i)
                if (Character.isISOControl(part.charAt(i))) throw new IOException("Invalid character in mod path.");
        }
    }

    private static long copy(InputStream in, File target, long limit, byte[] buffer, CRC32 crc) throws IOException {
        if (!target.createNewFile()) throw new IOException("Duplicate game path: " + target.getName());
        long count = 0;
        try (OutputStream out = new FileOutputStream(target)) {
            int n;
            while ((n = in.read(buffer)) != -1) {
                count += n;
                if (count > limit) throw new IOException("Mod exceeds its file or pack size limit.");
                out.write(buffer, 0, n);
                if (crc != null) crc.update(buffer, 0, n);
            }
        }
        if (count == 0) throw new IOException("Empty mod file: " + target.getName());
        return count;
    }

    private static void mkdir(File dir) throws IOException {
        if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("Cannot create " + dir.getName());
    }

    // Only used on our own private staging/pack directories. ZIP entries are always regular files.
    static void remove(File file) throws IOException {
        if (file.isDirectory()) {
            File[] children = file.listFiles();
            if (children == null) throw new IOException("Cannot list " + file.getName());
            for (File child : children) remove(child);
        }
        if (!file.delete()) throw new IOException("Cannot remove " + file.getName());
    }
}
