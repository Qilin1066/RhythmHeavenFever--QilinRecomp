package io.github.qilin1066.beatthebeat;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.pm.FeatureInfo;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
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
            "Game: your own Beat the Beat: Rhythm Paradise, the Europe/Australia disc SOMP01, revision 0, extracted with Dolphin "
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
    }
    private File logFile() {
        File game = new File(GameActivity.dataFolder(this), "qilin_run.log");
        return !DeviceBuild.installed(this) || game.isFile() && DeviceBuild.ready(this)
            ? game : DeviceBuild.log(this);
    }
    private void update() {
        choose.setEnabled(!copying); log.setEnabled(!copying);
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
                    message("Could not build the game", e.getMessage());
                });
            }
        }, "device-build").start();
    }
    private void message(String title, String text) {
        new AlertDialog.Builder(this).setTitle(title).setMessage(text).setPositiveButton("OK", null).show();
    }

    // ---- copying the chosen folder (the Storage Access Framework's tree) ----
    private static final class Entry {
        final String id, name;
        final boolean folder;
        Entry(String id, String name, boolean folder) { this.id = id; this.name = name; this.folder = folder; }
    }
    private java.util.List<Entry> children(Uri tree, String parent) throws IOException {
        java.util.List<Entry> out = new java.util.ArrayList<>();
        Uri uri = DocumentsContract.buildChildDocumentsUriUsingTree(tree, parent);
        String[] columns = { Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME, Document.COLUMN_MIME_TYPE };
        try (Cursor c = getContentResolver().query(uri, columns, null, null, null)) {
            if (c == null) throw new IOException("The chosen folder can't be read.");
            while (c.moveToNext()) {
                String name = c.getString(1);
                // Never a name that leads out of the copy.
                if (name == null || name.isEmpty() || name.equals(".") || name.equals("..") || name.contains("/") || name.contains("\\"))
                    throw new IOException("The chosen folder holds a file with an unusable name.");
                out.add(new Entry(c.getString(0), name, Document.MIME_TYPE_DIR.equals(c.getString(2))));
            }
        }
        return out;
    }
    private Entry child(java.util.List<Entry> entries, String name) {
        for (Entry e : entries) if (e.folder && e.name.equals(name)) return e;
        return null;
    }
    private long copyTree(Uri tree, String parent, File target, long copied) throws IOException {
        if (!target.isDirectory() && !target.mkdirs()) throw new IOException("Can't make " + target);
        for (Entry e : children(tree, parent)) {
            File out = new File(target, e.name);
            if (e.folder) { copied = copyTree(tree, e.id, out, copied); continue; }
            try (InputStream in = getContentResolver().openInputStream(DocumentsContract.buildDocumentUriUsingTree(tree, e.id));
                 OutputStream to = new FileOutputStream(out)) {
                if (in == null) throw new IOException("Can't open " + e.name);
                byte[] buffer = new byte[1024 * 1024]; int n;
                while ((n = in.read(buffer)) != -1) {
                    to.write(buffer, 0, n);
                    long before = copied / (8 * 1024 * 1024);
                    copied += n;
                    if (copied / (8 * 1024 * 1024) != before) {
                        long mb = copied / (1024 * 1024);
                        runOnUiThread(() -> status.setText("Copying your game… " + mb + " MB"));
                    }
                }
            }
        }
        return copied;
    }
    private static void delete(File f) {
        File[] inside = f.isDirectory() ? f.listFiles() : null;
        if (inside != null) for (File g : inside) delete(g);
        f.delete();
    }
    // The extracted disc: the chosen folder if it holds sys and files, or
    // its DATA folder if that does (Dolphin's partition folder), and the
    // disc's ID (sys/boot.bin's first six bytes) checked once copied.
    private void importDisc(Uri tree) throws IOException {
        String root = DocumentsContract.getTreeDocumentId(tree);
        java.util.List<Entry> top = children(tree, root);
        if (child(top, "sys") == null && child(top, "DATA") != null) top = children(tree, child(top, "DATA").id);
        Entry sys = child(top, "sys"), files = child(top, "files");
        if (sys == null || files == null)
            throw new IOException("This folder doesn't hold sys and files. Choose the folder you extracted the disc into with Dolphin.");
        File temporary = new File(discFolder(this).getParentFile(), "disc.importing");
        delete(temporary);
        try {
            long copied = copyTree(tree, sys.id, new File(temporary, "sys"), 0);
            copyTree(tree, files.id, new File(temporary, "files"), copied);
            // The disc header: the game's ID at 0 (6 bytes), the disc's number at 6, its revision at 7.
            byte[] id = new byte[8];
            try (InputStream in = new FileInputStream(new File(temporary, "sys/boot.bin"))) {
                if (in.read(id) != id.length) throw new IOException("sys/boot.bin is too short.");
            } catch (java.io.FileNotFoundException e) {
                throw new IOException("This extracted disc has no sys/boot.bin: extract the entire disc with Dolphin again.");
            }
            String game = new String(id, 0, 6, StandardCharsets.US_ASCII);
            if (!game.equals("SOMP01") || id[7] != 0)
                throw new IOException("This is " + game + " revision " + id[7] + ". The app needs the Europe/Australia disc SOMP01, revision 0.");
            if (!new File(temporary, "sys/main.dol").isFile()) throw new IOException("This extracted disc has no sys/main.dol.");
            delete(discFolder(this));
            if (!temporary.renameTo(discFolder(this))) throw new IOException("The copy can't be put in place.");
        } catch (IOException e) {
            delete(temporary);
            throw e;
        }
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
                    DeviceBuild.importImage(this, () -> importDisc(uri));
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
                runOnUiThread(() -> { copying = false; update(); message("Could not complete the copy", text); });
            }
        }, "disc-copy").start();
    }
}
