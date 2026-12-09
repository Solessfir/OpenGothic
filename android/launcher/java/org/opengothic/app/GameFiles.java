package org.opengothic.app;

import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Game installations on the phone: what OpenGothic reads, which game a folder holds, removal. */
final class GameFiles {
    // Same rules as the ZIP import (android/tools/game_package.py): the engine reads Data, _work and two ini files
    private static final String[] BLOCKED = {".exe", ".dll", ".bat", ".cmd", ".ps1", ".lnk", ".sav", ".log"};
    private static final String[] SYSTEM_FILES = {"gothicgame.ini", "thechroniclesofmyrtana.ini"};
    static final String CLASSIC_INI = "g2_classic.ini";

    private GameFiles() {
    }

    /** Child by name, ignoring case like the engine does: Windows installations mix "Data", "DATA" and "data". */
    static File child(File dir, String name) {
        File[] list = dir == null ? null : dir.listFiles();
        if (list == null) return null;
        for (File f : list) {
            if (f.getName().equalsIgnoreCase(name)) return f;
        }
        return null;
    }

    static boolean isInstallation(File dir) {
        File data = child(dir, "Data");
        File work = child(dir, "_work");
        return data != null && data.isDirectory() && work != null && work.isDirectory();
    }

    /**
     * The engine refuses to start without _work/Data/Scripts/_compiled, even for a mod that keeps its scripts in archives.
     * Steam downloads of Archolos can lack that folder, so it is created when missing.
     */
    static void ensureScriptsFolder(File game) throws IOException {
        File dir = game;
        for (String name : new String[] {"_work", "Data", "Scripts", "_compiled"}) {
            File next = child(dir, name);
            dir = next != null ? next : new File(dir, name);
        }
        if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("Cannot create " + dir);
    }

    /** Archives that do not start like a VDF, such as files an interrupted download left zeroed. */
    static List<String> damaged(File game) {
        List<String> ret = new ArrayList<>();
        File data = child(game, "Data");
        if (data != null) damaged(data, ret);
        return ret;
    }

    private static void damaged(File dir, List<String> ret) {
        File[] list = dir.listFiles();
        if (list == null) return;
        for (File f : list) {
            if (f.isDirectory()) {
                damaged(f, ret);
                continue;
            }
            String name = f.getName().toLowerCase(Locale.ROOT);
            // The engine skips empty archives, and anything shorter cannot hold the header
            if (!(name.endsWith(".vdf") || name.endsWith(".mod")) || f.length() < 296) continue;
            try (RandomAccessFile in = new RandomAccessFile(f, "r")) {
                byte[] signature = new byte[12];
                in.seek(256);
                in.readFully(signature);
                if (!new String(signature, StandardCharsets.ISO_8859_1).equals("PSVDSC_V2.00")) ret.add(f.getName());
            } catch (IOException e) {
                ret.add(f.getName());
            }
        }
    }

    /**
     * Gothic I and II play their music from DirectMusic segments, normally loose in _work/Data/Music and sometimes packed in
     * an archive. Some copies of the game come without them.
     */
    static int musicFiles(File game) {
        int loose = countSegments(child(child(child(game, "_work"), "Data"), "Music"));
        return loose > 0 ? loose : archivedSegments(child(game, "Data"));
    }

    private static int archivedSegments(File dir) {
        File[] list = dir == null ? null : dir.listFiles();
        if (list == null) return 0;
        int ret = 0;
        for (File f : list) {
            String name = f.getName().toLowerCase(Locale.ROOT);
            if (f.isDirectory()) {
                ret += archivedSegments(f);
            } else if (name.endsWith(".vdf") || name.endsWith(".mod")) {
                try {
                    ret += catalog(f, ".SGT").size();
                } catch (IOException e) {
                    // A damaged archive is reported by damaged()
                }
            }
        }
        return ret;
    }

    private static int countSegments(File dir) {
        File[] list = dir == null ? null : dir.listFiles();
        if (list == null) return 0;
        int ret = 0;
        for (File f : list) {
            if (f.isDirectory()) ret += countSegments(f);
            else if (f.getName().toLowerCase(Locale.ROOT).endsWith(".sgt")) ++ret;
        }
        return ret;
    }

    /** Archolos keeps a voice-over in KM_Speech1..6XX.mod and KM_SoundXX.mod, XX its language; the engine skips a file renamed to .off. */
    private static final Pattern VOICE = Pattern.compile("km_(speech\\d|sound)(pl|ru)\\.mod(\\.off)?");

    /** The voice-overs of Archolos on the phone by language code ("pl", "ru"), true for the ones the engine loads. */
    static Map<String, Boolean> voices(File game) {
        Map<String, Boolean> ret = new TreeMap<>();
        for (File f : voiceFiles(game)) {
            Matcher m = VOICE.matcher(f.getName().toLowerCase(Locale.ROOT));
            if (!m.matches()) continue;
            boolean on = m.group(3) == null;
            Boolean before = ret.get(m.group(2));
            ret.put(m.group(2), on || (before != null && before));
        }
        return ret;
    }

