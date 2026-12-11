package org.opengothic.app;

import org.tukaani.xz.LZMA2InputStream;
import org.tukaani.xz.LZMAInputStream;

import java.io.EOFException;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InterruptedIOException;
import java.io.OutputStream;
import java.nio.charset.Charset;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Comparator;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.concurrent.atomic.AtomicLong;
import java.util.zip.CRC32;
import java.util.zip.InflaterInputStream;

/**
 * Reads the files of an Inno Setup installer, the format of GOG's offline installers, so a game installs without
 * running Windows. Supports installers made with Inno Setup 5.2.5 and newer. The layout follows innoextract
 * (https://constexpr.org/innoextract/, zlib license), which documents the format.
 */
final class InnoSetup {
    /** Opens a file next to the installer at a byte offset; null when there is no such file. */
    interface Source {
        InputStream open(String name, long offset) throws IOException;
    }

    /** Where an installed file goes: its path below {app}, or null for a file of the uninstaller or another folder. */
    interface Target {
        java.io.File file(List<String> path) throws IOException;
    }

    interface Progress {
        void update(long done, long total);
    }

    /** A file the installer puts below {app}, and the data entry holding its bytes. */
    static final class Item {
        final List<String> path;
        final int data;

        Item(List<String> path, int data) {
            this.path = path;
            this.data = data;
        }
    }

    private static final class Data {
        int firstSlice;
        long chunkOffset, fileOffset, fileSize, chunkSize;
        byte[] checksum;
        boolean exeFilter, encrypted, compressed;
    }

    private static final byte[][] LOADER_MAGIC = {
            {'r', 'D', 'l', 'P', 't', 'S', (byte) 0xcd, (byte) 0xe6, (byte) 0xd7, '{', 0x0b, '*'},
            {'n', 'S', '5', 'W', '7', 'd', 'T', (byte) 0x83, (byte) 0xaa, 0x1b, 0x0f, 'j'},
    };
    /** The offset table sits in the loader's resources, near the start of the installer. */
    private static final long LOADER_SCAN = 32 * 1024 * 1024;
    private static final int LOADER_TABLE = 12 + 28 + 4;

    private static final int STORED = 0, ZLIB = 1, BZIP2 = 2, LZMA1 = 3, LZMA2 = 4;

    final List<Item> files = new ArrayList<>();
    final List<String> languages = new ArrayList<>();
    private final List<Data> data = new ArrayList<>();
    private final Source source;
    private final String exe;
    private final String sliceBase;
    /** The slice name the installer was built with, for slices of a renamed installer. */
    private String headerBase;
    private int version;
    private boolean unicode;
    private int compression;
    private long slicesPerDisk;
    private long dataOffset;

    private static int ver(int a, int b, int c, int d) {
        return a << 24 | b << 16 | c << 8 | d;
    }

    private static int ver(int a, int b, int c) {
        return ver(a, b, c, 0);
    }

    private InnoSetup(Source source, String exe) {
        this.source = source;
        this.exe = exe;
        String lower = exe.toLowerCase(java.util.Locale.ROOT);
        sliceBase = lower.endsWith(".exe") ? exe.substring(0, exe.length() - 4) : exe;
    }

    /** Reads the file list of an installer; fails for anything that is not a supported Inno Setup installer. */
    static InnoSetup read(Source source, String exe) throws IOException {
        InnoSetup setup = new InnoSetup(source, exe);
        setup.load();
        return setup;
    }

    private InputStream open(String name, long offset) throws IOException {
        InputStream in = source.open(name, offset);
        if (in == null) throw new IOException("Missing installer file: " + name);
        return in;
    }

