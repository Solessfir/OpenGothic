package org.opengothic.app;

import android.annotation.TargetApi;
import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.net.Uri;
import android.os.Build;
import android.os.SystemClock;

import org.json.JSONObject;
import org.opengothic.launcher.R;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileReader;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Date;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * Problem reports as issues in the developer's private GitHub repository: the game's logs, how Android ended the game process,
 * and the phone. A save goes along only when the player picks one; Steam data stays out.
 */
final class Reports {
    /** GitHub takes 65536 characters per issue. */
    private static final int ISSUE_SIZE = 60000;

    private Reports() {
    }

    /** The report was filed, but its save did not arrive. */
    static final class SaveNotSent extends IOException {
        SaveNotSent(String message) {
            super(message);
        }
    }

    /** The report was filed, but its screenshots did not arrive. */
    static final class ShotsNotSent extends IOException {
        ShotsNotSent(String message) {
            super(message);
        }
    }

    static final int MAX_SHOTS = 3;
    /** The relay takes 64 MB per file; a minute or so of phone video. */
    static final long MAX_VIDEO = 60L * 1000 * 1000;
    /** Longest side of a sent screenshot: enough to see the problem, small enough for a phone upload. */
    private static final int SHOT_SIZE = 1920;

    /** The game started last, see LauncherActivity.play. */
    static Library.Game lastPlayed(File root) {
        try (BufferedReader in = new BufferedReader(new FileReader(new File(root, "game.txt")))) {
            String line = in.readLine();
            return line == null ? null : Library.byFolder(line.trim());
        } catch (IOException e) {
            return null;
        }
    }

    /** How the game process ended, newest first. Empty before Android 11. */
    static List<ApplicationExitInfo> gameExits(Context c) {
        if (Build.VERSION.SDK_INT < 30) return Collections.emptyList();
        List<ApplicationExitInfo> ret = new ArrayList<>();
        for (ApplicationExitInfo e : c.getSystemService(ActivityManager.class).getHistoricalProcessExitReasons(c.getPackageName(), 0, 0)) {
            if (e.getProcessName().endsWith(":game")) ret.add(e);
        }
        return ret;
    }

    /** What went wrong, or 0 when the player quit or left the game and Android closed it later. */
    @TargetApi(30)
    static int problem(ApplicationExitInfo e) {
        boolean shown = e.getImportance() <= ActivityManager.RunningAppProcessInfo.IMPORTANCE_FOREGROUND;
        switch (e.getReason()) {
            case ApplicationExitInfo.REASON_CRASH:
            case ApplicationExitInfo.REASON_CRASH_NATIVE:
                return R.string.og_problem_crash;
            case ApplicationExitInfo.REASON_ANR:
                return R.string.og_problem_frozen;
            case ApplicationExitInfo.REASON_EXIT_SELF:
                return e.getStatus() != 0 ? R.string.og_problem_error : 0;
            case ApplicationExitInfo.REASON_LOW_MEMORY:
                return shown ? R.string.og_problem_memory : 0;
            case ApplicationExitInfo.REASON_SIGNALED:
            case ApplicationExitInfo.REASON_INITIALIZATION_FAILURE:
                return shown ? R.string.og_problem_closed : 0;
            default:
                return 0;
        }
    }

    /** The game's saves, newest first. */
    static List<File> saves(Context c, Library.Game game) {
        File root = Library.root(c);
        File[] files = root == null || game == null ? null : Library.user(root, game).listFiles((dir, name) -> name.endsWith(".sav"));
        List<File> ret = new ArrayList<>();
        if (files != null) Collections.addAll(ret, files);
        ret.sort((a, b) -> Long.compare(b.lastModified(), a.lastModified()));
        return ret;
    }

