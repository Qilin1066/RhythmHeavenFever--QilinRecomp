package io.github.qilin1066.beatthebeat;

import android.app.ActivityManager;
import android.content.Context;
import android.os.SystemClock;
import android.util.Log;
import java.io.BufferedInputStream;
import java.io.File;
import java.io.IOException;
import java.nio.channels.FileChannel;
import java.nio.channels.FileLock;
import java.nio.channels.OverlappingFileLockException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.FileVisitResult;
import java.nio.file.LinkOption;
import java.nio.file.NoSuchFileException;
import java.nio.file.SimpleFileVisitor;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.nio.file.StandardOpenOption;
import java.nio.file.attribute.BasicFileAttributes;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;
import java.util.UUID;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.function.Consumer;
import java.util.stream.Collectors;
import java.util.stream.Stream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

final class DeviceBuild {
    // The CPU the app's libraries were installed for: ARM64 on a phone, x86_64 in CI's emulator
    // (the self-test APK). Everything the build compiles and links is for that CPU.
    private static final boolean X86_64 = System.getProperty("os.arch", "").contains("x86_64");
    private static final String TRIPLE = X86_64 ? "x86_64-linux-android" : "aarch64-linux-android";
    private static final String PLATFORM = TRIPLE + "33";

    private DeviceBuild() {}

    static File tool(Context context, String name) {
        return new File(context.getApplicationInfo().nativeLibraryDir, "lib" + name + ".so");
    }

    static boolean installed(Context context) { return context.getPackageName().endsWith(".device"); }

    // The game's process (GameActivity's, ":game") still writes its last save as its screen closes: waited for, and ended
    // if it lingers. False if it would not end.
    static boolean endGameProcess(Context context) throws InterruptedException {
        ActivityManager manager = context.getSystemService(ActivityManager.class);
        String name = context.getPackageName() + ":game";
        long deadline = SystemClock.uptimeMillis() + 5000;
        boolean ended = false;
        for (;;) {
            int pid = 0;
            List<ActivityManager.RunningAppProcessInfo> processes = manager.getRunningAppProcesses();
            if (processes != null)
                for (ActivityManager.RunningAppProcessInfo process : processes)
                    if (name.equals(process.processName)) pid = process.pid;
            if (pid == 0) return true;
            if (SystemClock.uptimeMillis() >= deadline) {
                if (ended) return false;
                android.os.Process.killProcess(pid);
                ended = true;
                deadline = SystemClock.uptimeMillis() + 3000;
            }
            Thread.sleep(50);
        }
    }

    static File log(Context context) { return new File(context.getFilesDir(), "device-build.log"); }

    private static Path work(Context context) {
        return context.getDir("recompile", Context.MODE_PRIVATE).toPath();
    }

    static File library(Context context) { return work(context).resolve("libmain.so").toFile(); }

    private static String kitId(Context context) {
        File apk = new File(context.getApplicationInfo().sourceDir);
        return apk.getPath() + ":" + apk.length() + ":" + apk.lastModified();
    }

    // What a finished build was made from: this APK and the disc's main.dol, by its contents. Each
    // import copies into a new folder, so the copy's own name, size and time changed with every
    // import and choosing the same disc again rebuilt the game for many minutes.
    private static String inputId(Context context) throws IOException {
        return kitId(context) + ":" + mainDolHash(DeviceRecipe.identityFile(context));
    }

    private static String hex(byte[] bytes) {
        StringBuilder text = new StringBuilder(bytes.length * 2);
        for (byte b : bytes) text.append(Character.forDigit((b >> 4) & 15, 16)).append(Character.forDigit(b & 15, 16));
        return text.toString();
    }

    private static String hashedKey = "", hashedValue = "";  // main.dol's last hash, by path, size and time

    private static synchronized String mainDolHash(File dol) throws IOException {
        String key = dol.getPath() + ":" + dol.length() + ":" + dol.lastModified();
        if (key.equals(hashedKey)) return hashedValue;
        java.security.MessageDigest sha;
        try {
            sha = java.security.MessageDigest.getInstance("SHA-256");
        } catch (java.security.NoSuchAlgorithmException e) {
            throw new IOException("SHA-256 isn't available", e);
        }
        try (java.io.InputStream in = new BufferedInputStream(new java.io.FileInputStream(dol))) {
            byte[] buffer = new byte[65536];
            for (int n; (n = in.read(buffer)) > 0;) sha.update(buffer, 0, n);
        }
        hashedKey = key;
        hashedValue = hex(sha.digest());
        return hashedValue;
    }

    private static String readText(Path file) throws IOException {
        return new String(Files.readAllBytes(file), StandardCharsets.UTF_8);
    }

