package io.github.qilin1066.beatthebeat;

import android.Manifest;
import android.app.Activity;
import android.app.ActivityManager;
import android.app.AlertDialog;
import android.app.ApplicationExitInfo;
import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.content.UriPermission;
import android.content.pm.FeatureInfo;
import android.content.pm.PackageManager;
import android.graphics.Insets;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.DocumentsContract;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.List;

// The start screen: the extracted disc is chosen (the same folder the PC
// built the app from) and copied into the app's files, where the game reads
// it (GameActivity passes the folder to the runtime); then Play.
public final class LauncherActivity extends Activity {
    private static final int IMPORT = 1, EXPORT_LOG = 2, EXPORT_SAVES = 3, IMPORT_SAVES = 4, NOTIFY = 5, IMPORT_IMAGE = 6;
    private static final String STAGING = "disc.importing";

    // The copy or build under way belongs to the process, not to one activity: Android makes a new activity for
    // some changes (the language, the display's size, the screen left and opened again), which knew nothing of the
    // work and offered to start it again. Main thread only.
    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static LauncherActivity current;
    private static Thread work;
    private static boolean stoppable, stopping;
    private static boolean shown;    // the player is looking at this screen
    private static String progress = "", outcome;
    private static String[] unseen;  // a message (title, text) no activity was there to show