    private void load() throws IOException {
        long headerOffset = findLoader();
        String versionText;
        try (InputStream in = open(exe, headerOffset)) {
            byte[] text = readFully(in, 64);
            int end = 0;
            while (end < text.length && text[end] != 0) ++end;
            versionText = new String(text, 0, end, StandardCharsets.ISO_8859_1);
        }
        parseVersion(versionText);
        // Inno 5.5.7 installers exist in a variant with a slightly different language entry
        int[] candidates = version == ver(5, 5, 7) ? new int[] {version, ver(5, 5, 7, 1)} : new int[] {version};
        IOException failure = null;
        for (int candidate : candidates) {
            version = candidate;
            try {
                loadHeaders(headerOffset + 64);
                return;
            } catch (IOException | RuntimeException e) {
                failure = e instanceof IOException ? (IOException) e : new IOException("Cannot read installer: " + e.getMessage());
                files.clear();
                languages.clear();
                data.clear();
            }
        }
        throw failure;
    }

    private long findLoader() throws IOException {
        byte[] window = new byte[1024 * 1024 + LOADER_TABLE];
        try (InputStream in = open(exe, 0)) {
            int length = 0;
            for (long scanned = 0; scanned < LOADER_SCAN; ) {
                int n = readSome(in, window, length);
                if (n == length) break;
                length = n;
                int last = length - LOADER_TABLE;
                for (int i = 0; i <= last; ++i) {
                    Long header = loaderTable(window, i);
                    if (header != null) return header;
                }
                if (last < 0) continue;
                // Keep the tail, a table may start there
                System.arraycopy(window, last + 1, window, 0, length - last - 1);
                scanned += last + 1;
                length -= last + 1;
            }
        }
        throw new IOException("Not an Inno Setup installer: " + exe);
    }

    /** The header offset from a loader offset table at the given position, or null when there is none. */
    private Long loaderTable(byte[] window, int at) throws IOException {
        for (byte[] magic : LOADER_MAGIC) {
            if (!regionMatches(window, at, magic)) continue;
            CRC32 crc = new CRC32();
            crc.update(window, at, 12 + 28);
            Reader t = new Reader(new java.io.ByteArrayInputStream(window, at + 12, 32));
            t.skip(4 + 4 + 4 + 4 + 4); // revision, unused, setup exe offset, size and checksum
            long header = t.u32();
            long data = t.u32();
            if (crc.getValue() != t.u32()) continue;
            dataOffset = data;
            return header;
        }
        return null;
    }

    private void parseVersion(String text) throws IOException {
        if (!text.contains("Inno Setup")) throw new IOException("Unknown installer format: " + text);
        int best = 0;
        for (int open = text.indexOf('('); open >= 0; open = text.indexOf('(', open + 1)) {
            int close = text.indexOf(')', open);
            if (close < 0) break;
            String[] parts = text.substring(open + 1, close).split("\\.");
            if (parts.length < 3 || parts.length > 4) continue;
            try {
                int[] v = new int[4];
                for (int i = 0; i < parts.length; ++i) v[i] = Integer.parseInt(parts[i]);
                best = Math.max(best, ver(v[0], v[1], v[2], v[3]));
            } catch (NumberFormatException ignored) {
                // Not a version in brackets
            }
        }
        if (best == 0) throw new IOException("Unknown installer format: " + text);
        if (best < ver(5, 2, 5)) throw new IOException("Installers made with Inno Setup older than 5.2.5 are not supported: " + text);
        version = best;
        unicode = best >= ver(6, 3, 0) || text.contains("(u)") || text.contains("(U)");
    }