    /** The code in the file names of the voice-over in a Steam language. */
    static String voiceCode(String language) {
        return "russian".equals(language) ? "ru" : "pl";
    }

    /** Turns on the files of one voice-over and turns off the others. */
    static void selectVoice(File game, String code) throws IOException {
        for (File f : voiceFiles(game)) {
            Matcher m = VOICE.matcher(f.getName().toLowerCase(Locale.ROOT));
            if (!m.matches()) continue;
            boolean want = m.group(2).equals(code);
            boolean on = m.group(3) == null;
            if (want == on) continue;
            String name = f.getName();
            File to = new File(f.getParentFile(), on ? name + ".off" : name.substring(0, name.length() - 4));
            // A repair can bring a turned off file back, the newer copy wins
            if (to.exists()) delete(to);
            if (!f.renameTo(to)) throw new IOException("Cannot rename " + f);
        }
    }

    static void removeVoice(File game, String code) throws IOException {
        for (File f : voiceFiles(game)) {
            Matcher m = VOICE.matcher(f.getName().toLowerCase(Locale.ROOT));
            if (m.matches() && m.group(2).equals(code)) delete(f);
        }
    }

    private static List<File> voiceFiles(File game) {
        List<File> ret = new ArrayList<>();
        File data = child(game, "Data");
        File[] list = data == null ? null : data.listFiles();
        if (list != null) Collections.addAll(ret, list);
        return ret;
    }

    /** Steam's Gothic II brings the game without the addon as a mod: Data/ModVDF/g2_classic.mod and a language archive such as g2_classic_en.mod. */
    static List<String> classicMods(File game) {
        List<String> ret = new ArrayList<>();
        File mods = child(child(game, "Data"), "ModVDF");
        File[] list = mods == null ? null : mods.listFiles();
        if (list == null) return ret;
        for (File f : list) {
            String name = f.getName().toLowerCase(Locale.ROOT);
            if (f.isFile() && f.length() > 0 && name.startsWith("g2_classic") && name.endsWith(".mod")) ret.add(f.getName());
        }
        Collections.sort(ret);
        return ret;
    }

    private static boolean isClassicIni(String lowerName) {
        return lowerName.startsWith("g2_classic") && lowerName.endsWith(".ini");
    }

    /**
     * The ini the engine runs the Classic mod by: Steam's own, or, for a download from before the launcher kept it,
     * an equivalent with the archives that are there. Returns its name in System.
     */
    static String classicIni(File game) throws IOException {
        File system = child(game, "System");
        File[] list = system == null ? null : system.listFiles();
        String found = null;
        if (list != null) {
            for (File f : list) {
                String n = f.getName().toLowerCase(Locale.ROOT);
                if (f.isFile() && isClassicIni(n) && (found == null || n.equals(CLASSIC_INI))) found = f.getName();
            }
        }
        if (found != null) return found;
        if (system == null) system = new File(game, "System");
        if (!system.isDirectory() && !system.mkdirs()) throw new IOException("Cannot create " + system);
        String ini = "[INFO]\r\nTitle=Gothic II Classic\r\n[FILES]\r\nVDF=" + String.join(" ", classicMods(game))
                + "\r\n[SETTINGS]\r\nWorld=NewWorld\\NewWorld.zen\r\nPlayer=PC_HERO\r\n";
        try (java.io.FileOutputStream out = new java.io.FileOutputStream(new File(system, CLASSIC_INI))) {
            out.write(ini.getBytes(StandardCharsets.ISO_8859_1));
        }
        return CLASSIC_INI;
    }

    /** Copies the files the target folder does not have yet. */
    static void copyMissing(File from, File to, String... names) {
        for (String name : names) {
            File src = new File(from, name), dst = new File(to, name);
            if (!src.isFile() || dst.exists()) continue;
            try {
                if (!to.isDirectory() && !to.mkdirs()) return;
                try (java.io.InputStream in = new java.io.FileInputStream(src); java.io.OutputStream out = new java.io.FileOutputStream(dst)) {
                    byte[] buffer = new byte[8192];
                    for (int n; (n = in.read(buffer)) > 0; ) out.write(buffer, 0, n);
                }
            } catch (IOException e) {
                dst.delete();
            }
        }
    }

    /** Removes everything a Windows installation has that the engine never reads. */
    static void prune(File root) throws IOException {
        File[] list = root.listFiles();
        if (list == null) throw new IOException("Cannot read " + root);
        for (File f : list) {
            String name = f.getName().toLowerCase(Locale.ROOT);
            if ((name.equals("data") || name.equals("_work")) && f.isDirectory()) {
                pruneTree(f);
            } else if (name.equals("system") && f.isDirectory()) {
                File[] system = f.listFiles();
                if (system == null) continue;
                for (File s : system) {
                    String n = s.getName().toLowerCase(Locale.ROOT);
                    if (!s.isFile() || !(contains(SYSTEM_FILES, n) || isClassicIni(n))) delete(s);
                }
            } else {
                delete(f);
            }
        }
    }