    private Button play, stop, choose, chooseImage, log, saves, restore, remove;
    private android.widget.ScrollView scroll;
    private TextView status;
    // A picker or the game has been asked for and hasn't covered this screen yet: a second tap opened another.
    private boolean leaving;
    private boolean resumed;
    // The extracted disc on this phone: <the app's external files>/disc,
    // holding sys and files as Dolphin extracted them.
    static File discFolder(Context c) {
        return DeviceBuild.importedImage(c, importDestination(c));
    }
    private static File importDestination(Context c) {
        File dir = c.getExternalFilesDir(null);
        return new File(dir != null ? dir : c.getFilesDir(), "disc");
    }
    static boolean hasDisc(Context c) { return new File(discFolder(c), "sys/main.dol").isFile(); }
    // The Vulkan version the device declares, 0 for none.
    private int vulkanVersion() {
        int version = 0;
        for (FeatureInfo f : getPackageManager().getSystemAvailableFeatures())
            if (PackageManager.FEATURE_VULKAN_HARDWARE_VERSION.equals(f.name)) version = Math.max(version, f.version);
        return version;
    }
    // A picker of the system's: a few devices (televisions) have none, which ended the app.
    private void pick(Intent intent, int request) {
        if (leaving) return;
        leaving = true;
        try {
            startActivityForResult(intent, request);
        } catch (ActivityNotFoundException e) {
            leaving = false;
            message("No file picker", "This device has no app to choose files with. Install a file manager that can, then try again.");
        }
    }
    // A percentage of the touch controls', in steps of 5, kept for the game's next start (GameActivity reads it).
    private void slider(LinearLayout view, android.content.SharedPreferences preferences, String name, String label, int least, int most) {
        TextView title = new TextView(this);
        android.widget.SeekBar bar = new android.widget.SeekBar(this);
        bar.setMax((most - least) / 5);
        bar.setProgress((Math.max(least, Math.min(most, preferences.getInt(name, 100))) - least) / 5);
        bar.setContentDescription(Say.it(this, label));
        title.setText(Say.it(LauncherActivity.this, label + ": " + (least + 5 * bar.getProgress()) + "%"));
        bar.setOnSeekBarChangeListener(new android.widget.SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(android.widget.SeekBar from, int at, boolean player) {
                title.setText(Say.it(LauncherActivity.this, label + ": " + (least + 5 * at) + "%"));
                preferences.edit().putInt(name, least + 5 * at).apply();
            }
            @Override public void onStartTrackingTouch(android.widget.SeekBar from) {}
            @Override public void onStopTrackingTouch(android.widget.SeekBar from) {}
        });
        view.addView(title); view.addView(bar);
    }
    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        LinearLayout view = new LinearLayout(this);
        view.setOrientation(LinearLayout.VERTICAL);
        int pad = Math.round(20 * getResources().getDisplayMetrics().density);
        view.setPadding(pad, pad, pad, pad);
        TextView title = new TextView(this);
        title.setText(Say.it(this, "Beat the Beat")); title.setTextSize(28);
        title.setTypeface(null, android.graphics.Typeface.BOLD); view.addView(title);
        TextView notice = new TextView(this);
        notice.setText(Say.it(this, "Experimental Android build\nAndroid 13+ · ARM64 · Vulkan 1.3"));
        notice.setTextSize(14); notice.setPadding(0, 8, 0, pad); view.addView(notice);
        status = new TextView(this); status.setTextSize(18);
        status.setTypeface(null, android.graphics.Typeface.BOLD); view.addView(status);
        TextView instruction = new TextView(this);
        instruction.setText(Say.it(this, DeviceBuild.installed(this)
            ? "Choose your own disc: the folder it was extracted into, or its .rvz or .wia image. The app will copy it and build the "
                + "game on this device."
            : "Choose the same extracted disc folder you used on your PC (the one holding sys and files). "
              + "It is copied onto this phone, so allow space for a full copy."));
        instruction.setPadding(0, 8, 0, 12); view.addView(instruction);
        choose = new Button(this); choose.setAllCaps(false); view.addView(choose);
        choose.setOnClickListener(v -> pick(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), IMPORT));
        // (The recompiler that reads images is in the app that builds the game here, not in a PC-built one.)
        chooseImage = new Button(this); chooseImage.setText(Say.it(this, "Choose a disc image (.rvz, .wia)")); chooseImage.setAllCaps(false);
        chooseImage.setOnClickListener(v -> pick(new Intent(Intent.ACTION_OPEN_DOCUMENT).setType("*/*")
            .addCategory(Intent.CATEGORY_OPENABLE), IMPORT_IMAGE));
        if (DeviceBuild.installed(this)) view.addView(chooseImage);
        play = new Button(this); play.setText(Say.it(this, "Play")); play.setAllCaps(false); view.addView(play);
        play.setOnClickListener(v -> {
            if (work != null || leaving) return;
            if (DeviceBuild.ready(this)) {
                leaving = true;
                startGame(80);
            } else buildGame();
        });
        stop = new Button(this); stop.setText(Say.it(this, "Stop")); stop.setAllCaps(false); view.addView(stop);
        stop.setOnClickListener(v -> {
            if (work == null || !stoppable || stopping) return;
            stopping = true;
            progress = "Stopping…";
            work.interrupt();
            update();
        });
        android.content.SharedPreferences preferences = getSharedPreferences("controls", MODE_PRIVATE);
        CheckBox touch = new CheckBox(this); touch.setText(Say.it(this, "Use touch controls"));
        touch.setChecked(preferences.getBoolean("touch", true)); view.addView(touch);
        touch.setOnCheckedChangeListener((button, checked) -> preferences.edit().putBoolean("touch", checked).apply());
        slider(view, preferences, "size", "Size of the buttons on the screen", TouchLayout.SMALLEST, TouchLayout.LARGEST);
        slider(view, preferences, "opacity", "How solid they are drawn", 20, 100);
        Button move = new Button(this); move.setText(Say.it(this, "Move the buttons")); move.setAllCaps(false); view.addView(move);
        move.setOnClickListener(v -> startActivity(new Intent(this, TouchLayoutActivity.class)));
        CheckBox feel = new CheckBox(this); feel.setText(Say.it(this, "Feel each press"));
        feel.setChecked(preferences.getBoolean("feel", false)); view.addView(feel);
        feel.setOnCheckedChangeListener((button, checked) -> preferences.edit().putBoolean("feel", checked).apply());
        CheckBox anywhere = new CheckBox(this); anywhere.setText(Say.it(this, "Tap anywhere: B on the left half of the screen, A on the right"));
        anywhere.setChecked(preferences.getBoolean("anywhere", false)); view.addView(anywhere);
        anywhere.setOnCheckedChangeListener((button, checked) -> preferences.edit().putBoolean("anywhere", checked).apply());
        Button help = new Button(this); help.setText(Say.it(this, "Controls & setup help")); help.setAllCaps(false); view.addView(help);
        help.setOnClickListener(v -> message("Playing Beat the Beat",
            "Game: your own Rhythm Heaven Fever (the North American disc SOME01) or Beat the Beat: Rhythm Paradise (the "
            + "Europe/Australia disc SOMP01), revision 0, extracted with Dolphin "
            + "(right-click the game, Properties, Filesystem, right-click the disc, Extract Entire Disc). Copy that folder to this "
            + "phone and choose it here: the one holding sys and files, or the folder above it holding DATA. "
            + (DeviceBuild.installed(this) ? "Or choose the disc's .rvz or .wia image, which the app unpacks itself.\n\n" : "\n\n")
            + "Touch: tap A (right) and B (left) in time with the music, with a thumb each. Where the game wants both at once, press "
            + "both, or tap A+B above A. The arrows at the top left move through the game's menus; -, HOME and + are the Wii "
            + "Remote's.\n\n"
            + "Tap Settings (or go Back) in the game for the settings menu, which takes taps too. Switch off touch controls to play with a "
            + "controller; Settings stays either way. A controller in use hides the buttons too, until the next touch.\n\n"
            + "You can go to another app while the game is copied or built, but it is quickest with this one open. A build that was "
            + "stopped goes on where it was. If a game that was built doesn't start any more, Remove the game and choose it again: your "
            + "saves stay.\n\n"
            + "Sound on a phone comes later than on a PC; wired headphones or the speaker keep it lowest."));
        log = new Button(this); log.setText(Say.it(this, "Save troubleshooting log")); log.setAllCaps(false); view.addView(log);
        log.setOnClickListener(v -> {
            if (!logFile(this).isFile()) { message("No log yet", "Build or start the game first."); return; }
            pick(new Intent(Intent.ACTION_CREATE_DOCUMENT).setType("text/plain")
                .addCategory(Intent.CATEGORY_OPENABLE).putExtra(Intent.EXTRA_TITLE, logFile(this).getName()), EXPORT_LOG);
        });
        // The saves (the game's flash, the save history and the settings) in one zip the player keeps:
        // uninstalling the app, or another phone, lost them. Import saves reads it back.
        saves = new Button(this); saves.setText(Say.it(this, "Export saves")); saves.setAllCaps(false); view.addView(saves);
        saves.setOnClickListener(v -> {
            if (!GameActivity.dataFolder(this).isDirectory()) { message("No saves yet", "Play the game first."); return; }
            pick(new Intent(Intent.ACTION_CREATE_DOCUMENT).setType("application/zip")
                .addCategory(Intent.CATEGORY_OPENABLE).putExtra(Intent.EXTRA_TITLE, "Beat the Beat-saves.zip"), EXPORT_SAVES);
        });
        restore = new Button(this); restore.setText(Say.it(this, "Import saves")); restore.setAllCaps(false); view.addView(restore);
        restore.setOnClickListener(v -> new AlertDialog.Builder(this).setTitle(Say.it(this, "Import saves"))
            .setMessage(Say.it(this, "Replace this phone's saves with those in a saves zip exported by this app? Saves the zip doesn't hold are kept. "
                + "Close the game first if it is still open."))
            .setNegativeButton(Say.it(this, "Cancel"), null)
            .setPositiveButton(Say.it(this, "Choose file"), (dialog, which) -> pick(new Intent(Intent.ACTION_OPEN_DOCUMENT)
                .setType("application/zip").addCategory(Intent.CATEGORY_OPENABLE), IMPORT_SAVES))
            .show());
        remove = new Button(this); remove.setText(Say.it(this, "Remove the game")); remove.setAllCaps(false); view.addView(remove);
        remove.setOnClickListener(v -> {
            // (Its disc went from under it.)
            if (gameRunning()) { message("The game is running", "Leave the game first, then remove it."); return; }
            new AlertDialog.Builder(this).setTitle(Say.it(this, "Remove the game?"))
                .setMessage(Say.it(this, "This removes the app's copy of your disc" + (DeviceBuild.installed(this) ? " and the game built from it" : "")
                    + ", and frees their space. Your saves stay. To play again, choose your game again"
                    + (DeviceBuild.installed(this) ? " and build it" : "") + "."))
                .setNegativeButton(Say.it(this, "Cancel"), null)
                .setPositiveButton(Say.it(this, "Remove"), (dialog, which) -> start("Removing the game…", false, "Could not remove the game", null, app -> {
                    DeviceBuild.removeGame(app, importDestination(app), STAGING);
                    return new String[] { "Game removed", "Your saves are still here." };
                })).show();
        });
        scroll = new android.widget.ScrollView(this);
        scroll.addView(view); setContentView(scroll);
        // From Android 15 the screen reaches under the system's bars: the title was under the clock, and the last button
        // under the navigation buttons. (Before, there is nothing left to keep clear of here.)
        scroll.setOnApplyWindowInsetsListener((v, insets) -> {
            Insets bars = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            v.setPadding(bars.left, bars.top, bars.right, bars.bottom);
            return WindowInsets.CONSUMED;
        });
        if (Build.VERSION.SDK_INT >= 35) {  // the bars' own icons, white on this light screen
            int dark = WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS | WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS;
            getWindow().getInsetsController().setSystemBarsAppearance(dark, dark);
        }
        current = this;
        update();
        if (unseen != null) {
            String[] text = unseen;
            unseen = null;
            message(text[0], text[1]);
        }
        // CI's check of the toolchain in an emulator (a debug APK only): see DeviceBuild.selfTest.
        // Once per launch: not again when the activity is recreated (a rotation, say).
        if (BuildConfig.DEBUG && state == null && getIntent().getBooleanExtra("qilin.selftest", false)) selfTest();
        else if (work == null) {
            String cut = DeviceBuild.cutOff(this);
            if (cut != null) message(cut.equals(DeviceBuild.BUILD) ? "The build was cut off" : "The copy was cut off",
                "Android ended the app before it was done: the app was closed, the phone restarted or memory ran short. "
                + (cut.equals(DeviceBuild.BUILD) ? "Tap Build game: it goes on where it was." : "Choose your game again to copy it."));
            // What a copy Android ended with the app left behind. (Not as this screen is made again with a chosen file on its way.)
            if (state == null || cut != null) {
                letGo(this);
                start("Getting ready…", false, "Could not remove an unfinished copy", null, app -> {
                    DeviceBuild.clearInterruptedImport(app, importDestination(app), STAGING);
                    return null;
                });
            }
        }
    }
    @Override protected void onStart() {
        super.onStart();
        shown = true;
        WorkService.seen(this);
    }
    @Override protected void onStop() {
        if (current == this) shown = false;
        super.onStop();
    }
    @Override protected void onResume() {
        super.onResume();
        leaving = false;
        resumed = true;
        update();
        MAIN.postDelayed(this::tellGameExit, 1000);  // (Android notes a process's end a moment after it)
    }
    @Override protected void onPause() {
        play.removeCallbacks(waiting);
        resumed = false;
        super.onPause();
    }
    @Override protected void onDestroy() {
        if (current == this) current = null;
        super.onDestroy();
    }
    // A game that has just stopped by itself, said once.
    private void tellGameExit() {
        if (!resumed) return;
        java.util.List<ApplicationExitInfo> runs = GameExit.last(this);
        if (runs.isEmpty()) return;
        ApplicationExitInfo run = runs.get(0);
        android.content.SharedPreferences told = getSharedPreferences("launcher", MODE_PRIVATE);
        if (run.getTimestamp() <= told.getLong("exit", 0)) return;
        told.edit().putLong("exit", run.getTimestamp()).apply();
        String text = GameExit.text(run.getReason(), run.getStatus(), run.getImportance());
        if (!text.isEmpty() && System.currentTimeMillis() - run.getTimestamp() < 10 * 60 * 1000) message("The game stopped", text);
    }

    // The work's own message once it is done (title, text), or null.
    interface Work {
        String[] run(Context app) throws Exception;
    }
    // One piece of work at a time, on its own thread; `failure` titles the message if it fails, `done` is what the
    // notification says of a copy or a build that ends while the player is in another app.
    private void start(String first, boolean canStop, String failure, String done, Work task) {
        start(first, canStop, null, failure, done, task);
    }
    // `kind`: DeviceBuild.COPY or BUILD, told at the next start should Android end the app in the middle of it.
    private void start(String first, boolean canStop, String kind, String failure, String done, Work task) {
        if (work != null) return;
        Context app = getApplicationContext();
        progress = first;
        outcome = null;
        stoppable = canStop;
        stopping = false;
        work = new Thread(() -> {
            Exception error = null;
            String[] said = null;
            try {
                if (kind != null) DeviceBuild.underWay(app, kind);
                try {
                    said = task.run(app);
                } finally {
                    if (kind != null) DeviceBuild.underWay(app, null);
                }
            } catch (Exception e) {
                error = e;
            } catch (OutOfMemoryError e) {
                error = new IOException("The app ran out of memory. Close your other apps, then try again.", e);
            }
            Exception failed = error;
            String[] text = said;
            MAIN.post(() -> finished(app, failure, done, text, failed));
        }, "launcher-work");
        update();
        scroll.smoothScrollTo(0, 0);  // to its progress and Stop: the button pressed may be a screen below them
        // A copy or a build goes on while the player is in another app (WorkService), and says so.
        if (canStop) {
            if (checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED)
                requestPermissions(new String[] { Manifest.permission.POST_NOTIFICATIONS }, NOTIFY);
            WorkService.begin(app, first);
        }
        work.start();
    }
    private static void finished(Context app, String failure, String done, String[] said, Exception failed) {
        boolean stopped = stopping;
        work = null;
        stopping = false;
        WorkService.end();
        if (failed != null) android.util.Log.w("QilinLauncher", failure, failed);
        String[] text = failed == null ? said : stopped ? null
            // (An exception without a message, a NullPointerException, gave an empty dialog.)
            : new String[] { failure, LostSource.is(failed) ? LostSource.TEXT : failed.getMessage() != null ? failed.getMessage() : failed.toString() };
        if (stoppable && !shown && !stopped)
            WorkService.done(app, failed != null ? text[0] : "Beat the Beat", failed != null ? text[1] : done);
        if (current == null || current.isFinishing()) {
            if (text != null) unseen = text;
            return;
        }
        current.update();
        if (text != null) current.message(text[0], text[1]);
    }
    private static void say(String value) {
        MAIN.post(() -> {
            if (work == null || stopping) return;
            progress = value;
            WorkService.say(value);
            if (current != null) current.show(value);
        });
    }
    // What is going on, read out by TalkBack when it changes: each new count of a copy's megabytes or a build's files
    // would never let it finish.
    private void show(String english) {
        String text = Say.it(this, english);
        String before = status.getText().toString();
        boolean count = !before.isEmpty() && text.replaceAll("\\d+", "").equals(before.replaceAll("\\d+", ""));
        status.setAccessibilityLiveRegion(count ? View.ACCESSIBILITY_LIVE_REGION_NONE : View.ACCESSIBILITY_LIVE_REGION_POLITE);
        if (!text.equals(before)) status.setText(text);
    }

    private void selfTest() {
        start("Self-test…", false, "Self-test", null, app -> {
            String result;
            try {
                DeviceBuild.selfTest(app, LauncherActivity::say);
                result = "SELFTEST OK\n";
            } catch (Exception e) {
                result = "SELFTEST FAILED: " + e + "\n";
            }
            java.nio.file.Files.write(DeviceBuild.log(app).toPath(), result.getBytes(StandardCharsets.UTF_8),
                java.nio.file.StandardOpenOption.CREATE, java.nio.file.StandardOpenOption.APPEND);
            String shownResult = result.trim();
            MAIN.post(() -> outcome = shownResult);
            return null;
        });
    }
    private static File logFile(Context c) {
        File game = new File(GameActivity.dataFolder(c), "qilin_run.log");
        return !DeviceBuild.installed(c) || game.isFile() && DeviceBuild.ready(c)
            ? game : DeviceBuild.log(c);
    }
    // The game was built here and its disc's copy is on the shared storage, which Android doesn't give now. The app
    // asked for the disc again, as if it had never been there.
    private boolean storageAway() {
        return getExternalFilesDir(null) == null && DeviceBuild.library(this).isFile();
    }
    static final String STORAGE_AWAY = "The device's storage isn't available right now, and the game is on it. If this stays so, restart the device.";
    private void update() {
        boolean busy = work != null;
        for (Button button : new Button[] { choose, chooseImage, log, saves, restore, remove }) button.setEnabled(!busy);
        stop.setVisibility(busy && stoppable ? View.VISIBLE : View.GONE);
        stop.setEnabled(!stopping);
        // The screen stays on while the disc is copied or the game built (many minutes): a phone
        // that sleeps partway can stop the app's work, and the build with it.
        if (busy) getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        else getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (busy) { play.setEnabled(false); show(progress); return; }
        int vulkan = vulkanVersion();
        boolean supported = VulkanSupport.enough(vulkan);
        boolean imported = hasDisc(this);
        boolean ready = imported && DeviceBuild.ready(this), away = !imported && storageAway();
        if (away) { choose.setEnabled(false); chooseImage.setEnabled(false); }
        show(outcome != null ? outcome : !supported ? VulkanSupport.status(vulkan)
            : ready ? "Ready to play" : imported ? "Ready to build your game" : away ? STORAGE_AWAY : "Choose your game to get started");
        choose.setText(Say.it(this, imported ? "Change game folder" : "Choose game folder"));
        play.setText(Say.it(this, DeviceBuild.installed(this) && !ready ? "Build game" : "Play"));
        play.setEnabled(supported && imported);
        remove.setVisibility(imported ? View.VISIBLE : View.GONE);
    }
    private void buildGame() {
        start("Preparing the game…", true, DeviceBuild.BUILD, "Could not build the game", "The game is built and ready to play.", app -> {
            DeviceBuild.build(app, LauncherActivity::say);
            return null;
        });
    }
    // The chosen folder stays readable while it is copied: Android takes back what a picker gave once this
    // screen is closed (swiped away, say), and the copy going on without it then failed.
    private static void keep(Context app, Uri tree) {
        try {
            app.getContentResolver().takePersistableUriPermission(tree, Intent.FLAG_GRANT_READ_URI_PERMISSION);
        } catch (SecurityException e) {
            android.util.Log.i("QilinLauncher", "Not kept: " + e.getMessage());  // its app doesn't offer it
        }
    }
    private static void letGo(Context app) {
        for (UriPermission kept : app.getContentResolver().getPersistedUriPermissions())
            app.getContentResolver().releasePersistableUriPermission(kept.getUri(), Intent.FLAG_GRANT_READ_URI_PERMISSION);
    }
    private Runnable waiting;  // for the last game's end

    // The game just left takes some seconds to end (its save is written last), and one started in its process
    // meanwhile ended with it: that end is waited for, eight seconds at most.
    private void startGame(int looks) {
        waiting = null;
        if (work != null) { leaving = false; return; }
        play.setEnabled(false);
        if (looks > 0 && gameRunning()) {
            show("The last game is still ending…");
            waiting = () -> startGame(looks - 1);
            play.postDelayed(waiting, 100);
            return;
        }
        startActivity(new Intent(this, GameActivity.class));
    }
    // The game's own process, there until it is left.
    private boolean gameRunning() {
        List<ActivityManager.RunningAppProcessInfo> all = getSystemService(ActivityManager.class).getRunningAppProcesses();
        if (all != null)
            for (ActivityManager.RunningAppProcessInfo process : all)
                if (process.processName.endsWith(":game")) return true;
        return false;
    }
    private void message(String title, String text) {
        // The player may have left the screen while the work ran: a dialog on a finished
        // activity throws (BadTokenException) and ended the app.
        if (isFinishing() || isDestroyed()) return;
        new AlertDialog.Builder(this).setTitle(Say.it(this, title)).setMessage(Say.it(this, text)).setPositiveButton("OK", null).show();
    }

    private static DocumentTree.Entry child(java.util.List<DocumentTree.Entry> entries, String name) {
        for (DocumentTree.Entry entry : entries) if (entry.folder && entry.name.equals(name)) return entry;
        return null;
    }

    private static void importDisc(Context app, Uri tree, File temporary) throws IOException, InterruptedException {
        String root = DocumentsContract.getTreeDocumentId(tree);
        java.util.List<DocumentTree.Entry> top = DocumentTree.children(app.getContentResolver(), tree, root, false);
        if ((child(top, "sys") == null || child(top, "files") == null) && child(top, "DATA") != null)
            top = DocumentTree.children(app.getContentResolver(), tree, child(top, "DATA").id, false);
        DocumentTree.Entry sys = child(top, "sys"), files = child(top, "files");
        if (sys == null || files == null)
            throw new IOException("This folder doesn't hold sys and files. Choose the folder you extracted the disc into with Dolphin.");
        // The disc header holds the game's ID (six bytes), disc number and revision: read where it is,
        // before the copy, so another game or revision is said at once, not after copying gigabytes.
        DocumentTree.Entry boot = null;
        for (DocumentTree.Entry entry : DocumentTree.children(app.getContentResolver(), tree, sys.id, false))
            if (!entry.folder && entry.name.equals("boot.bin")) boot = entry;
        if (boot == null) throw new IOException("This extracted disc has no sys/boot.bin: extract the entire disc with Dolphin again.");
        byte[] id = new byte[8];
        try (InputStream header = app.getContentResolver().openInputStream(DocumentsContract.buildDocumentUriUsingTree(tree, boot.id))) {
            if (header == null) throw new IOException("sys/boot.bin can't be read.");
            new java.io.DataInputStream(header).readFully(id);
        } catch (java.io.EOFException e) {
            throw new IOException("sys/boot.bin is too short.", e);
        }
        // Either release, revision 0: the build on the phone checks its main.dol (qilin identify).
        String wrong = DiscImage.wrongGame(id);
        if (wrong != null) throw new IOException(wrong);
        String game = new String(id, 0, 6, StandardCharsets.US_ASCII);
        // An app built on the PC holds the code recompiled from one disc's main.dol: the other
        // release's folder was taken, and that game started under code lifted from another program.
        if (!DeviceBuild.installed(app) && !BuildConfig.DISC_ID.isEmpty() && !game.equals(BuildConfig.DISC_ID))
            throw new IOException("This app was built on your PC from the disc " + BuildConfig.DISC_ID + ", and this folder holds "
                + game + ". Choose the folder of the disc you built the app from, or build the app again from this one.");
        // Room for the copy, said before it starts rather than as a full phone partway through.
        long copy = DocumentTree.size(app.getContentResolver(), tree, sys.id) + DocumentTree.size(app.getContentResolver(), tree, files.id);
        // The app that builds the game here needs its 2 GB next, on the same storage: an import that
        // left less was taken, and Build game then asked for room after gigabytes were copied. The
        // copy in use now is removed once this one is in place.
        long build = DeviceBuild.buildSpace(app);
        long need = copy + Math.max(0, build - (build > 0 ? DeviceBuild.treeSize(discFolder(app)) : 0));
        long free = temporary.getParentFile() != null ? DeviceBuild.makeRoomForCopy(app, temporary.getParentFile(), need) : 0;
        if (free > 0 && need > free)
            throw new IOException((build > 0 ? "Copying the game and building it need " : "Copying the game needs ") + ((need >> 20) + 1)
                + " MB free on this phone, and " + (free >> 20) + " MB are. Free some space and choose the folder again.");
        java.nio.file.Files.createDirectory(temporary.toPath());
        java.util.function.LongConsumer progress =
            total -> say("Copying your game… " + (total >> 20) + (copy > 0 ? " of " + (copy >> 20) : "") + " MB");
        long copied = DocumentTree.copy(app.getContentResolver(), tree, sys.id, new File(temporary, "sys"), 0, false, 8L << 20, progress);
        DocumentTree.copy(app.getContentResolver(), tree, files.id, new File(temporary, "files"), copied, false, 8L << 20, progress);
        if (!new File(temporary, "sys/main.dol").isFile()) throw new IOException("This extracted disc has no sys/main.dol.");
        if (DeviceBuild.installed(app)) DeviceBuild.checkDisc(app, temporary);
    }

    // A disc image: told from its first bytes, copied beside the disc's place, unpacked there and removed.
    private static void importImage(Context app, Uri document, File temporary) throws IOException, InterruptedException {
        byte[] start = new byte[DiscImage.START];
        try (InputStream in = app.getContentResolver().openInputStream(document)) {
            if (in == null) throw new IOException("Cannot open the chosen file.");
            int read = in.readNBytes(start, 0, start.length);
            String problem = DiscImage.problem(java.util.Arrays.copyOf(start, read));
            if (problem != null) throw new IOException(problem);
        }
        // The image, the disc unpacked from it (as large or larger) and then the build.
        long size = DocumentTree.fileSize(app.getContentResolver(), document);
        long build = DeviceBuild.buildSpace(app);
        long need = Math.max(2 * size, size + build - DeviceBuild.treeSize(discFolder(app)));
        long free = DeviceBuild.makeRoomForCopy(app, temporary.getParentFile(), need);
        if (free > 0 && need > free)
            throw new IOException("Copying and unpacking the disc image needs about " + ((need >> 20) + 1) + " MB free on this phone, and "
                + (free >> 20) + " MB are. Free some space and choose the image again.");
        File image = new File(temporary.getParentFile(), STAGING + ".image");
        java.nio.file.Files.deleteIfExists(image.toPath());
        try {
            DocumentTree.copyFile(app.getContentResolver(), document, image, 8L << 20,
                total -> say("Copying your disc image… " + (total >> 20) + (size > 0 ? " of " + (size >> 20) : "") + " MB"));
            say("Unpacking your disc image…");
            DeviceBuild.extractDisc(app, image, temporary);
        } finally {
            java.nio.file.Files.deleteIfExists(image.toPath());
        }
        if (!new File(temporary, "sys/main.dol").isFile()) throw new IOException("This disc image has no sys/main.dol.");
        DeviceBuild.checkDisc(app, temporary);
    }

    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (result != RESULT_OK || data == null || data.getData() == null) return;
        if (work != null) return;
        Uri uri = data.getData();
        switch (request) {
        case IMPORT:
            keep(this, uri);
            start("Copying your game…", true, DeviceBuild.COPY, "Could not complete the copy", DeviceBuild.installed(this)
                ? "Your game is copied. It can be built now." : "Your game is copied and ready to play.", app -> {
                try {
                    DeviceBuild.importImage(app, importDestination(app), STAGING, temporary -> importDisc(app, uri, temporary));
                } finally {
                    letGo(app);
                }
                return null;
            });
            break;
        case IMPORT_IMAGE:
            keep(this, uri);
            start("Copying your disc image…", true, DeviceBuild.COPY, "Could not add the disc image", "Your game is copied. It can be built now.", app -> {
                try {
                    DeviceBuild.importImage(app, importDestination(app), STAGING, temporary -> importImage(app, uri, temporary));
                } finally {
                    letGo(app);
                }
                return null;
            });
            break;
        case EXPORT_SAVES:
            start("Exporting saves…", false, "Could not export the saves", null, app -> {
                try (OutputStream out = app.getContentResolver().openOutputStream(uri)) {
                    if (out == null) throw new IOException("Cannot write the saves' file.");
                    // (The app's own folder: files/qilin, which holds beatthebeat.)
                    SaveArchive.write(GameActivity.dataFolder(app).getParentFile(), out);
                }
                return null;
            });
            break;
        case IMPORT_SAVES:
            start("Importing saves…", false, "Could not import the saves", null, app -> {
                // A game just left still writes its last save, which then took the place of the one put back here.
                if (!DeviceBuild.endGameProcess(app)) throw new IOException("The game is still closing. Try again in a moment.");
                try (InputStream in = app.getContentResolver().openInputStream(uri)) {
                    if (in == null) throw new IOException("Cannot read the saves' file.");
                    int restored = SaveArchive.restore(in, GameActivity.dataFolder(app).getParentFile().toPath().getParent());
                    return new String[] { "Saves imported", restored + (restored == 1 ? " file" : " files")
                        + " restored. The game uses them the next time it starts." };
                }
            });
            break;
        case EXPORT_LOG:
            start("Saving the log…", false, "Could not save the log", null, app -> {
                try (InputStream in = new FileInputStream(logFile(app));
                     OutputStream out = app.getContentResolver().openOutputStream(uri)) {
                    if (out == null) throw new IOException("Cannot write the log.");
                    byte[] buffer = new byte[65536]; int n;
                    while ((n = in.read(buffer)) != -1) out.write(buffer, 0, n);
                }
                return null;
            });
            break;
        default: break;
        }
    }
}
