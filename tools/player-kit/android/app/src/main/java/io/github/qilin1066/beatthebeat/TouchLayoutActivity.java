package io.github.qilin1066.beatthebeat;

import android.app.Activity;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.os.Bundle;
import android.view.Gravity;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

// The buttons on the screen put where the player wants them, without the game: dragged with a finger, on a screen as the
// game has it. Done and Back keep the places.
public final class TouchLayoutActivity extends Activity {
    private TouchControls controls;
    private SharedPreferences chosen;
    private boolean asDesigned;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().getAttributes().layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
        getWindow().setDecorFitsSystemWindows(false);
        chosen = getSharedPreferences("controls", MODE_PRIVATE);
        FrameLayout view = new FrameLayout(this);
        view.setBackgroundColor(Color.rgb(40, 44, 52));
        controls = new TouchControls(this, true, chosen.getInt("size", 100), 100, chosen.getString("places", ""), false, true, false);
        view.addView(controls, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        LinearLayout middle = new LinearLayout(this);
        middle.setOrientation(LinearLayout.VERTICAL);
        middle.setGravity(Gravity.CENTER_HORIZONTAL);
        TextView help = new TextView(this);
        help.setText(Say.it(this, "Drag the buttons to where your thumbs are."));
        help.setTextColor(Color.WHITE);
        middle.addView(help);
        Button done = new Button(this), back = new Button(this);
        done.setText(Say.it(this, "Done")); done.setAllCaps(false);
        done.setOnClickListener(v -> finish());
        back.setText(Say.it(this, "Back to their places")); back.setAllCaps(false);
        back.setOnClickListener(v -> { asDesigned = true; chosen.edit().remove("places").apply(); recreate(); });
        middle.addView(done); middle.addView(back);
        view.addView(middle, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER));
        setContentView(view);
        WindowInsetsController bars = view.getWindowInsetsController();
        if (bars == null) return;
        bars.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        bars.hide(WindowInsets.Type.systemBars());
    }

    @Override protected void onPause() {
        // (Only looked at: nothing is kept, or the places as designed here would hold at another size of the buttons, and
        // take the place of the player's own in a window those don't fit.)
        if (!asDesigned && controls.changed()) chosen.edit().putString("places", controls.places()).apply();
        super.onPause();
    }
}