    private static void writeText(Path file, String contents) throws IOException {
        Files.write(file, contents.getBytes(StandardCharsets.UTF_8));
    }

    // Written through to the storage before it is renamed into place: a power cut after the rename
    // could otherwise leave the new name with no contents.
    private static void writeTextDurably(Path file, String contents) throws IOException {
        try (FileChannel channel = FileChannel.open(file, StandardOpenOption.CREATE, StandardOpenOption.WRITE,
                StandardOpenOption.TRUNCATE_EXISTING)) {
            java.nio.ByteBuffer bytes = java.nio.ByteBuffer.wrap(contents.getBytes(StandardCharsets.UTF_8));
            while (bytes.hasRemaining()) channel.write(bytes);
            channel.force(true);
        }
    }

    // On the storage itself, not only in memory: a phone whose battery ends then still has it.
    private static void toStorage(Path file) throws IOException {
        try (FileChannel written = FileChannel.open(file, StandardOpenOption.WRITE)) {
            written.force(true);
        }
    }

    // Everything in a copy of the disc.
    private static void allToStorage(Path root) throws IOException {
        List<Path> files;
        try (Stream<Path> all = Files.walk(root)) {
            files = all.filter(Files::isRegularFile).collect(Collectors.toList());
        }
        for (Path file : files) toStorage(file);
    }

    // What `complete` says: what the library was made from, and its size. One cut short (the battery ended just after
    // the build) counted as built: the game ended as it started, and nothing in the app built it again.
    private static String receipt(String input, File library) { return input + ":" + library.length(); }

    static final String COPY = "copy", BUILD = "build";

    // What is under way (COPY, BUILD), null once it is over. Found again at the app's next start, the app was ended in it.
    static void underWay(Context context, String what) {
        Path marker = work(context).resolve("under-way");
        try {
            if (what == null) Files.deleteIfExists(marker);
            else writeTextDurably(marker, what);
        } catch (IOException e) {
            Log.w("QilinBuild", "Cannot note what is under way", e);  // (the work itself goes on)
        }
    }

    // What the app was ended in the middle of, said once: null for nothing.
    static String cutOff(Context context) {
        Path marker = work(context).resolve("under-way");
        try {
            if (Files.notExists(marker)) return null;
            String what = readText(marker);
            Files.delete(marker);
            return what.equals(COPY) || what.equals(BUILD) && !ready(context) ? what : null;
        } catch (IOException e) {
            Log.w("QilinBuild", "Cannot read what was under way", e);
            return null;
        }
    }

    static boolean ready(Context context) {
        if (!installed(context)) return true;
        try {
            File built = library(context);
            return DeviceRecipe.identityFile(context).exists() && built.isFile() && built.length() > 0 &&
                   readText(work(context).resolve("complete")).equals(receipt(inputId(context), built));
        } catch (IOException e) {
            return false;
        }
    }

    private static boolean kitComplete(Path kit) {
        return presentFile(kit.resolve("runtime.a")) && presentFile(kit.resolve("builtins.a")) &&
               presentFile(kit.resolve("sysroot/usr/lib").resolve(TRIPLE).resolve("33/crtbegin_so.o")) &&
               Files.isDirectory(kit.resolve("sysroot/usr/include/c++/v1")) &&
               Files.isDirectory(kit.resolve("clang/include")) && Files.isDirectory(kit.resolve("include"));
    }

    private static boolean presentFile(Path path) {
        File file = path.toFile();
        return file.isFile() && file.length() > 0;
    }

    private static void unpack(Context context, Path kit) throws IOException {
        Path marker = kit.resolve("apk-version");
        String version = kitId(context);
        if (presentFile(marker) && readText(marker).equals(version) && kitComplete(kit)) return;
        // An interrupted extraction or an APK update can leave files the new kit no longer supplies.
        clearTree(kit);
        try (ZipInputStream zip = new ZipInputStream(new BufferedInputStream(
                context.getAssets().open("device-kit.zip")))) {
            for (ZipEntry entry = zip.getNextEntry(); entry != null; entry = zip.getNextEntry()) {
                Path output = kit.resolve(entry.getName()).normalize();
                if (!output.startsWith(kit) || output.equals(marker) || output.equals(kit))
                    throw new IOException("Invalid path in the compiler kit");
                if (entry.isDirectory()) Files.createDirectories(output);
                else {
                    Files.createDirectories(output.getParent());
                    Files.copy(zip, output, StandardCopyOption.REPLACE_EXISTING);
                }
            }
        }
        if (!kitComplete(kit)) throw new IOException("The compiler kit is incomplete. Reinstall the app.");
        ObjectKeys.writeId(tool(context, "qilin_clang").toPath(), kit);
        writeText(marker, version);
    }