    private void loadHeaders(long offset) throws IOException {
        long next;
        int[] counts;
        try (InputStream raw = open(exe, offset)) {
            Block block = new Block(raw);
            next = offset + block.length;
            Reader r = new Reader(block.stream(), unicode);
            counts = header(r);
            for (int i = 0; i < counts[0]; ++i) language(r);
            for (int i = 0; i < counts[1]; ++i) {
                r.skipString();
                r.skipString();
                r.skip(4);
            }
            for (int i = 0; i < counts[2]; ++i) r.skipString();
            for (int i = 0; i < counts[3]; ++i) {
                r.skipStrings(4);
                r.skip(20 + 1 + 1 + 8);
            }
            for (int i = 0; i < counts[4]; ++i) {
                r.skipStrings(5);
                r.skip(8 + 4 + 1 + 20 + 1 + 8);
            }
            for (int i = 0; i < counts[5]; ++i) {
                r.skipStrings(6);
                r.skip(4 + 1 + 20 + 1);
            }
            for (int i = 0; i < counts[6]; ++i) {
                r.skipStrings(1 + 6);
                r.skip(4 + 20 + 2 + 1);
            }
            for (int i = 0; i < counts[7]; ++i) file(r, counts[8]);
        }
        try (InputStream raw = open(exe, next)) {
            Reader r = new Reader(new Block(raw).stream());
            for (int i = 0; i < counts[8]; ++i) data.add(dataEntry(r));
        }
    }

    /** Reads the setup header and returns the entry counts up to the files, then the data entry count. */
    private int[] header(Reader r) throws IOException {
        int strings = 6; // name, versioned name, id, copyright, publisher, publisher URL
        if (version >= ver(5, 1, 13)) ++strings; // support phone
        strings += 3 + 2; // support URL, updates URL, version, default dir and group names
        r.skipStrings(strings);
        String base = r.string();
        r.skipStrings(3 + 1 + 2 + 1 + 4); // uninstall files dir, name, icon; mutex; user name, organisation; serial; readme, contact, comments, modify path
        if (version >= ver(5, 3, 8)) r.skipString();
        if (version >= ver(5, 3, 10)) r.skipString();
        if (version >= ver(5, 5, 0)) r.skipString();
        if (version >= ver(5, 5, 6)) r.skipString();
        if (version >= ver(5, 6, 1)) r.skipStrings(2);
        if (version >= ver(6, 3, 0)) r.skipStrings(2);
        r.skipStrings(3); // license and info texts
        if (version >= ver(5, 2, 1) && version < ver(5, 3, 10)) r.skipString();
        r.skipString(); // compiled code
        if (!unicode) r.skip(32); // lead bytes
        int[] counts = new int[9]; // languages, messages, permissions, types, components, tasks, directories, files, data
        for (int i = 0; i < counts.length; ++i) counts[i] = count(r);
        r.skip(7 * 4); // icons, ini, registry, delete, uninstall delete, run, uninstall run
        r.skip(20); // Windows versions
        if (version < ver(6, 4, 0, 1)) r.skip(8); // background colors
        if (version < ver(5, 5, 7)) r.skip(4); // image background color
        if (version >= ver(6, 0, 0)) r.skip(1 + 8); // wizard style and size
        if (version >= ver(5, 5, 7)) r.skip(1); // image alpha format
        if (version >= ver(6, 4, 0)) r.skip(4 + 44);
        else r.skip((version >= ver(5, 3, 9) ? 20 : 16) + 8); // password hash and salt
        r.skip(8); // extra disk space
        slicesPerDisk = r.u32();
        r.skip(3); // uninstall log mode, dir exists warning, privileges
        if (version >= ver(5, 7, 0)) r.skip(1);
        r.skip(2); // language dialog and detection
        compression = r.u8();
        if (version < ver(5, 3, 9) && compression > BZIP2) throw new IOException("Unknown compression");
        if (version < ver(6, 3, 0)) r.skip(2); // architectures
        if (version >= ver(5, 2, 1) && version < ver(5, 3, 10)) r.skip(8);
        if (version >= ver(5, 3, 3)) r.skip(2);
        if (version >= ver(5, 5, 0)) r.skip(8);
        else if (version >= ver(5, 3, 6)) r.skip(4);
        r.skip(flagBytes(headerFlags()));
        if (slicesPerDisk == 0) throw new IOException("Bad installer header");
        headerBase = base.replace('/', '_').replace('\\', '_');
        return counts;
    }