    /** The name the player gave the save, from the header OpenGothic writes first into the archive. */
    static String saveTitle(File save) {
        try (ZipFile zip = new ZipFile(save)) {
            ZipEntry header = zip.getEntry("header");
            if (header == null) return save.getName();
            byte[] data = new byte[(int) Math.min(header.getSize(), 4096)];
            try (InputStream in = zip.getInputStream(header)) {
                int got = 0;
                for (int n; got < data.length && (n = in.read(data, got, data.length - got)) > 0; ) got += n;
            }
            // The tag "OpenGothic/Save" and its terminating zero, a 16-bit version, then the name as a 32-bit length and its bytes
            ByteBuffer b = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN);
            b.position(16 + 2);
            int length = b.getInt();
            if (length <= 0 || length > b.remaining()) return save.getName();
            String title = new String(data, b.position(), length, StandardCharsets.UTF_8).trim();
            return title.isEmpty() ? save.getName() : title;
        } catch (IOException | RuntimeException e) {
            return save.getName();
        }
    }

    /** The screenshot OpenGothic stores in the save, scaled down to about the given width. */
    static Bitmap savePreview(File save, int width) {
        try (ZipFile zip = new ZipFile(save)) {
            ZipEntry entry = zip.getEntry("preview.jpg");
            if (entry == null) return null;
            BitmapFactory.Options size = new BitmapFactory.Options();
            size.inJustDecodeBounds = true;
            try (InputStream in = zip.getInputStream(entry)) {
                BitmapFactory.decodeStream(in, null, size);
            }
            BitmapFactory.Options scaled = new BitmapFactory.Options();
            scaled.inSampleSize = 1;
            while (size.outWidth / (scaled.inSampleSize * 2) >= width) scaled.inSampleSize *= 2;
            try (InputStream in = zip.getInputStream(entry)) {
                return BitmapFactory.decodeStream(in, null, scaled);
            }
        } catch (IOException | RuntimeException e) {
            return null;
        }
    }

    /**
     * Sends the report to the relay named in the launcher config, which files the issue. The relay keeps the GitHub token,
     * so the app never holds one. A save and screenshots follow the report, which the relay links from the issue.
     */
    static void send(Context c, Library.Game game, String problem, String note, boolean suggestion, File save, List<Uri> shots)
            throws IOException {
        String relay = Updates.reportRelay(c);
        if (relay == null) throw new IOException(App.text(R.string.og_err_reports_unavailable));
        Map<String, String> report = new HashMap<>();
        report.put("install", Updates.installId(c));
        report.put("device", Updates.device());
        if (suggestion) {
            String line = note.split("\n", 2)[0];
            report.put("title", "Suggestion: " + (line.length() > 80 ? line.substring(0, 80) + "…" : line));
            report.put("body", note + "\n\n" + summary(c, game));
        } else {
            report.put("title", (problem != null ? problem : game.name + " problem") + " on " + Build.MANUFACTURER + " " + Build.MODEL
                    + " (OpenGothic " + Updates.installedVersion(c) + ")");
            report.put("body", body(c, game, note));
        }
        HttpURLConnection connection = (HttpURLConnection) new URL(relay).openConnection();
        try {
            connection.setConnectTimeout(15000);
            connection.setReadTimeout(30000);
            connection.setDoOutput(true);
            connection.setRequestProperty("Content-Type", "application/json");
            // A fixed length streams the body as it is written; otherwise it all goes out inside getResponseCode
            final byte[] json = new JSONObject(report).toString().getBytes(StandardCharsets.UTF_8);
            connection.setFixedLengthStreamingMode(json.length);
            int code = Stall.run(connection, stall -> {
                try (OutputStream out = connection.getOutputStream()) {
                    for (int at = 0; at < json.length; at += 4096) {
                        out.write(json, at, Math.min(4096, json.length - at));
                        stall.progress();
                    }
                }
                stall.written();
                return connection.getResponseCode();
            });
            if (code == 429) throw new IOException(App.text(R.string.og_err_reports_limit));
            if (code / 100 != 2) throw new IOException("The report server answered " + code + ".");
            if (save == null && shots.isEmpty()) return;
            JSONObject filed;
            try {
                filed = new JSONObject(read(connection.getInputStream()));
            } catch (IOException | org.json.JSONException e) {
                throw save != null ? new SaveNotSent(e.getMessage()) : new ShotsNotSent(e.getMessage());
            }
            String saveError = null;
            if (save != null) {
                try {
                    sendFile(relay, filed, save.getName(), save);
                } catch (IOException | org.json.JSONException e) {
                    saveError = e.getMessage();
                }
            }
            String shotsError = null;
            for (int i = 0; i < shots.size() && i < MAX_SHOTS; ++i) {
                File shot = new File(c.getCacheDir(), "report-attachment");
                try {
                    Uri picked = shots.get(i);
                    if (isVideo(c, picked)) {
                        // A video goes as it is: shrinking it would mean re-encoding on the phone
                        copy(c, picked, shot, MAX_VIDEO);
                        String type = c.getContentResolver().getType(picked);
                        String ext = android.webkit.MimeTypeMap.getSingleton().getExtensionFromMimeType(type);
                        sendFile(relay, filed, "video-" + (i + 1) + "." + (ext != null ? ext : "mp4"), shot);
                    } else {
                        shrink(c, picked, shot);
                        sendFile(relay, filed, "screenshot-" + (i + 1) + ".jpg", shot);
                    }
                } catch (IOException | org.json.JSONException | RuntimeException e) {
                    shotsError = e.getMessage();
                } finally {
                    shot.delete();
                }
            }
            if (saveError != null) throw new SaveNotSent(saveError);
            if (shotsError != null) throw new ShotsNotSent(shotsError);
        } finally {
            connection.disconnect();
        }
    }

    static boolean isVideo(Context c, Uri u) {
        String type = c.getContentResolver().getType(u);
        return type != null && type.startsWith("video/");
    }

    /** The picked file's size in bytes, -1 when the provider does not say. */
    static long size(Context c, Uri u) {
        try (android.database.Cursor cursor = c.getContentResolver().query(u, new String[] {android.provider.OpenableColumns.SIZE}, null, null, null)) {
            if (cursor != null && cursor.moveToFirst() && !cursor.isNull(0)) return cursor.getLong(0);
        } catch (RuntimeException ignored) {
            // Unknown size
        }
        return -1;
    }

    private static void copy(Context c, Uri from, File to, long limit) throws IOException {
        try (InputStream in = c.getContentResolver().openInputStream(from); OutputStream out = new java.io.FileOutputStream(to)) {
            if (in == null) throw new IOException("The file could not be read.");
            byte[] buffer = new byte[64 * 1024];
            long total = 0;
            for (int n; (n = in.read(buffer)) > 0; ) {
                total += n;
                if (total > limit) throw new IOException(App.text(R.string.og_report_video_too_large));
                out.write(buffer, 0, n);
            }
        }
    }

    /** A picked image or video scaled down to about the given width, for its thumbnail. */
    static Bitmap imagePreview(Context c, Uri image, int width) {
        if (Build.VERSION.SDK_INT >= 29) {
            try {
                return c.getContentResolver().loadThumbnail(image, new android.util.Size(width, width), null);
            } catch (IOException | RuntimeException ignored) {
                // Decode it below
            }
        }
        try {
            BitmapFactory.Options size = new BitmapFactory.Options();
            size.inJustDecodeBounds = true;
            try (InputStream in = c.getContentResolver().openInputStream(image)) {
                BitmapFactory.decodeStream(in, null, size);
            }
            BitmapFactory.Options scaled = new BitmapFactory.Options();
            scaled.inSampleSize = 1;
            while (size.outWidth / (scaled.inSampleSize * 2) >= width) scaled.inSampleSize *= 2;
            try (InputStream in = c.getContentResolver().openInputStream(image)) {
                return BitmapFactory.decodeStream(in, null, scaled);
            }
        } catch (IOException | RuntimeException e) {
            return null;
        }
    }

    /** A picked image as a JPEG of at most SHOT_SIZE on its longest side. */
    private static void shrink(Context c, Uri image, File out) throws IOException {
        BitmapFactory.Options size = new BitmapFactory.Options();
        size.inJustDecodeBounds = true;
        try (InputStream in = c.getContentResolver().openInputStream(image)) {
            BitmapFactory.decodeStream(in, null, size);
        }
        if (size.outWidth <= 0 || size.outHeight <= 0) throw new IOException("Not an image.");
        BitmapFactory.Options sampled = new BitmapFactory.Options();
        sampled.inSampleSize = 1;
        while (Math.max(size.outWidth, size.outHeight) / (sampled.inSampleSize * 2) >= SHOT_SIZE) sampled.inSampleSize *= 2;
        Bitmap bitmap;
        try (InputStream in = c.getContentResolver().openInputStream(image)) {
            bitmap = BitmapFactory.decodeStream(in, null, sampled);
        }
        if (bitmap == null) throw new IOException("Not an image.");
        float scale = Math.min(1f, (float) SHOT_SIZE / Math.max(bitmap.getWidth(), bitmap.getHeight()));
        if (scale < 1f) {
            Bitmap scaled = Bitmap.createScaledBitmap(bitmap, Math.round(bitmap.getWidth() * scale), Math.round(bitmap.getHeight() * scale), true);
            bitmap.recycle();
            bitmap = scaled;
        }
        try (OutputStream o = new java.io.FileOutputStream(out)) {
            bitmap.compress(Bitmap.CompressFormat.JPEG, 85, o);
        } finally {
            bitmap.recycle();
        }
    }

    private static void sendFile(String relay, JSONObject filed, String name, File save) throws IOException, org.json.JSONException {
        String query = "?issue=" + filed.getInt("number") + "&key=" + filed.getString("upload") + "&name=" + name;
        HttpURLConnection connection = (HttpURLConnection) new URL(relay.replaceAll("/+$", "") + "/save" + query).openConnection();
        try {
            connection.setConnectTimeout(15000);
            connection.setReadTimeout(120000);
            connection.setDoOutput(true);
            connection.setRequestMethod("PUT");
            connection.setRequestProperty("Content-Type", "application/octet-stream");
            connection.setFixedLengthStreamingMode(save.length());
            int code = Stall.run(connection, stall -> {
                try (InputStream in = new FileInputStream(save); OutputStream out = connection.getOutputStream()) {
                    byte[] buffer = new byte[64 * 1024];
                    for (int n; (n = in.read(buffer)) > 0; ) {
                        out.write(buffer, 0, n);
                        stall.progress();
                    }
                }
                stall.written();
                return connection.getResponseCode();
            });
            if (code / 100 != 2) throw new IOException("The report server answered " + code + ".");
        } finally {
            connection.disconnect();
        }
    }

    /**
     * Read timeouts do not cover writing: a network that silently drops an upload (some filter Cloudflare after the
     * first few KB) left the report "sending" forever. Without progress for a while the connection is closed.
     */
    private static final class Stall {
        interface Upload {
            int run(Stall stall) throws IOException;
        }

        private static final long LIMIT = 45000;
        private volatile long last = SystemClock.uptimeMillis();
        private volatile boolean fired;

        static int run(HttpURLConnection connection, Upload upload) throws IOException {
            Stall stall = new Stall();
            java.util.Timer timer = new java.util.Timer("report-stall", true);
            timer.schedule(new java.util.TimerTask() {
                @Override
                public void run() {
                    if (stall.last == Long.MAX_VALUE || SystemClock.uptimeMillis() - stall.last < LIMIT) return;
                    stall.fired = true;
                    connection.disconnect();
                    cancel();
                }
            }, 1000, 1000);
            try {
                return upload.run(stall);
            } catch (IOException e) {
                throw stall.fired ? new IOException(App.text(R.string.og_err_report_stalled)) : e;
            } finally {
                timer.cancel();
            }
        }

        void progress() {
            last = SystemClock.uptimeMillis();
        }

        /** The answer is covered by the read timeout. */
        void written() {
            last = Long.MAX_VALUE;
        }
    }

    private static String read(InputStream in) throws IOException {
        StringBuilder b = new StringBuilder();
        try (BufferedReader r = new BufferedReader(new InputStreamReader(in, StandardCharsets.UTF_8))) {
            for (String line; (line = r.readLine()) != null; ) b.append(line);
        }
        return b.toString();
    }

    private static String body(Context c, Library.Game game, String note) throws IOException {
        StringBuilder b = new StringBuilder();
        if (!note.isEmpty()) b.append(note).append("\n\n");
        b.append(summary(c, game)).append("\n\n");
        StringBuilder exits = new StringBuilder();
        for (ApplicationExitInfo e : gameExits(c)) exits.append(e).append('\n');
        section(b, "Game exits, newest first", exits.toString());
        File root = Library.root(c);
        if (root != null) {
            File user = Library.user(root, game);
            // Archolos plays its own OGG music
            if (!game.folder.equals("Archolos")) b.append("Music segments: ").append(GameFiles.musicFiles(new File(root, game.folder))).append("\n\n");
            section(b, written("crash.log", new File(user, "crash.log")), tail(new File(user, "crash.log"), 8000));
            section(b, "Performance and memory", ReportLog.diagnostics(new File(user, "log.txt")));
            section(b, "Shader statistics", ReportLog.shaderStats(new File(user, "log.txt")));
            section(b, "log.txt", tail(new File(user, "log.txt"), 8000));
            section(b, "steam-error.txt", tail(new File(root, "steam-error.txt"), 4000));
        }
        // Apps read only their own log, which holds the engine's output and crashes of the game process too.
        // The running launcher's lines are left out: its dialogs and keyboard would push the crash out of the issue.
        String self = Integer.toString(android.os.Process.myPid());
        StringBuilder log = new StringBuilder();
        Process logcat = new ProcessBuilder("logcat", "-d", "-v", "threadtime").redirectErrorStream(true).start();
        try (BufferedReader in = new BufferedReader(new InputStreamReader(logcat.getInputStream(), StandardCharsets.UTF_8))) {
            // A crashing thread can repeat the same line thousands of times and push the crash itself out of the issue,
            // so a run of repeats becomes one line and a count
            String line, previous = null;
            int repeats = 0;
            while ((line = in.readLine()) != null) {
                String[] field = line.trim().split("\\s+", 5);
                if (field.length >= 3 && field[2].equals(self)) continue;
                String message = field.length == 5 ? field[2] + " " + field[3] + " " + field[4] : line;
                if (message.equals(previous)) {
                    ++repeats;
                    continue;
                }
                if (repeats > 0) log.append("    (repeated ").append(repeats).append(" more times)\n");
                repeats = 0;
                previous = message;
                log.append(line).append('\n');
            }
            if (repeats > 0) log.append("    (repeated ").append(repeats).append(" more times)\n");
        } finally {
            logcat.destroy();
        }
        int room = ISSUE_SIZE - b.length() - 100;
        if (room > 0) section(b, "logcat", log.substring(Math.max(0, log.length() - room)));
        return b.toString();
    }

    /** One line about the launcher and the phone. */
    private static String summary(Context c, Library.Game game) {
        ActivityManager.MemoryInfo memory = new ActivityManager.MemoryInfo();
        c.getSystemService(ActivityManager.class).getMemoryInfo(memory);
        String soc = Build.VERSION.SDK_INT >= 31 ? ", " + Build.SOC_MANUFACTURER + " " + Build.SOC_MODEL : "";
        return String.format(Locale.ROOT, "OpenGothic %s, %s on %s %s%s, Android %s, %.1f GB RAM, install %s",
                Updates.installedVersion(c), game.title, Build.MANUFACTURER, Build.MODEL, soc, Build.VERSION.RELEASE, memory.totalMem / 1e9,
                Updates.installId(c));
    }

    /** The date tells whether a crash log belongs to this problem or an older one. */
    private static String written(String name, File f) {
        return name + ", written " + new SimpleDateFormat("yyyy-MM-dd HH:mm", Locale.ROOT).format(new Date(f.lastModified()));
    }

    private static void section(StringBuilder b, String title, String text) {
        if (text == null || text.isEmpty()) return;
        b.append("### ").append(title).append("\n````\n").append(text).append("\n````\n\n");
    }

    /** The end of a file, where the newest lines are. */
    private static String tail(File f, int max) throws IOException {
        if (!f.isFile()) return null;
        try (RandomAccessFile in = new RandomAccessFile(f, "r")) {
            long start = Math.max(0, in.length() - max);
            byte[] data = new byte[(int) (in.length() - start)];
            in.seek(start);
            in.readFully(data);
            return new String(data, StandardCharsets.UTF_8);
        }
    }
}