    static void run(Context context, Path directory, String stage, List<String> args)
            throws IOException, InterruptedException {
        int code = start(context, directory, stage, args, log(context));
        if (code == ENDED) throw new KilledException(stage);
        if (code != 0) throw new IOException(stage + " failed (" + code + "). See the build log.");
    }

    private static final int ENDED = 128 + 9;  // SIGKILL: Android ends programs so when memory runs out

    static final class KilledException extends IOException {
        private static final long serialVersionUID = 1L;
        KilledException(String stage) {
            super(stage + " was stopped by Android: memory ran out. Close your other apps, then try again. A build goes on where it was.");
        }
    }

    interface Before { void run() throws IOException; }

    private static final int PAUSE = Integer.getInteger("qilin.pause", 5000);  // (shorter in tools/tests/android_build_test.py)

    // The same for a step a build can't do without: one Android ended is started again a little later, twice at most.
    // `before` clears what the one before had begun to write.
    static void runAgain(Context context, Path directory, String stage, List<String> args, Before before)
            throws IOException, InterruptedException {
        for (int left = 2;; --left) {
            before.run();
            try {
                run(context, directory, stage, args);
                return;
            } catch (KilledException e) {
                if (left == 0) throw e;
                appendLog(context, stage + ": ended by Android; again\n");
                Thread.sleep(PAUSE);
            }
        }
    }

    // An empty folder for a program to write to.
    static void emptyFolder(Path folder) throws IOException {
        clearTree(folder);
        Files.createDirectories(folder);
    }

    private static synchronized void appendLog(Context context, String text) throws IOException {
        Files.write(log(context).toPath(), text.getBytes(StandardCharsets.UTF_8),
            StandardOpenOption.CREATE, StandardOpenOption.APPEND);
    }

    // A program's exit code, its messages appended to `programLog`: compilers running at once each have
    // a log of their own, copied into the build log whole when they end, so their lines don't mix there.
    private static int start(Context context, Path directory, String stage, List<String> args, File programLog)
            throws IOException, InterruptedException {
        // The self-test APK runs each program under its tracer (selftest-trace.c): a call the system
        // call filter refuses is named in the log.
        File tracer = tool(context, "qilin_trace");
        if (BuildConfig.DEBUG && tracer.exists()) {
            List<String> traced = new ArrayList<>(args);
            traced.add(0, tracer.getPath());
            args = traced;
        }
        ProcessBuilder process = new ProcessBuilder(args);
        process.directory(directory.toFile());
        process.environment().put("TMPDIR", directory.toString());
        // An app has no home folder; zig's compiler wants one, and its caches, somewhere it can write.
        String home = context.getFilesDir().getPath();
        process.environment().put("HOME", home);
        process.environment().put("ZIG_GLOBAL_CACHE_DIR", home + "/zig-cache");
        process.environment().put("ZIG_LOCAL_CACHE_DIR", home + "/zig-cache");
        process.redirectErrorStream(true);
        process.redirectOutput(ProcessBuilder.Redirect.appendTo(programLog));
        if (programLog.equals(log(context))) appendLog(context, "\n" + stage + "\n");
        Process child;
        try {
            child = process.start();
        } catch (IOException e) {
            throw new IOException(stage + " could not start: " + e.getMessage(), e);
        }
        try {
            return child.waitFor();
        } catch (InterruptedException e) {
            child.destroyForcibly();
            // Keep the job directory and lock until the native process has actually stopped.
            for (;;) {
                try {
                    child.waitFor();
                    break;
                } catch (InterruptedException repeated) {
                    e.addSuppressed(repeated);
                }
            }
            Thread.currentThread().interrupt();
            throw e;
        }
    }

    static void checkDisc(Context context, File disc) throws IOException, InterruptedException {
        DeviceRecipe.checkDisc(context, work(context), disc);
    }

    // A disc image (.rvz, .wia) unpacked into `folder`, which must not exist, as Dolphin extracts a disc.
    static void extractDisc(Context context, File image, File folder) throws IOException, InterruptedException {
        Path said = work(context).resolve("extract.log");
        Files.deleteIfExists(said);
        Path partial = folder.toPath().resolveSibling("." + folder.getName() + ".partial");
        int code;
        try {
            code = start(context, work(context), "Disc image", List.of(tool(context, "qilin_lift").getPath(),
                "extract", image.getPath(), "--out", folder.getPath()), said.toFile());
        } catch (InterruptedException stopped) {
            // Ended partway (Stop): the hidden folder it was writing to is gigabytes.
            clearTree(partial);
            throw stopped;
        }
        String message = Files.exists(said) ? readText(said).trim() : "";
        appendLog(context, "\nDisc image\n" + message + "\n");
        Files.deleteIfExists(said);
        if (code != 0) clearTree(partial);
        if (code == ENDED) throw new KilledException("Unpacking the disc image");
        if (code != 0) throw new IOException(message.isEmpty() ? "The disc image can't be read (" + code + ")." : message);
    }