    private static int count(Reader r) throws IOException {
        long n = r.u32();
        if (n > 1_000_000) throw new IOException("Bad installer header");
        return (int) n;
    }

    private int headerFlags() {
        int n = 1; // disable startup prompt
        if (version < ver(5, 3, 10)) ++n; // uninstallable
        ++n; // create app dir
        if (version < ver(5, 3, 3)) n += 2; // disable dir and program group pages
        n += 3; // allow no icons, always restart, always use personal group
        if (version < ver(6, 4, 0, 1)) n += 4; // window options
        n += 4; // dir doesn't exist warning, password, allow root dir, disable finished page
        if (version < ver(5, 6, 1)) ++n; // changes associations
        if (version < ver(5, 3, 8)) ++n; // create uninstall key
        ++n; // use previous app dir
        if (version < ver(6, 4, 0, 1)) ++n; // horizontal back color
        n += 3 + 6 + 2; // previous group, log app name, previous setup type; ready and components pages; ready page dir and group
        n += 1 + 2 + 1 + 1 + 1 + 1 + 1 + 2 + 1; // UNC paths, user info page, restart, tree lines, cancel, image stretch, append names, encryption
        if (version < ver(5, 6, 1)) ++n; // changes environment
        if (!unicode) ++n; // undisplayable languages
        n += 2; // setup logging, signed uninstaller
        if (version >= ver(5, 3, 8)) ++n;
        if (version >= ver(5, 3, 9)) ++n;
        if (version >= ver(5, 5, 0)) n += 3;
        if (version >= ver(5, 5, 7)) ++n;
        if (version >= ver(6, 0, 0)) n += 3;
        if (version >= ver(6, 3, 0)) ++n;
        return n;
    }

    /** Inno stores a set of flags in whole bytes and pads a three-byte set to four. */
    private static int flagBytes(int flags) {
        int bytes = (flags + 7) / 8;
        return bytes == 3 ? 4 : bytes;
    }

    private void language(Reader r) throws IOException {
        String name = r.string();
        r.skipString(); // language name
        if (version == ver(5, 5, 7, 1)) r.skipString();
        r.skipStrings(4 + 1 + 3); // fonts, data, license and info texts
        r.skip(4); // language id
        if (!unicode) r.skip(4); // code page
        r.skip(4 * 4); // font sizes
        if (version == ver(5, 5, 7, 1)) r.skip(4);
        r.skip(1); // right to left
        if (name.isEmpty() || name.length() > 64 || !name.matches("[\\w.\\- ]+")) throw new IOException("Bad installer language entry");
        languages.add(name);
    }

    private void file(Reader r, int dataCount) throws IOException {
        r.skipString(); // source
        String destination = r.string();
        r.skipStrings(2 + 6); // font name, assembly name, conditions
        r.skip(20);
        long location = r.u32();
        r.skip(4 + 8 + 2); // attributes, external size, permission
        r.skip(flagBytes(32));
        r.skip(1); // type
        // The uninstaller has no destination and external files no data
        if (destination.isEmpty() || location == 0xffffffffL) return;
        if (location >= dataCount) throw new IOException("Bad installer file entry");
        String prefix = "{app}\\";
        if (!destination.regionMatches(true, 0, prefix, 0, prefix.length())) return;
        List<String> path = new ArrayList<>();
        for (String part : destination.substring(prefix.length()).split("\\\\")) {
            if (!part.isEmpty()) path.add(part);
        }
        if (!path.isEmpty()) files.add(new Item(path, (int) location));
    }

