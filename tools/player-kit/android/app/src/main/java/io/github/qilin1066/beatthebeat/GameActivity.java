package io.github.qilin1066.beatthebeat;

import org.libsdl.app.SDLActivity;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.graphics.Insets;
import android.graphics.Color;
import android.content.res.ColorStateList;
import android.system.ErrnoException;
import android.system.Os;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.widget.Button;
import android.widget.RelativeLayout;
import java.io.File;

// The game: SDL's activity, which loads libmain.so (the runtime and the code
// lifted from the player's disc) and calls its SDL_main with the extracted
// disc's folder (recomp/runtime/run.cpp). Over it, the touch controls
// (TouchControls) and a Settings button, which opens the runtime's settings
// menu; the menu takes taps itself (SDL's touches as its mouse).
public final class GameActivity extends SDLActivity {
    // recomp/runtime/android_touch.cpp: the Wii Remote's buttons the fingers
    // hold, the launcher's touch setting, this activity in front or not, the
    // menu's state (bit 0: open or asked for) and the Settings button.
    static native void nativeTouch(int buttons);
    static native void nativeConfigure(boolean touch);
    static native void nativeResumed(boolean resumed);
    static native int nativeUiState();
    static native void nativeSettings();
    // Set on the intent RestartActivity starts the game with (OSRestart).
    static final String RESTARTED = "qilin.restarted";
    // OSRestart asked this many times in a row, each within a few seconds of the start before:
    // the game fails as it starts, and starting it again would go on for ever (as the desktop
    // launcher's guard).
    private static final int MOST_QUICK_RESTARTS = 3;
    private static final long QUICK_RESTART_MS = 5000;
    private long startedAt;
    private TouchControls controls;
    private Button settings;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final Runnable refresh = new Runnable() {
        @Override public void run() {
            if (controls == null || isFinishing()) return;
            boolean open = (nativeUiState() & 1) != 0;
            controls.setMenu(open);
            String caption=open ? "Close" : "Settings";
            if (!caption.contentEquals(settings.getText())) settings.setText(caption);
            handler.postDelayed(this,33);
        }
    };
    // The game's data folder (saves, settings, the log), in this app's
    // private files, before the game starts: settings.cpp's game_data_dir
    // takes BEATTHEBEAT_SAVE_DIR as it is. LauncherActivity reads the log there.
    static File dataFolder(android.content.Context c) { return new File(c.getFilesDir(), "qilin/beatthebeat"); }
    @Override protected void onCreate(Bundle state) {
        startedAt = android.os.SystemClock.elapsedRealtime();
        // Started from the start screen (not by a restart): the count of quick restarts begins again.
        if (!getIntent().getBooleanExtra(RESTARTED, false))
            getSharedPreferences("restart", MODE_PRIVATE).edit().putInt("quick", 0).commit();
        try {
            Os.setenv("BEATTHEBEAT_SAVE_DIR", dataFolder(this).getAbsolutePath(), true);
        } catch (ErrnoException e) {
            android.util.Log.w("BeatTheBeat", "The data folder can't be set: " + e);
        }
        super.onCreate(state);
        if (stale) {
            if (isTaskRoot()) startActivity(new android.content.Intent(this, LauncherActivity.class));
            finish();
            return;
        }
        if (mLayout == null) return;
        android.content.SharedPreferences chosen = getSharedPreferences("controls", MODE_PRIVATE);
        boolean enabled = chosen.getBoolean("touch", true);
        nativeConfigure(enabled);
        controls = new TouchControls(this, enabled, chosen.getInt("size", 100), chosen.getInt("opacity", 100));
        mLayout.addView(controls, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        float density=getResources().getDisplayMetrics().density;
        settings=new Button(this); settings.setText("Settings"); settings.setAllCaps(false); settings.setTextSize(12);
        settings.setFocusable(false); settings.setTextColor(Color.WHITE);
        settings.setBackgroundTintList(ColorStateList.valueOf(Color.argb(185,24,28,35)));
        RelativeLayout.LayoutParams position=new RelativeLayout.LayoutParams(Math.round(96*density),Math.round(48*density));
        position.addRule(RelativeLayout.ALIGN_PARENT_TOP); position.addRule(RelativeLayout.ALIGN_PARENT_RIGHT);
        position.topMargin=Math.round(8*density); position.rightMargin=Math.round(12*density);
        mLayout.addView(settings,position);
        settings.setOnClickListener(view -> { controls.release(); nativeSettings(); });
        settings.setOnApplyWindowInsetsListener((view,insets) -> {
            Insets safe=insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            RelativeLayout.LayoutParams p=(RelativeLayout.LayoutParams)view.getLayoutParams();
            p.topMargin=safe.top+Math.round(8*density); p.rightMargin=safe.right+Math.round(12*density);
            view.setLayoutParams(p); return insets;
        });
    }
    // Back (the navigation bar's, the edge swipe, a keyboard's) opens the settings menu, and closes it, as
    // Settings and the desktop's Esc do; the menu's "Quit the game" asks before ending it. SDL's surface
    // took it as a key the game doesn't use, so Back did nothing at all. A controller's own Back (its
    // Select) is still the controller's, and a mouse's back button SDL's.
    @Override public boolean dispatchKeyEvent(KeyEvent event) {
        if (controls != null && event.getAction() == KeyEvent.ACTION_DOWN && fromController(event.getSource())) controls.controllerUsed();
        if (controls != null && event.getKeyCode() == KeyEvent.KEYCODE_BACK
                && !org.libsdl.app.SDLControllerManager.isDeviceSDLJoystick(event.getDeviceId())
                && (event.getSource() & InputDevice.SOURCE_MOUSE) != InputDevice.SOURCE_MOUSE) {
            if (event.getAction() == KeyEvent.ACTION_UP && !event.isCanceled()) { controls.release(); nativeSettings(); }
            return true;
        }
        return super.dispatchKeyEvent(event);
    }
    // A controller's left stick or cross pad pushed well over (a resting stick's drift, a few hundredths,
    // isn't play): the touch controls step aside until the next touch (TouchControls.controllerUsed).
    private static final int[] CONTROLLER_AXES = { MotionEvent.AXIS_X, MotionEvent.AXIS_Y, MotionEvent.AXIS_HAT_X, MotionEvent.AXIS_HAT_Y };
    @Override public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (controls != null && event.getActionMasked() == MotionEvent.ACTION_MOVE && fromController(event.getSource()))
            for (int axis : CONTROLLER_AXES)
                if (Math.abs(event.getAxisValue(axis)) > 0.5f) { controls.controllerUsed(); break; }
        return super.dispatchGenericMotionEvent(event);
    }
    // A gamepad or a joystick (not a keyboard: a phone's own volume keys are one).
    private static boolean fromController(int source) {
        return (source & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
            || (source & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }
    @Override protected void onResume() {
        super.onResume();
        if (controls != null) { nativeResumed(true); handler.post(refresh); }
    }
    @Override protected void onPause() {
        handler.removeCallbacks(refresh);
        if (controls != null) { controls.release(); nativeResumed(false); }
        super.onPause();
    }
    @Override protected void onDestroy() {
        // SDL gives the game a second to end, and then its process is ended below: a save or the settings still being
        // written were cut off.
        Thread game = mSDLThread;
        if (game != null && game.isAlive()) {
            nativeSendQuit();
            try {
                game.join(5000);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
            }
        }
        super.onDestroy();
        if (isFinishing() && DeviceBuild.installed(this)) android.os.Process.killProcess(android.os.Process.myPid());
    }
    // Called by the runtime (recomp/runtime/restart.cpp) on its own thread when the game asks to
    // start again (OSRestart): 0 when RestartActivity will start it again once this process has
    // ended (the runtime ends it next), 1 when it restarted too often as it started, 2 when the
    // restart couldn't be asked for. The count is kept in a file: each start is a new process.
    int restartGame() {
        android.content.SharedPreferences restarts = getSharedPreferences("restart", MODE_PRIVATE);
        boolean quick = android.os.SystemClock.elapsedRealtime() - startedAt < QUICK_RESTART_MS;
        int count = quick ? restarts.getInt("quick", 0) + 1 : 0;
        if (count >= MOST_QUICK_RESTARTS) {
            restarts.edit().putInt("quick", 0).commit();
            return 1;
        }
        // commit, not apply: the process ends straight after this returns.
        if (!restarts.edit().putInt("quick", count).commit()) return 2;
        try {
            startActivity(new android.content.Intent(this, RestartActivity.class)
                .putExtra(RestartActivity.GAME_PID, android.os.Process.myPid())
                .addFlags(android.content.Intent.FLAG_ACTIVITY_NO_ANIMATION));
            return 0;
        } catch (RuntimeException e) {
            android.util.Log.w("BeatTheBeat", "The game can't be started again: " + e);
            return 2;
        }
    }
    @Override protected String[] getLibraries() { return new String[] { "main" }; }
    // Opened again from the recent apps after the game was removed, or after an update that needs a new build: there is
    // nothing to start, and the app's own screen says what to do.
    private boolean stale;

    @Override public void loadLibraries() {
        stale = !DeviceBuild.ready(this);
        if (stale) throw new UnsatisfiedLinkError("The game has to be built first.");  // (SDL starts nothing then)
        if (DeviceBuild.installed(this)) System.load(getMainSharedObject());
        else super.loadLibraries();
    }
    @Override protected String getMainSharedObject() {
        return DeviceBuild.installed(this) ? DeviceBuild.library(this).getAbsolutePath() : super.getMainSharedObject();
    }
    @Override protected String[] getArguments() {
        return new String[] { LauncherActivity.discFolder(this).getAbsolutePath() };
    }
}