    interface LockedOperation {
        void run() throws IOException, InterruptedException;
    }

    private static void withBuildLock(Path root, LockedOperation operation) throws IOException, InterruptedException {
        try (FileChannel channel = FileChannel.open(root.resolve("build.lock"),
                StandardOpenOption.CREATE, StandardOpenOption.WRITE);
             FileLock lock = channel.tryLock()) {
            if (lock == null) throw new IOException("A build or game import is already running.");
            operation.run();
        } catch (OverlappingFileLockException e) {
            throw new IOException("A build or game import is already running.", e);
        }
    }

    private static String imageSelection(Context context) throws IOException {
        try {
            String selection = readText(work(context).resolve("image-selection"));
            if (!selection.matches("[01]:[0-9a-f-]{36}")) throw new IOException("Invalid imported game selection.");
            return selection;
        } catch (NoSuchFileException e) {
            return "";  // An image installed before imports used two destinations.
        }
    }

    private static Path imagePath(File original, String selection) {
        Path primary = original.toPath();
        return selection.startsWith("1:") ? primary.resolveSibling(".qilin-alternate").resolve(primary.getFileName()) : primary;
    }

    static File importedImage(Context context, File original) {
        try {
            return imagePath(original, imageSelection(context)).toFile();
        } catch (IOException e) {
            Log.w("QilinImport", "Cannot read the imported game selection", e);
            return work(context).resolve("unavailable-image").toFile();
        }
    }

    interface ImportCopy {
        void copy(File temporary) throws IOException, InterruptedException;
    }