    private Data dataEntry(Reader r) throws IOException {
        Data d = new Data();
        d.firstSlice = (int) r.u32();
        r.skip(4); // last slice
        d.chunkOffset = r.u32();
        d.fileOffset = r.u64();
        d.fileSize = r.u64();
        d.chunkSize = r.u64();
        d.checksum = r.bytes(version >= ver(6, 4, 0) ? 32 : version >= ver(5, 3, 9) ? 20 : 16);
        r.skip(8 + 8); // time stamp, file version
        int flags = 2 + 1 + 1 + 1 + 1 + 1 + 1 + 1; // version info, UTC, uninstaller, call filter, touch, encrypted, compressed, solid break
        if (version >= ver(5, 5, 7) && version < ver(6, 3, 0)) flags += 2;
        byte[] bits = r.bytes(flagBytes(flags));
        d.exeFilter = (bits[0] & 0x10) != 0;
        d.encrypted = (bits[0] & 0x40) != 0;
        d.compressed = (bits[0] & 0x80) != 0;
        if (version >= ver(6, 3, 0)) r.skip(1); // sign mode
        return d;
    }

    /** Extracts the installed files below {app} that the target accepts, checking each against its checksum. */
    void extract(Target target, Progress progress) throws IOException {
        // A later entry for the same file replaces an earlier one, as when the installer runs
        Map<String, Item> latest = new LinkedHashMap<>();
        for (Item f : files) latest.put(String.join("/", f.path).toLowerCase(java.util.Locale.ROOT), f);
        Map<Integer, List<java.io.File>> outputs = new LinkedHashMap<>();
        for (Item f : latest.values()) {
            java.io.File out = target.file(f.path);
            if (out == null) continue;
            List<java.io.File> list = outputs.get(f.data);
            if (list == null) outputs.put(f.data, list = new ArrayList<>());
            list.add(out);
        }
        Map<String, List<Integer>> chunks = new LinkedHashMap<>();
        long total = 0;
        for (int index : outputs.keySet()) {
            Data d = data.get(index);
            if (d.encrypted) throw new IOException("Password-protected installers are not supported");
            String key = d.firstSlice + ":" + d.chunkOffset;
            List<Integer> list = chunks.get(key);
            if (list == null) chunks.put(key, list = new ArrayList<>());
            list.add(index);
        }
        List<List<Integer>> jobs = new ArrayList<>(chunks.values());
        for (List<Integer> list : jobs) {
            list.sort(Comparator.comparingLong(i -> data.get(i).fileOffset));
            total += end(list);
        }
        // Chunks decode independently; the largest go first so no core is left with a big one at the end
        jobs.sort((a, b) -> Long.compare(end(b), end(a)));
        final long all = total;
        AtomicLong done = new AtomicLong();
        int threads = Math.max(1, Math.min(4, Runtime.getRuntime().availableProcessors()));
        ExecutorService pool = Executors.newFixedThreadPool(threads);
        try {
            List<Future<?>> results = new ArrayList<>();
            for (List<Integer> list : jobs) {
                results.add(pool.submit(() -> {
                    extractChunk(list, outputs, done, all, progress);
                    return null;
                }));
            }
            for (Future<?> result : results) result.get();
        } catch (ExecutionException e) {
            Throwable cause = e.getCause();
            if (cause instanceof IOException) throw (IOException) cause;
            if (cause instanceof RuntimeException) throw (RuntimeException) cause;
            throw new IOException(cause);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            throw new InterruptedIOException();
        } finally {
            pool.shutdownNow();
        }
    }

    /** Where the last wanted file of a chunk ends, in decompressed bytes. */
    private long end(List<Integer> chunk) {
        Data last = data.get(chunk.get(chunk.size() - 1));
        return last.fileOffset + last.fileSize;
    }

    private void extractChunk(List<Integer> list, Map<Integer, List<java.io.File>> outputs, AtomicLong done, long total, Progress progress) throws IOException {
        byte[] buffer = new byte[1024 * 1024];
        try (InputStream chunk = chunk(data.get(list.get(0)))) {
            long position = 0;
            for (int index : list) {
                Data d = data.get(index);
                if (d.fileOffset < position) throw new IOException("Overlapping files in installer chunk");
                skipFully(chunk, d.fileOffset - position);
                done.addAndGet(d.fileOffset - position);
                write(chunk, d, outputs.get(index), buffer, done, total, progress);
                position = d.fileOffset + d.fileSize;
            }
        }
    }

