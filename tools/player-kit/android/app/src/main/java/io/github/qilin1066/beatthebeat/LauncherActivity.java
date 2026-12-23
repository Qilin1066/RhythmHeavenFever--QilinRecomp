package io.github.qilin1066.beatthebeat;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.pm.FeatureInfo;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Bundle;
import android.provider.DocumentsContract;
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

// The start screen: the extracted disc is chosen (the same folder the PC
// built the app from) and copied into the app's files, where the game reads
// it (GameActivity passes the folder to the runtime); then Play.
public final class LauncherActivity extends Activity {
    private static final int IMPORT = 1, EXPORT_LOG = 2;
    private Button play, choose, log;
    private boolean copying;
    private TextView status;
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
    private boolean hasVulkan13() {
        for (FeatureInfo f : getPackageManager().getSystemAvailableFeatures())
            if (PackageManager.FEATURE_VULKAN_HARDWARE_VERSION.equals(f.name) && f.version >= 0x00403000) return true;
        return false;
    }
    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        LinearLayout view = new LinearLayout(this);
        view.setOrientation(LinearLayout.VERTICAL);
        int pad = Math.round(20 * getResources().getDisplayMetrics().density);
        view.setPadding(pad, pad, pad, pad);
        TextView title = new TextView(this);
        title.setText("Beat the Beat"); title.setTextSize(28);
        title.setTypeface(null, android.graphics.Typeface.BOLD); view.addView(title);
        TextView notice = new TextView(this);
        notice.setText("Experimental Android build\nAndroid 13+ · ARM64 · Vulkan 1.3");
        notice.setTextSize(14); notice.setPadding(0, 8, 0, pad); view.addView(notice);
        status = new TextView(this); status.setTextSize(18);
        status.setTypeface(null, android.graphics.Typeface.BOLD); view.addView(status);
        TextView instruction = new TextView(this);
        instruction.setText(DeviceBuild.installed(this)
            ? "Choose your own extracted disc folder. The app will copy it and build the game on this device."
            : "Choose the same extracted disc folder you used on your PC (the one holding sys and files). "
              + "It is copied onto this phone, so allow space for a full copy.");
        instruction.setPadding(0, 8, 0, 12); view.addView(instruction);
        choose = new Button(this); choose.setAllCaps(false); view.addView(choose);
        choose.setOnClickListener(v -> startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), IMPORT));
        play = new Button(this); play.setText("Play"); play.setAllCaps(false); view.addView(play);
        play.setOnClickListener(v -> {
            if (DeviceBuild.ready(this)) startActivity(new Intent(this, GameActivity.class));
            else buildGame();
        });
        android.content.SharedPreferences preferences = getSharedPreferences("controls", MODE_PRIVATE);
        CheckBox touch = new CheckBox(this); touch.setText("Use touch controls");
        touch.setChecked(preferences.getBoolean("touch", true)); view.addView(touch);
        touch.setOnCheckedChangeListener((button, checked) -> preferences.edit().putBoolean("touch", checked).apply());
        Button help = new Button(this); help.setText("Controls & setup help"); help.setAllCaps(false); view.addView(help);
        help.setOnClickListener(v -> message("Playing Beat the Beat",
            "Game: your own Rhythm Heaven Fever (the North American disc SOME01) or Beat the Beat: Rhythm Paradise (the "
            + "Europe/Australia disc SOMP01), revision 0, extracted with Dolphin "
            + "(right-click the game, Properties, Filesystem, right-click the disc, Extract Entire Disc). Copy that folder to this "
            + "phone and choose it here: the one holding sys and files, or the folder above it holding DATA.\n\n"
            + "Touch: tap A (right) and B (left) in time with the music, with a thumb each. Where the game wants both at once, press "
            + "both, or tap A+B above A. The arrows at the top left move through the game's menus; -, HOME and + are the Wii "
            + "Remote's.\n\n"
            + "Tap Settings in the game for the settings menu, which takes taps too. Switch off touch controls to play with a "
            + "controller; Settings stays either way.\n\n"
            + "Sound on a phone comes later than on a PC; wired headphones or the speaker keep it lowest. Device testing is still needed."));
        log = new Button(this); log.setText("Save troubleshooting log"); log.setAllCaps(false); view.addView(log);
        log.setOnClickListener(v -> {
            if (!logFile().isFile()) { message("No log yet", "Build or start the game first."); return; }
            startActivityForResult(new Intent(Intent.ACTION_CREATE_DOCUMENT).setType("text/plain")
                .addCategory(Intent.CATEGORY_OPENABLE).putExtra(Intent.EXTRA_TITLE, logFile().getName()), EXPORT_LOG);
        });
        android.widget.ScrollView scroll = new android.widget.ScrollView(this);
        scroll.addView(view); setContentView(scroll);
        update();
        // CI's check of the toolchain in an emulator (a debug APK only): see DeviceBuild.selfTest.
        // Once per launch: not again when the activity is recreated (a rotation, say).
        if (BuildConfig.DEBUG && state == null && getIntent().getBooleanExtra("qilin.selftest", false)) selfTest();
    }
    private void selfTest() {
        copying = true; update();
        new Thread(() -> {
            String result;
            try {
                DeviceBuild.selfTest(this, value -> runOnUiThread(() -> status.setText(value)));
                result = "SELFTEST OK\n";
            } catch (Exception e) {
                result = "SELFTEST FAILED: " + e + "\n";
            }
            try {
                java.nio.file.Files.write(DeviceBuild.log(this).toPath(), result.getBytes(java.nio.charset.StandardCharsets.UTF_8),
                    java.nio.file.StandardOpenOption.CREATE, java.nio.file.StandardOpenOption.APPEND);
            } catch (IOException ignored) {}
            String shown = result.trim();
            runOnUiThread(() -> { copying = false; update(); status.setText(shown); });
        }, "self-test").start();
    }
    private File logFile() {
        File game = new File(GameActivity.dataFolder(this), "qilin_run.log");
        return !DeviceBuild.installed(this) || game.isFile() && DeviceBuild.ready(this)
            ? game : DeviceBuild.log(this);
    }
    private void update() {
        choose.setEnabled(!copying); log.setEnabled(!copying);
        // The screen stays on while the disc is copied or the game built (many minutes): a phone
        // that sleeps partway can stop the app's work, and the build with it.
        if (copying) getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        else getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (copying) { play.setEnabled(false); return; }
        boolean supported = hasVulkan13();
        boolean imported = hasDisc(this);
        boolean ready = imported && DeviceBuild.ready(this);
        status.setText(!supported ? "This device needs a Vulkan 1.3 driver to play."
            : ready ? "Ready to play" : imported ? "Ready to build your game" : "Choose your game to get started");
        choose.setText(imported ? "Change game folder" : "Choose game folder");
        play.setText(DeviceBuild.installed(this) && !ready ? "Build game" : "Play");
        play.setEnabled(supported && imported);
    }
    private void buildGame() {
        copying = true;
        update();
        new Thread(() -> {
            try {
                DeviceBuild.build(this, value -> runOnUiThread(() -> status.setText(value)));
                runOnUiThread(() -> { copying = false; update(); });
            } catch (Exception e) {
                runOnUiThread(() -> {
                    copying = false;
                    update();
                    // (An exception without a message, a NullPointerException, gave an empty dialog.)
                    message("Could not build the game", e.getMessage() != null ? e.getMessage() : e.toString());
                });
            }
        }, "device-build").start();
    }
    private void message(String title, String text) {
        // The player may have left the screen while the work ran: a dialog on a finished
        // activity throws (BadTokenException) and ended the app.
        if (isFinishing() || isDestroyed()) return;
        new AlertDialog.Builder(this).setTitle(title).setMessage(text).setPositiveButton("OK", null).show();
    }

    private DocumentTree.Entry child(java.util.List<DocumentTree.Entry> entries, String name) {
        for (DocumentTree.Entry entry : entries) if (entry.folder && entry.name.equals(name)) return entry;
        return null;
    }

    private void importDisc(Uri tree, File temporary) throws IOException, InterruptedException {
        String root = DocumentsContract.getTreeDocumentId(tree);
        java.util.List<DocumentTree.Entry> top = DocumentTree.children(getContentResolver(), tree, root, false);
        if ((child(top, "sys") == null || child(top, "files") == null) && child(top, "DATA") != null)
            top = DocumentTree.children(getContentResolver(), tree, child(top, "DATA").id, false);
        DocumentTree.Entry sys = child(top, "sys"), files = child(top, "files");
        if (sys == null || files == null)
            throw new IOException("This folder doesn't hold sys and files. Choose the folder you extracted the disc into with Dolphin.");
        // The disc header holds the game's ID (six bytes), disc number and revision: read where it is,
        // before the copy, so another game or revision is said at once, not after copying gigabytes.
        DocumentTree.Entry boot = null;
        for (DocumentTree.Entry entry : DocumentTree.children(getContentResolver(), tree, sys.id, false))
            if (!entry.folder && entry.name.equals("boot.bin")) boot = entry;
        if (boot == null) throw new IOException("This extracted disc has no sys/boot.bin: extract the entire disc with Dolphin again.");
        byte[] id = new byte[8];
        try (InputStream header = getContentResolver().openInputStream(DocumentsContract.buildDocumentUriUsingTree(tree, boot.id))) {
            if (header == null) throw new IOException("sys/boot.bin can't be read.");
            new java.io.DataInputStream(header).readFully(id);
        } catch (java.io.EOFException e) {
            throw new IOException("sys/boot.bin is too short.", e);
        }
        String game = new String(id, 0, 6, StandardCharsets.US_ASCII);
        // Either release, revision 0: the build on the phone checks its main.dol (qilin identify).
        if (!(game.equals("SOME01") || game.equals("SOMP01")) || id[7] != 0)
            throw new IOException("This is " + game + " revision " + id[7] + ". The app needs the North American disc SOME01 "
                + "(Rhythm Heaven Fever) or the Europe/Australia disc SOMP01 (Beat the Beat: Rhythm Paradise), revision 0.");
        // An app built on the PC holds the code recompiled from one disc's main.dol: the other
        // release's folder was taken, and that game started under code lifted from another program.
        if (!DeviceBuild.installed(this) && !BuildConfig.DISC_ID.isEmpty() && !game.equals(BuildConfig.DISC_ID))
            throw new IOException("This app was built on your PC from the disc " + BuildConfig.DISC_ID + ", and this folder holds "
                + game + ". Choose the folder of the disc you built the app from, or build the app again from this one.");
        // Room for the copy, said before it starts rather than as a full phone partway through.
        long copy = DocumentTree.size(getContentResolver(), tree, sys.id) + DocumentTree.size(getContentResolver(), tree, files.id);
        long free = temporary.getParentFile() != null ? temporary.getParentFile().getUsableSpace() : 0;
        // The app that builds the game here needs its 2 GB next, on the same storage: an import that
        // left less was taken, and Build game then asked for room after gigabytes were copied. The
        // copy in use now is removed once this one is in place.
        long build = DeviceBuild.buildSpace(this);
        long need = copy + Math.max(0, build - (build > 0 ? DeviceBuild.treeSize(discFolder(this)) : 0));
        if (free > 0 && need > free)
            throw new IOException((build > 0 ? "Copying the game and building it need " : "Copying the game needs ") + ((need >> 20) + 1)
                + " MB free on this phone, and " + (free >> 20) + " MB are. Free some space and choose the folder again.");
        java.nio.file.Files.createDirectory(temporary.toPath());
        java.util.function.LongConsumer progress =
            total -> runOnUiThread(() -> status.setText("Copying your game… " + (total >> 20) + " MB"));
        long copied = DocumentTree.copy(getContentResolver(), tree, sys.id, new File(temporary, "sys"), 0, false, 8L << 20, progress);
        DocumentTree.copy(getContentResolver(), tree, files.id, new File(temporary, "files"), copied, false, 8L << 20, progress);
        if (!new File(temporary, "sys/main.dol").isFile()) throw new IOException("This extracted disc has no sys/main.dol.");
        if (DeviceBuild.installed(this)) DeviceBuild.checkDisc(this, temporary);
    }

    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (result != RESULT_OK || data == null || data.getData() == null) return;
        if (copying) return;
        Uri uri = data.getData();
        copying = true; update();
        status.setText(request == IMPORT ? "Copying your game…" : "Saving the log…");
        new Thread(() -> {
            try {
                if (request == IMPORT) {
                    DeviceBuild.importImage(this, importDestination(this), "disc.importing", temporary -> importDisc(uri, temporary));
                } else if (request == EXPORT_LOG) {
                    try (InputStream in = new FileInputStream(logFile());
                         OutputStream out = getContentResolver().openOutputStream(uri)) {
                        if (out == null) throw new IOException("Cannot write the log.");
                        byte[] buffer = new byte[65536]; int n;
                        while ((n = in.read(buffer)) != -1) out.write(buffer, 0, n);
                    }
                }
                runOnUiThread(() -> { copying = false; update(); });
            } catch (Exception e) {
                String text = e instanceof IOException && e.getMessage() != null ? e.getMessage() : e.toString();
                String title = request == IMPORT ? "Could not complete the copy" : "Could not save the log";
                runOnUiThread(() -> { copying = false; update(); message(title, text); });
            }
        }, "disc-copy").start();
    }
}