    static void importImage(Context context, File original, String stagingName, ImportCopy copy)
            throws IOException, InterruptedException {
        Path root = work(context);
        withBuildLock(root, () -> {
            String selection;
            try {
                selection = imageSelection(context);
            } catch (IOException damaged) {
                // A damaged record of which copy is in use (cut short by a power loss) blocked every
                // import, for good: the new copy goes in the second place, the first one is cleared.
                Log.w("QilinImport", "The imported game selection is damaged: importing afresh", damaged);
                selection = "";
            }
            Path active = imagePath(original, selection);
            String nextSelection = (selection.startsWith("1:") ? "0:" : "1:") + UUID.randomUUID();
            Path next = imagePath(original, nextSelection);
            Path staged = next.resolveSibling(stagingName);
            Path receipt = root.resolve("image-selection.pending");
            Files.createDirectories(next.getParent());
            clearTree(staged);
            clearTree(next);

            boolean copied = false;
            try {
                copy.copy(staged.toFile());
                if (!Files.isDirectory(staged) && !presentFile(staged))
                    throw new IOException("The game copy is empty or missing.");
                allToStorage(staged);  // before the copy in use now is removed
                Files.move(staged, next, StandardCopyOption.ATOMIC_MOVE);
                copied = true;
                writeTextDurably(receipt, nextSelection);
                Files.move(receipt, root.resolve("image-selection"), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
            } catch (IOException | InterruptedException | RuntimeException error) {
                discardFailedImport(staged, error);
                discardFailedImport(receipt, error);
                if (copied) discardFailedImport(next, error);
                throw error;
            }
            try {
                clearTree(active);
            } catch (IOException e) {
                Log.w("QilinImport", "Cannot remove the previous game copy", e);
            }
        });
    }

    private static void discardFailedImport(Path file, Exception failure) {
        try {
            clearTree(file);
        } catch (IOException error) {
            failure.addSuppressed(error);
        }
    }

    // A disc copy the app was closed in the middle of (swiped away, the phone restarted): its partial copy,
    // gigabytes, stayed until the next import. Cleared at the app's start, when no import holds the lock.
    // `stagingName` is the copy's name, and starts the names of what lies beside it while a disc image is
    // unpacked (the image, and the recompiler's own hidden folder).
    static void clearInterruptedImport(Context context, File original, String stagingName) {
        try {
            withBuildLock(work(context), () -> {
                for (Path folder : new Path[] { original.toPath().getParent(), imagePath(original, "1:").getParent() }) {
                    File[] entries = folder.toFile().listFiles((parent, name) ->
                        name.startsWith(stagingName) || name.startsWith("." + stagingName));
                    if (entries != null) for (File entry : entries) clearTree(entry.toPath());
                }
            });
        } catch (IOException | InterruptedException | RuntimeException e) {
            Log.w("QilinImport", "An interrupted import's copy wasn't cleared now", e);
        }
    }

    // The disc's copy and what was built from it; the saves are elsewhere and stay. The disc goes under the name of a
    // copy that was cut off first: ended here, the rest is cleared at the next start.
    static void removeGame(Context context, File original, String stagingName) throws IOException, InterruptedException {
        Path root = work(context);
        withBuildLock(root, () -> {
            for (String file : new String[] { "complete", "libmain.so", "objects", "job" }) clearTree(root.resolve(file));
            for (String place : new String[] { "0:", "1:" }) {
                Path disc = imagePath(original, place), going = disc.resolveSibling(stagingName);
                clearTree(going);
                if (Files.exists(disc)) Files.move(disc, going, StandardCopyOption.ATOMIC_MOVE);
                clearTree(going);
            }
            clearTree(root.resolve("image-selection"));
        });
    }

    static void build(Context context, Consumer<String> progress) throws IOException, InterruptedException {
        Path root = work(context);
        withBuildLock(root, () -> {
            if (!ready(context)) buildLocked(context, root, progress);
        });
    }

    private static void clearTree(Path root) throws IOException {
        if (Files.notExists(root, LinkOption.NOFOLLOW_LINKS)) return;
        Files.walkFileTree(root, new SimpleFileVisitor<Path>() {
            @Override public FileVisitResult visitFile(Path file, BasicFileAttributes attributes) throws IOException {
                Files.delete(file);
                return FileVisitResult.CONTINUE;
            }

            @Override public FileVisitResult postVisitDirectory(Path directory, IOException error) throws IOException {
                if (error != null) throw error;
                Files.delete(directory);
                return FileVisitResult.CONTINUE;
            }
        });
    }

    private static final class BuildJob implements AutoCloseable {
        private final Path stage;

        BuildJob(Path stage) throws IOException {
            clearTree(stage);
            this.stage = Files.createDirectory(stage);
        }

        @Override public void close() throws IOException {
            clearTree(stage);
        }
    }

    // At most this many compilers at once: a phone's small cores and its heat gain little past that.
    private static final int MAX_JOBS = 6;
    // The compiled files (hundreds of MB) stay for the next update only on a phone with this much free after the build.
    private static final long KEEP_FREE_SPACE = 2L << 30;

    // The memory the compilers may take: what Android says is free, past its low-memory line, where it starts
    // ending apps. Memory short already (the system says so), one at a time.
    private static CompileRoom compileRoom(Context context) {
        ActivityManager manager = context.getSystemService(ActivityManager.class);
        if (manager == null) return new CompileRoom(0);
        ActivityManager.MemoryInfo memory = new ActivityManager.MemoryInfo();
        manager.getMemoryInfo(memory);
        return new CompileRoom(memory.lowMemory ? 0 : memory.availMem - memory.threshold);
    }

    // A program that ended by a signal (128 + its number, as Process reports it): the low-memory killer
    // ending a compiler, most likely, with too many running at once.
    private static boolean killed(int code) { return code > 128 && code < 160; }

    private static final class CompileFailure {
        final Path source;
        final int code;
        CompileFailure(Path source, int code) { this.source = source; this.code = code; }
    }

    // One file compiled into the stage folder. Null when done, else what failed.
    private static CompileFailure compileOne(Context context, Path stage, Path generated, List<String> base, Path source, Path object)
            throws IOException, InterruptedException {
        Path programLog = object.resolveSibling(object.getFileName() + ".log");
        List<String> compile = new ArrayList<>(base);
        compile.addAll(List.of("-c", source.toString(), "-o", object.toString()));
        Files.deleteIfExists(object);
        Files.deleteIfExists(programLog);
        int code = start(context, stage, "Native compilation", compile, programLog.toFile());
        String messages = Files.exists(programLog) ? readText(programLog) : "";
        appendLog(context, "\nNative compilation of " + generated.relativize(source) + (code == 0 ? "" : " failed (" + code + ")") +
                           "\n" + messages);
        Files.deleteIfExists(programLog);
        if (code == 0 && presentFile(object)) return null;
        Files.deleteIfExists(object);
        return new CompileFailure(source, code != 0 ? code : -1);
    }

    // Every source compiled, several at once (CompileRoom), the largest first, so that none is left running alone
    // at the end; the objects in the sources' order. Those an earlier build kept are taken as they are: each is
    // known by all it was made from (ObjectKeys), so a build that was stopped goes on where it was, and an app
    // update compiles only what it changed. A compiler killed for memory with others running has its file compiled
    // again after them, alone; any other failure names its file. (The self-test keeps nothing: cache is null.)
    private static List<String> compileAll(Context context, Path stage, Path kit, Path generated, List<Path> sources,
                                           List<String> base, ObjectCache cache, Consumer<String> progress)
            throws IOException, InterruptedException {
        String[] objects = new String[sources.size()], keys = new String[sources.size()];
        List<Integer> order = new ArrayList<>();
        ObjectKeys known = cache == null ? null : new ObjectKeys(base.subList(2, base.size()), kit, generated);
        for (int i = 0; i < sources.size(); ++i) {
            if (Thread.interrupted()) throw new InterruptedException("Cancelled");
            objects[i] = stage.resolve("chunk-" + i + ".o").toString();
            if (known != null) {
                keys[i] = known.key(sources.get(i));
                Path kept = cache.find(keys[i]);
                if (kept != null) {
                    objects[i] = kept.toString();
                    continue;
                }
            }
            order.add(i);
        }
        if (cache != null) cache.trim();
        final int kept = sources.size() - order.size();
        order.sort(Comparator.comparingLong((Integer i) -> -sources.get(i).toFile().length()));
        final CompileRoom room = compileRoom(context);
        final int jobs = order.isEmpty() ? 1 : room.atOnce(sources.get(order.get(order.size() / 2)).toFile().length(),
            Math.min(MAX_JOBS, Math.min(Runtime.getRuntime().availableProcessors(), order.size())));
        appendLog(context, "\nCompiling " + order.size() + " files, " + jobs + " at a time (" + kept + " kept from an earlier build)\n");
        AtomicInteger finished = new AtomicInteger(kept);
        String atOnce = jobs > 1 ? " (" + jobs + " at a time)" : "";
        progress.accept("Compiling " + kept + " of " + sources.size() + " files" + atOnce + "…");
        List<CompileFailure> failures = Collections.synchronizedList(new ArrayList<>());
        List<Integer> retry = Collections.synchronizedList(new ArrayList<>());
        ExecutorService pool = Executors.newFixedThreadPool(jobs);
        try {
            List<Future<?>> tasks = new ArrayList<>();
            for (int index : order) {
                tasks.add(pool.submit(() -> {
                    if (!failures.isEmpty()) return null;  // another file failed for good: stop early
                    Path source = sources.get(index), object = new File(objects[index]).toPath();
                    int taken = room.enter(source.toFile().length());
                    boolean killed = false;
                    try {
                        CompileFailure failure = compileOne(context, stage, generated, base, source, object);
                        killed = failure != null && killed(failure.code) && jobs > 1;
                        if (killed) retry.add(index);
                        else if (failure != null) failures.add(failure);
                        else {
                            if (cache != null) objects[index] = cache.keep(keys[index], object).toString();
                            progress.accept("Compiling " + finished.incrementAndGet() + " of " + sources.size() + " files" + atOnce + "…");
                        }
                    } finally {
                        room.leave(taken, killed);
                    }
                    return null;
                }));
            }
            for (Future<?> task : tasks) {
                try {
                    task.get();
                } catch (ExecutionException e) {
                    Throwable cause = e.getCause();
                    if (cause instanceof IOException) throw (IOException) cause;
                    if (cause instanceof InterruptedException) throw (InterruptedException) cause;
                    throw new IOException("Native compilation failed: " + cause, cause);
                }
            }
        } finally {
            // Cancelled or failed: the other compilers are stopped (start() ends each one it waits on).
            pool.shutdownNow();
            while (!pool.awaitTermination(1, java.util.concurrent.TimeUnit.SECONDS)) pool.shutdownNow();
        }
        if (failures.isEmpty() && !retry.isEmpty()) {
            Collections.sort(retry);
            appendLog(context, "\n" + retry.size() + " compilers were stopped for memory: compiling them one at a time\n");
            for (int index : retry) {
                progress.accept("Compiling " + (finished.get() + 1) + " of " + sources.size() + " files (low on memory, one at a time)…");
                Path object = new File(objects[index]).toPath();
                CompileFailure failure = compileOne(context, stage, generated, base, sources.get(index), object);
                if (failure != null) {
                    failures.add(failure);
                    break;
                }
                if (cache != null) objects[index] = cache.keep(keys[index], object).toString();
                finished.incrementAndGet();
            }
        }
        if (!failures.isEmpty()) {
            CompileFailure failure = failures.get(0);
            throw new IOException("Native compilation of " + generated.relativize(failure.source) + " failed (" + failure.code +
                                  (killed(failure.code) ? ": stopped by the system, most likely out of memory; close other apps and build again" : "") +
                                  "). See the build log.");
        }
        return List.of(objects);
    }

    // The generated code compiled (each object kept in the cache as it is made) and linked with the
    // runtime into libmain.so in the stage folder: the same steps for the game and for the self-test.
    private static Path compileAndLink(Context context, Path kit, Path stage, Path generated, ObjectCache cache,
                                       Consumer<String> progress) throws IOException, InterruptedException {
        List<Path> sources;
        try (Stream<Path> entries = Files.list(generated)) {
            sources = entries.filter(file -> file.toString().endsWith(".cpp")).sorted()
                .collect(Collectors.toList());
        }
        if (sources.size() < 2) throw new IOException("The recompiler did not generate game code.");
        String clang = tool(context, "qilin_clang").getPath();
        Path include = kit.resolve("sysroot/usr/include");
        List<String> base = new ArrayList<>(List.of(clang, "clang", "--target=" + PLATFORM,
            "-std=c++23", "-O2", "-DNDEBUG", "-fPIC", "-ffp-contract=off", "-w", "-nostdinc",
            "-isystem", include.resolve("c++/v1").toString(),
            "-isystem", kit.resolve("clang/include").toString(),
            "-isystem", include.resolve(TRIPLE).toString(), "-isystem", include.toString(),
            "-I", kit.resolve("include").toString()));
        base.addAll(DeviceRecipe.compilerFlags());
        List<String> objectFiles = compileAll(context, stage, kit, generated, sources, base, cache, progress);
        progress.accept("Linking the game runtime…");
        Path abiLib = kit.resolve("sysroot/usr/lib").resolve(TRIPLE);
        Path apiLib = abiLib.resolve("33");
        Path output = stage.resolve("libmain.so");
        List<String> link = new ArrayList<>(List.of(clang, "ld.lld", "-m", X86_64 ? "elf_x86_64" : "aarch64linux",
            "-shared", "--no-undefined", "--eh-frame-hdr"));
        if (!X86_64) link.add("--fix-cortex-a53-843419");
        link.addAll(List.of("-z", "now", "-z", "relro", "-z", "max-page-size=16384", "-soname", "libmain.so",
            "-o", output.toString(), apiLib.resolve("crtbegin_so.o").toString()));
        link.addAll(objectFiles);
        link.addAll(List.of("--whole-archive", kit.resolve("runtime.a").toString(),
            "--no-whole-archive", "-L" + apiLib, "-L" + abiLib,
            "-landroid", "-llog", "-lOpenSLES", "--start-group", "-l:libc++_static.a",
            "-l:libc++abi.a", "-l:libunwind.a", kit.resolve("builtins.a").toString(),
            "--end-group", "-ldl", "-lm", "-lc", apiLib.resolve("crtend_so.o").toString()));
        try {
            runAgain(context, stage, "Native linker", link, () -> Files.deleteIfExists(output));
        } catch (KilledException e) {
            throw e;
        } catch (IOException e) {
            // One of the kept files may be damaged: the next build makes them all again. (Not for want of room.)
            if (cache != null && stage.toFile().getUsableSpace() > 32L << 20) clearTree(work(context).resolve("objects"));
            throw e;
        }
        return output;
    }

    // The toolchain on this device, end to end, on a few instructions of a program that isn't the
    // game: the recompiler, the compiler and the linker, as a build runs them. CI runs it in an
    // emulator (a debug APK, LauncherActivity's qilin.selftest extra); no game data is needed.
    static void selfTest(Context context, Consumer<String> progress) throws IOException, InterruptedException {
        Path root = work(context);
        withBuildLock(root, () -> {
            writeText(log(context).toPath(), "Self-test\n");
            unpack(context, root.resolve("kit"));
            try (BuildJob job = new BuildJob(root.resolve("selftest"))) {
                // The compiler on its own first, from this app's process (Android's system call
                // filter applies to it, not to a debugging shell's).
                run(context, job.stage, "Self-test compiler version", List.of(tool(context, "qilin_clang").getPath(), "version"));
                Path generated = Files.createDirectory(job.stage.resolve("generated"));
                DeviceRecipe.selfTest(context, job.stage, generated);
                Path output = compileAndLink(context, root.resolve("kit"), job.stage, generated, null, progress);
                if (Files.size(output) == 0) throw new IOException("The self-test linked an empty library.");
            }
        });
    }

    private static final long kBuildSpace = 2L << 30;

    // The room a build needs free on this device (buildLocked's check), beyond the copied disc: 0
    // for a PC-built app.
    static long buildSpace(Context context) { return installed(context) ? kBuildSpace : 0; }

    // The bytes `folder`'s storage can give, with that many of them made free when it can give them. Android
    // counts the space cached data holds (other apps', cleared when asked) as taken: the free space alone
    // refused a copy or a build that fits once that cache is cleared. 0: it can't be told.
    static long makeRoom(Context context, File folder, long bytes) {
        long free = folder.getUsableSpace();
        if (free >= bytes) return free;
        android.os.storage.StorageManager storage = context.getSystemService(android.os.storage.StorageManager.class);
        if (storage == null) return free;
        try {
            UUID volume = storage.getUuidForPath(folder);
            long able = storage.getAllocatableBytes(volume);
            if (able < bytes) return Math.max(free, able);
            storage.allocateBytes(volume, bytes);
            return Math.max(bytes, folder.getUsableSpace());
        } catch (IOException | RuntimeException e) {
            Log.w("QilinImport", "Cannot ask what storage can be freed", e);
            return free;
        }
    }

    // As makeRoom, for a copy of the game. The compiled files kept for the next update make way for it where the
    // phone is short: they only save time.
    static long makeRoomForCopy(Context context, File folder, long bytes) {
        Path objects = work(context).resolve("objects");
        if (folder.getUsableSpace() < bytes && Files.exists(objects)) {
            try {
                clearTree(objects);
            } catch (IOException e) {
                Log.w("QilinImport", "Cannot remove the compiled objects", e);
            }
        }
        return makeRoom(context, folder, bytes);
    }

    // The bytes the files under `root` take (0 when it isn't there).
    static long treeSize(File root) {
        if (root.isFile()) return root.length();
        long total = 0;
        File[] entries = root.listFiles();
        if (entries != null)
            for (File entry : entries)
                if (!Files.isSymbolicLink(entry.toPath())) total += treeSize(entry);
        return total;
    }

    private static void buildLocked(Context context, Path root, Consumer<String> progress)
            throws IOException, InterruptedException {
        Path kit = root.resolve("kit");
        Path done = root.resolve("complete");
        String input = inputId(context);
        writeText(log(context).toPath(), "Preparing the game on this device\n");
        File disc = DeviceRecipe.input(context);
        progress.accept("Checking your game image…");
        checkDisc(context, disc);
        // The compiler's files, the recompiled game and its objects take about 2 GB: checked
        // first, rather than failing as "Native compilation failed" partway through.
        // What an earlier build that was stopped compiled already is part of those 2 GB.
        long needed = Math.max(256L << 20, kBuildSpace - treeSize(root.resolve("objects").toFile()));
        long free = makeRoom(context, root.toFile(), needed);
        if (free > 0 && free < needed)
            throw new IOException("Building the game needs about " + (needed >> 20) + " MB free on this device; " +
                                  (free >> 20) + " MB are. Make room and tap Build game again.");
        progress.accept("Preparing compiler files…");
        unpack(context, kit);
        try (BuildJob job = new BuildJob(root.resolve("job"))) {
            Path stage = job.stage;
            Path generated = Files.createDirectory(stage.resolve("generated"));
            progress.accept("Recompiling your game image…");
            DeviceRecipe.generate(context, disc, kit, stage, generated);
            // The objects outlive the job folder: a build that was stopped, or that the app was closed in
            // the middle of, compiles only what it hadn't finished, and one after an app update only what changed.
            Path objects = root.resolve("objects");
            Path output = compileAndLink(context, kit, stage, generated, new ObjectCache(objects), progress);
            if (!input.equals(inputId(context))) throw new IOException("The game image changed during compilation.");
            toStorage(output);  // (before it is read-only)
            if (Files.size(output) == 0 || !output.toFile().setReadOnly())
                throw new IOException("Could not make the game runtime read-only.");
            Path receipt = stage.resolve("complete");
            writeTextDurably(receipt, receipt(input, output.toFile()));
            Files.deleteIfExists(done);
            Files.move(output, library(context).toPath(), StandardCopyOption.REPLACE_EXISTING,
                StandardCopyOption.ATOMIC_MOVE);
            Files.move(receipt, done, StandardCopyOption.ATOMIC_MOVE);
            if (root.toFile().getUsableSpace() < KEEP_FREE_SPACE) {
                try {
                    clearTree(objects);  // hundreds of MB, which only the next update's build has a use for
                } catch (IOException e) {
                    Log.w("QilinBuild", "Cannot remove the compiled objects", e);
                }
            }
        }
    }
}