    private void write(InputStream in, Data d, List<java.io.File> targets, byte[] buffer, AtomicLong done, long total, Progress progress) throws IOException {
        MessageDigest digest = digest();
        if (d.exeFilter) {
            // Executables are stored with their call addresses made relative; they are small enough to undo this in memory
            if (d.fileSize > 256L * 1024 * 1024) throw new IOException("Installer file too large");
            byte[] bytes = readFully(in, (int) d.fileSize);
            unfilterCalls(bytes, version >= ver(5, 3, 9));
            digest.update(bytes);
            for (java.io.File target : targets) {
                try (OutputStream out = new FileOutputStream(target)) {
                    out.write(bytes);
                }
            }
            progress.update(done.addAndGet(d.fileSize), total);
        } else {
            OutputStream[] outs = new OutputStream[targets.size()];
            try {
                for (int i = 0; i < outs.length; ++i) outs[i] = new FileOutputStream(targets.get(i));
                for (long left = d.fileSize; left > 0; ) {
                    int n = in.read(buffer, 0, (int) Math.min(buffer.length, left));
                    if (n < 0) throw new EOFException("Installer data ends early");
                    digest.update(buffer, 0, n);
                    for (OutputStream out : outs) out.write(buffer, 0, n);
                    left -= n;
                    progress.update(done.addAndGet(n), total);
                }
            } finally {
                for (OutputStream out : outs) {
                    if (out != null) out.close();
                }
            }
        }
        if (!Arrays.equals(digest.digest(), d.checksum)) throw new IOException("Installer file is damaged: " + targets.get(0).getName());
    }

    private MessageDigest digest() throws IOException {
        try {
            return MessageDigest.getInstance(version >= ver(6, 4, 0) ? "SHA-256" : version >= ver(5, 3, 9) ? "SHA-1" : "MD5");
        } catch (NoSuchAlgorithmException e) {
            throw new IOException(e);
        }
    }

    /** Undoes the x86 call filter of Inno 5.2.0 and newer; 5.3.9 also flips the high byte of backward calls. */
    static void unfilterCalls(byte[] a, boolean flipHighByte) {
        for (int i = 0; i < a.length; ) {
            int b = a[i++] & 0xff;
            if (b != 0xe8 && b != 0xe9) continue;
            if (0x10000 - ((i - 1) % 0x10000) < 5) continue;
            if (i + 4 > a.length) break;
            int high = a[i + 3] & 0xff;
            if (high == 0x00 || high == 0xff) {
                int addr = (i + 4) & 0xffffff;
                int rel = ((a[i] & 0xff) | (a[i + 1] & 0xff) << 8 | (a[i + 2] & 0xff) << 16) - addr;
                a[i] = (byte) rel;
                a[i + 1] = (byte) (rel >> 8);
                a[i + 2] = (byte) (rel >> 16);
                if (flipHighByte && (rel & 0x800000) != 0) a[i + 3] = (byte) ~a[i + 3];
            }
            i += 4;
        }
    }

    private InputStream chunk(Data d) throws IOException {
        InputStream in = new Slices(d.firstSlice, d.chunkOffset);
        byte[] magic = readFully(in, 4);
        if (magic[0] != 'z' || magic[1] != 'l' || magic[2] != 'b' || magic[3] != 0x1a) {
            in.close();
            throw new IOException("Bad installer chunk");
        }
        InputStream raw = new Bounded(in, d.chunkSize);
        if (!d.compressed) return raw;
        switch (compression) {
            case STORED:
                return raw;
            case ZLIB:
                return new InflaterInputStream(raw);
            case LZMA1:
                return lzma1(raw);
            case LZMA2: {
                int p = raw.read();
                if (p < 0 || p > 40) throw new IOException("Bad installer chunk");
                int dict = p == 40 ? Integer.MAX_VALUE & ~15 : (2 | (p & 1)) << (p / 2 + 11);
                return new LZMA2InputStream(raw, dict);
            }
            default:
                throw new IOException("Installers compressed with BZip2 are not supported");
        }
    }

