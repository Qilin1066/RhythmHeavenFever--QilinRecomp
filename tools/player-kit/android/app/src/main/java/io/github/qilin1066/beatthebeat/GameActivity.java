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
        try {
            Os.setenv("BEATTHEBEAT_SAVE_DIR", dataFolder(this).getAbsolutePath(), true);
        } catch (ErrnoException e) {
            android.util.Log.w("BeatTheBeat", "The data folder can't be set: " + e);
        }
        super.onCreate(state);
        if (mLayout == null) return;
        boolean enabled = getSharedPreferences("controls", MODE_PRIVATE).getBoolean("touch", true);
        nativeConfigure(enabled);
        controls = new TouchControls(this, enabled);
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
        super.onDestroy();
        if (isFinishing() && DeviceBuild.installed(this)) android.os.Process.killProcess(android.os.Process.myPid());
    }
    @Override protected String[] getLibraries() { return new String[] { "main" }; }
    @Override public void loadLibraries() {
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
