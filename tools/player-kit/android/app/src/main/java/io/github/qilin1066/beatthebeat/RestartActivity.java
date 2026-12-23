package io.github.qilin1066.beatthebeat;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.os.SystemClock;
import java.io.File;

// OSRestart (the HOME Menu's Reset) on Android: the game's process can't start
// itself again, and the runtime ends it (recomp/runtime/restart.cpp). This
// activity runs in a process of its own (":restart", the manifest), so it
// outlives the game's: it waits for that process to be gone, so the new game
// isn't handed to the one that is ending, then starts the game again and ends.
public final class RestartActivity extends Activity {
    static final String GAME_PID = "qilin.restart.pid";
    // Longest wait for the old process; it normally ends within a few milliseconds.
    private static final long WAIT_MS = 10000;
    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        // It keeps itself through a rotation (the manifest's configChanges): recreated, the
        // waiting thread's activity was destroyed and never started the game, and the new one
        // finished at once, ending this process with the wait. Recreated anyway, it waits again.
        final int pid = getIntent().getIntExtra(GAME_PID, 0);
        new Thread(() -> {
            final long until = SystemClock.uptimeMillis() + WAIT_MS;
            // Same app, same user: its /proc entry is visible until the process is reaped.
            while (pid > 0 && new File("/proc/" + pid).exists() && SystemClock.uptimeMillis() < until) SystemClock.sleep(20);
            // The system notes the death a moment after the process goes.
            SystemClock.sleep(200);
            runOnUiThread(() -> {
                if (!isDestroyed()) {
                    startActivity(new Intent(this, GameActivity.class).putExtra(GameActivity.RESTARTED, true));
                    overridePendingTransition(0, 0);
                }
                finish();
            });
        }, "restart").start();
    }
    @Override protected void onDestroy() {
        super.onDestroy();
        // Nothing else lives in this process: it ends with the activity rather than stay cached.
        if (isFinishing()) android.os.Process.killProcess(android.os.Process.myPid());
    }
}