    private static InputStream lzma1(InputStream raw) throws IOException {
        byte[] props = readFully(raw, 5);
        int dict = (props[1] & 0xff) | (props[2] & 0xff) << 8 | (props[3] & 0xff) << 16 | (props[4] & 0xff) << 24;
        return new LZMAInputStream(raw, -1, props[0], dict);
    }

    /** Reads the installer data across its slice files, or from the installer itself when it holds the data. */
    private final class Slices extends InputStream {
        private int slice;
        private InputStream in;
        private long position, size;

        Slices(int slice, long offset) throws IOException {
            this.slice = slice;
            if (dataOffset != 0) {
                in = open(exe, dataOffset + offset);
                size = Long.MAX_VALUE;
            } else {
                openSlice(offset);
            }
            position = offset;
        }

        private String name(String base, int index) {
            if (slicesPerDisk == 1) return base + "-" + (index + 1) + ".bin";
            return base + "-" + (index / slicesPerDisk + 1) + (char) ('a' + index % slicesPerDisk) + ".bin";
        }

        private void openSlice(long offset) throws IOException {
            String name = name(sliceBase, slice);
            InputStream first = source.open(name, 0);
            if (first == null && !headerBase.isEmpty()) first = source.open(name = name(headerBase, slice), 0);
            if (first == null) throw new IOException("Missing installer file: " + name);
            try (InputStream head = first) {
                byte[] magic = readFully(head, 8);
                String id = new String(magic, StandardCharsets.ISO_8859_1);
                if (!id.equals("idska16\u001a") && !id.equals("idska32\u001a")) throw new IOException("Bad installer slice: " + name);
                size = new Reader(head).u32();
            }
            if (offset > size) throw new IOException("Bad installer slice: " + name);
            in = open(name, offset);
        }

        @Override
        public int read() throws IOException {
            byte[] one = new byte[1];
            return read(one, 0, 1) < 0 ? -1 : one[0] & 0xff;
        }

        @Override
        public int read(byte[] b, int off, int len) throws IOException {
            if (len == 0) return 0;
            if (position >= size) {
                if (dataOffset != 0) return -1;
                in.close();
                ++slice;
                openSlice(12);
                position = 12;
            }
            int n = in.read(b, off, (int) Math.min(len, size - position));
            if (n > 0) position += n;
            return n;
        }

        @Override
        public void close() throws IOException {
            in.close();
        }
    }

    /** A header block: CRC-checked 4096-byte pieces of LZMA data or plain bytes. */
    private static final class Block {
        final long length;
        private final InputStream raw;
        private final boolean compressed;
        private final long stored;

        Block(InputStream raw) throws IOException {
            this.raw = raw;
            Reader r = new Reader(raw);
            long expected = r.u32();
            byte[] head = r.bytes(5);
            CRC32 crc = new CRC32();
            crc.update(head);
            if (crc.getValue() != expected) throw new IOException("Bad installer header block");
            stored = (head[0] & 0xffL) | (head[1] & 0xffL) << 8 | (head[2] & 0xffL) << 16 | (head[3] & 0xffL) << 24;
            compressed = head[4] != 0;
            length = 4 + 5 + stored;
        }

