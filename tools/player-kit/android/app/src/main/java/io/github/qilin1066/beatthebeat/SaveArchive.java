package io.github.qilin1066.beatthebeat;

import java.io.EOFException;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.stream.Stream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipException;
import java.util.zip.ZipOutputStream;

// The launcher's saves zip (Export saves, Import saves): the app's qilin/ folder (the game's flash,
// the save history and the settings) as qilin/... entries. Plain Java, no Android classes:
// tools/tests/android/SaveArchiveTest.java runs it on a desktop JVM.
final class SaveArchive {
    private SaveArchive() {}

    static final String PREFIX = "qilin/";
    static final String REPLACED = "qilin.before-restore";  // beside qilin/: the files the last restore replaced

    // What an export leaves out: logs, the pipeline cache (rebuilt by itself) bug-report captures and
    // screenshots.
    static boolean kept(String name, boolean folder) {
        if (folder) return !name.equals("captures") && !name.equals("screenshots");
        return !name.endsWith(".log") && !name.startsWith("pipelines.");
    }

    static void write(File folder, OutputStream out) throws IOException {
        try (ZipOutputStream zip = new ZipOutputStream(out)) {
            add(folder, PREFIX, zip, new byte[65536]);
        }
    }
    private static void add(File folder, String prefix, ZipOutputStream out, byte[] buffer) throws IOException {
        File[] entries = folder.listFiles();
        if (entries == null) return;
        java.util.Arrays.sort(entries);
        for (File entry : entries) {
            String name = entry.getName();
            if (entry.isDirectory()) {
                if (kept(name, true)) add(entry, prefix + name + "/", out, buffer);
                continue;
            }
            if (!entry.isFile() || !kept(name, false)) continue;
            out.putNextEntry(new ZipEntry(prefix + name));
            try (InputStream in = new FileInputStream(entry)) {
                for (int n; (n = in.read(buffer)) != -1;) out.write(buffer, 0, n);
            }
            out.closeEntry();
        }
    }

    // Where an entry goes under `root` (the folder holding qilin/), or null for a name an export
    // never writes: outside qilin/, a path that climbs out (..), an absolute one, empty parts.
    static Path target(Path root, String name) {
        if (!name.startsWith(PREFIX) || name.contains("\\") || name.indexOf('\0') >= 0) return null;
        for (String part : name.split("/", -1))
            if (part.isEmpty() || part.equals(".") || part.equals("..")) return null;
        Path base = root.toAbsolutePath().normalize(), out = base.resolve(name).normalize();
        return out.startsWith(base.resolve("qilin")) && !out.equals(base.resolve("qilin")) ? out : null;
    }
    // A file an export leaves out (a log, the cache, a capture): not restored if a zip has one.
    static boolean leftOut(String name) {
        String[] parts = name.split("/");
        for (int i = 0; i < parts.length; ++i)
            if (!kept(parts[i], i < parts.length - 1)) return true;
        return false;
    }

    // An exported zip read back into `root`: every entry unpacked into a staging folder first, so a
    // damaged or foreign file changes nothing; then each file moved over the one it replaces, which is
    // kept in qilin.before-restore/ (of the last restore only) and put back should a move fail.
    // Files the zip doesn't hold are left as they are. Returns how many files were restored.
    static int restore(InputStream in, Path root) throws IOException {
        Path staging = root.resolve("qilin.restoring");
        clear(staging);
        java.util.Set<Path> files = new java.util.LinkedHashSet<>();  // (a name twice: the last one)
        try {
            try (WholeZip zip = new WholeZip(in)) {
                byte[] buffer = new byte[65536];
                for (ZipEntry entry = zip.getNextEntry(); entry != null; entry = zip.getNextEntry()) {
                    if (entry.isDirectory()) continue;
                    Path out = target(root, entry.getName());
                    if (out == null) throw new IOException("This isn't a saves file exported by this app.");
                    if (leftOut(entry.getName())) continue;
                    Path relative = root.toAbsolutePath().normalize().relativize(out);
                    Path staged = staging.resolve(relative);
                    Files.createDirectories(staged.getParent());
                    try (OutputStream file = Files.newOutputStream(staged)) {
                        for (int n; (n = zip.read(buffer)) != -1;) file.write(buffer, 0, n);
                    }
                    files.add(relative);
                }
                zip.check();
            } catch (EOFException | IllegalArgumentException | ZipException e) {  // (the second: a name in no encoding it knows)
                throw new IOException("The saves file can't be read: it is damaged, or wasn't copied whole.", e);
            }
            if (files.isEmpty()) throw new IOException("This saves file holds no saves.");
            for (Path relative : files)
                if (Files.isDirectory(root.resolve(relative))) throw new IOException("A folder stands where the file " + relative + " goes.");
            Path before = root.resolve(REPLACED);
            clear(before);
            for (Path relative : files) {
                Path old = root.resolve(relative);
                if (!Files.isRegularFile(old)) continue;
                Files.createDirectories(before.resolve(relative).getParent());
                Files.copy(old, before.resolve(relative));
            }
            java.util.List<Path> moved = new java.util.ArrayList<>();
            try {
                for (Path relative : files) {
                    Path destination = root.resolve(relative);
                    Files.createDirectories(destination.getParent());
                    moved.add(relative);
                    Files.move(staging.resolve(relative), destination, StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE);
                }
            } catch (IOException e) {
                for (Path relative : moved) {
                    Path old = before.resolve(relative);
                    try {  // (one that can't be put back doesn't keep the others from it; its copy stays)
                        if (Files.exists(old)) Files.copy(old, root.resolve(relative), StandardCopyOption.REPLACE_EXISTING);
                        else Files.deleteIfExists(root.resolve(relative));
                    } catch (IOException again) {
                        e.addSuppressed(again);
                    }
                }
                throw e;
            }
            return files.size();
        } finally {
            clear(staging);
        }
    }

    private static void clear(Path folder) throws IOException {
        if (!Files.exists(folder)) return;
        try (Stream<Path> all = Files.walk(folder)) {
            for (Path p : (Iterable<Path>) all.sorted(java.util.Comparator.reverseOrder())::iterator) Files.delete(p);
        }
    }
}