    private static void pruneTree(File dir) throws IOException {
        File[] list = dir.listFiles();
        if (list == null) return;
        for (File f : list) {
            if (f.isDirectory()) {
                pruneTree(f);
            } else {
                String name = f.getName().toLowerCase(Locale.ROOT);
                for (String suffix : BLOCKED) {
                    if (name.endsWith(suffix)) {
                        delete(f);
                        break;
                    }
                }
            }
        }
    }

    /** The launcher folder of the game in an installation, or null when it is none of the three. */
    static String detect(File root) throws IOException {
        File system = child(root, "System");
        File archolos = child(system, "TheChroniclesOfMyrtana.ini");
        if (archolos != null && archolos.isFile()) return "Archolos";
        File data = child(root, "Data");
        Set<String> worlds = new HashSet<>();
        File worldsVdf = child(data, "Worlds.vdf");
        if (worldsVdf != null && worldsVdf.isFile()) worlds.addAll(worldNames(worldsVdf));
        File addon = child(data, "Worlds_Addon.vdf");
        if (addon != null && addon.isFile()) worlds.addAll(worldNames(addon));
        if (worlds.contains("WORLD.ZEN")) return "Gothic1";
        if (worlds.contains("NEWWORLD.ZEN") || worlds.contains("ADDONWORLD.ZEN")) return "Gothic2";
        return null;
    }

    /** World names from a VDF catalog. */
    static Set<String> worldNames(File vdf) throws IOException {
        return catalog(vdf, ".ZEN");
    }

    /** Upper-case names of the files in a VDF catalog that end with suffix, the layout ZenKit's Vfs.cc reads. */
    private static Set<String> catalog(File vdf, String suffix) throws IOException {
        Set<String> names = new HashSet<>();
        try (RandomAccessFile in = new RandomAccessFile(vdf, "r")) {
            byte[] header = new byte[296];
            in.readFully(header);
            String signature = new String(header, 256, 12, StandardCharsets.ISO_8859_1);
            if (!signature.equals("PSVDSC_V2.00")) throw new IOException("Invalid archive: " + vdf.getName());
            long count = u32(header, 272);
            long offset = u32(header, 288);
            if (offset == 0) offset = 296;
            if (offset < 296 || count > 1000000 || offset + count * 80 > in.length()) {
                throw new IOException("Invalid catalog: " + vdf.getName());
            }
            in.seek(offset);
            byte[] entry = new byte[80];
            for (long i = 0; i < count; ++i) {
                in.readFully(entry);
                if ((u32(entry, 72) & 0x80000000L) != 0) continue;
                int end = 0;
                while (end < 64 && entry[end] != 0) ++end;
                String name = new String(entry, 0, end, StandardCharsets.ISO_8859_1).trim().toUpperCase(Locale.ROOT);
                if (name.endsWith(suffix)) names.add(name);
            }
        }
        return names;
    }

    private static long u32(byte[] b, int at) {
        return (b[at] & 0xFFL) | (b[at + 1] & 0xFFL) << 8 | (b[at + 2] & 0xFFL) << 16 | (b[at + 3] & 0xFFL) << 24;
    }

    private static boolean contains(String[] list, String value) {
        for (String s : list) {
            if (s.equals(value)) return true;
        }
        return false;
    }

    /** A value from an ini file such as Gothic.ini, or null. */
    static String iniValue(File ini, String section, String key) {
        String current = "";
        try (java.io.BufferedReader in = new java.io.BufferedReader(new java.io.InputStreamReader(new java.io.FileInputStream(ini), StandardCharsets.ISO_8859_1))) {
            for (String line; (line = in.readLine()) != null; ) {
                line = line.trim();
                if (line.startsWith("[") && line.endsWith("]")) {
                    current = line.substring(1, line.length() - 1);
                } else if (current.equalsIgnoreCase(section)) {
                    int eq = line.indexOf('=');
                    if (eq > 0 && line.substring(0, eq).trim().equalsIgnoreCase(key)) return line.substring(eq + 1).trim();
                }
            }
        } catch (IOException e) {
            // A game that never started has no Gothic.ini yet
        }
        return null;
    }

    static void delete(File f) throws IOException {
        File[] list = f.listFiles();
        if (list != null) {
            for (File c : list) delete(c);
        }
        if (f.exists() && !f.delete()) throw new IOException("Cannot delete " + f);
    }

    /** Moves the files of a directory into another one, leaving files that already exist there. */
    static void moveMissing(File from, File to) throws IOException {
        File[] list = from.listFiles();
        if (list == null) return;
        if (!to.isDirectory() && !to.mkdirs()) throw new IOException("Cannot create " + to);
        for (File f : list) {
            File target = new File(to, f.getName());
            if (f.isFile() && !target.exists() && !f.renameTo(target)) throw new IOException("Cannot move " + f.getName());
        }
    }
}