        InputStream stream() throws IOException {
            InputStream pieces = new InputStream() {
                private final byte[] piece = new byte[4096];
                private int at, end;
                private long left = stored;

                @Override
                public int read() throws IOException {
                    byte[] one = new byte[1];
                    return read(one, 0, 1) < 0 ? -1 : one[0] & 0xff;
                }

                @Override
                public int read(byte[] b, int off, int len) throws IOException {
                    if (at == end) {
                        if (left <= 4) return -1;
                        Reader r = new Reader(raw);
                        long expected = r.u32();
                        end = (int) Math.min(4096, left - 4);
                        System.arraycopy(r.bytes(end), 0, piece, 0, end);
                        left -= 4 + end;
                        at = 0;
                        CRC32 crc = new CRC32();
                        crc.update(piece, 0, end);
                        if (crc.getValue() != expected) throw new IOException("Bad installer header block");
                    }
                    int n = Math.min(len, end - at);
                    System.arraycopy(piece, at, b, off, n);
                    at += n;
                    return n;
                }
            };
            return compressed ? lzma1(pieces) : pieces;
        }
    }

    private static final class Bounded extends InputStream {
        private final InputStream in;
        private long left;

        Bounded(InputStream in, long length) {
            this.in = in;
            left = length;
        }

        @Override
        public int read() throws IOException {
            if (left <= 0) return -1;
            int b = in.read();
            if (b >= 0) --left;
            return b;
        }

        @Override
        public int read(byte[] b, int off, int len) throws IOException {
            if (left <= 0) return -1;
            int n = in.read(b, off, (int) Math.min(len, left));
            if (n > 0) left -= n;
            return n;
        }

        @Override
        public void close() throws IOException {
            in.close();
        }
    }

    /** Little-endian values and length-prefixed strings. */
    private static final class Reader {
        private final InputStream in;
        private final boolean unicode;

        Reader(InputStream in) {
            this(in, false);
        }

        Reader(InputStream in, boolean unicode) {
            this.in = in;
            this.unicode = unicode;
        }

        int u8() throws IOException {
            int b = in.read();
            if (b < 0) throw new EOFException("Installer header ends early");
            return b;
        }

        long u32() throws IOException {
            byte[] b = bytes(4);
            return (b[0] & 0xffL) | (b[1] & 0xffL) << 8 | (b[2] & 0xffL) << 16 | (b[3] & 0xffL) << 24;
        }

        long u64() throws IOException {
            return u32() | u32() << 32;
        }

        byte[] bytes(int n) throws IOException {
            return readFully(in, n);
        }

        void skip(long n) throws IOException {
            skipFully(in, n);
        }

        String string() throws IOException {
            long n = u32();
            if (n > 16 * 1024 * 1024) throw new IOException("Bad installer header");
            byte[] b = bytes((int) n);
            return new String(b, unicode ? StandardCharsets.UTF_16LE : Charset.forName("windows-1252"));
        }

        void skipString() throws IOException {
            long n = u32();
            if (n > 256 * 1024 * 1024) throw new IOException("Bad installer header");
            skip(n);
        }

        void skipStrings(int count) throws IOException {
            for (int i = 0; i < count; ++i) skipString();
        }
    }

    private static boolean regionMatches(byte[] a, int at, byte[] b) {
        for (int i = 0; i < b.length; ++i) {
            if (a[at + i] != b[i]) return false;
        }
        return true;
    }

    /** Fills b from position n on as far as the stream allows; returns the new fill level. */
    private static int readSome(InputStream in, byte[] b, int n) throws IOException {
        for (int r; n < b.length && (r = in.read(b, n, b.length - n)) > 0; ) n += r;
        return n;
    }

    private static byte[] readFully(InputStream in, int n) throws IOException {
        byte[] b = new byte[n];
        if (readSome(in, b, 0) != n) throw new EOFException("Installer file ends early");
        return b;
    }

    private static void skipFully(InputStream in, long n) throws IOException {
        byte[] scratch = null;
        while (n > 0) {
            long skipped = in.skip(n);
            if (skipped > 0) {
                n -= skipped;
                continue;
            }
            if (scratch == null) scratch = new byte[64 * 1024];
            int r = in.read(scratch, 0, (int) Math.min(scratch.length, n));
            if (r < 0) throw new EOFException("Installer file ends early");
            n -= r;
        }
    }
}
