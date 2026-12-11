package io.github.qilin1066.beatthebeat;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Insets;
import android.graphics.Paint;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowInsets;

// The touch controls over the game (TouchLayout's buttons, drawn). A touch
// goes to the game from here, in onTouchEvent, as the finger lands or lifts:
// GameActivity.nativeTouch stores the Wii Remote's buttons where the
// remote's next report reads them (android_touch.hpp), so drawing them
// again never holds the input back.
final class TouchControls extends View {
    private final boolean enabled;
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private Insets safe = Insets.NONE;
    private TouchLayout layout;
    private boolean menu;
    TouchControls(Context context, boolean enabled) {
        super(context); this.enabled=enabled;
        setContentDescription("Wii Remote buttons for the game");
        setFocusable(false);
        setVisibility(enabled ? VISIBLE : INVISIBLE);
    }
    private void rebuild() {
        release();
        if (getWidth() <= 0 || getHeight() <= 0) return;
        layout = new TouchLayout(getWidth(),getHeight(),getResources().getDisplayMetrics().density,safe.left,safe.top,safe.right,safe.bottom);
        layout.mode(enabled,menu);
    }
    @Override public WindowInsets onApplyWindowInsets(WindowInsets insets) {
        safe=insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
        rebuild(); return super.onApplyWindowInsets(insets);
    }
    @Override protected void onSizeChanged(int w, int h, int oldw, int oldh) { super.onSizeChanged(w,h,oldw,oldh); rebuild(); }
    void release() { if (layout != null) layout.clear(); GameActivity.nativeTouch(0); invalidate(); }
    // The settings menu open or not (GameActivity asks the game 30 times a second).
    void setMenu(boolean open) {
        if (menu == open) return;
        menu=open; release();
        // Invisible, the overlay lets every new finger reach the menu's
        // surface (SDL's touches, the menu's mouse) while it is open.
        setVisibility(enabled && !open ? VISIBLE : INVISIBLE);
        if (layout != null) layout.mode(enabled,open);
    }
    @Override public boolean onTouchEvent(MotionEvent event) {
        if (layout == null) return false;
        int action=event.getActionMasked(), at=event.getActionIndex();
        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
            if (!layout.down(event.getPointerId(at),event.getX(at),event.getY(at)) && action == MotionEvent.ACTION_DOWN) return false;
        } else if (action == MotionEvent.ACTION_MOVE) {
            for (int i=0;i<event.getPointerCount();++i) layout.move(event.getPointerId(i),event.getX(i),event.getY(i));
        } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP) {
            layout.move(event.getPointerId(at),event.getX(at),event.getY(at));
            layout.up(event.getPointerId(at));
            if (action == MotionEvent.ACTION_UP) performClick();
        } else if (action == MotionEvent.ACTION_CANCEL) layout.clear();
        GameActivity.nativeTouch(layout.held); invalidate(); return true;
    }
    @Override public boolean performClick() { super.performClick(); return true; }
    private void button(Canvas canvas, TouchLayout.Button b, boolean pressed) {
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(pressed ? Color.argb(215,70,145,110) : b.code == TouchLayout.A ? Color.argb(170,35,60,120) : Color.argb(145,24,28,35));
        canvas.drawCircle(b.x,b.y,b.radius,paint);
        paint.setStyle(Paint.Style.STROKE); paint.setStrokeWidth(1.5f*layout.scale); paint.setColor(Color.argb(210,240,240,245));
        canvas.drawCircle(b.x,b.y,b.radius,paint);
        paint.setStyle(Paint.Style.FILL); paint.setTextAlign(Paint.Align.CENTER); paint.setTextSize(b.radius*.6f);
        float width=paint.measureText(b.label);
        if (width > b.radius*1.5f) paint.setTextSize(paint.getTextSize()*b.radius*1.5f/width);
        canvas.drawText(b.label,b.x,b.y-(paint.ascent()+paint.descent())/2,paint);
    }
    @Override protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        if (layout == null || !enabled || layout.menu) return;
        for (TouchLayout.Button b : layout.buttons) button(canvas,b,(layout.held & b.code) == b.code);
    }
    @Override protected void onDetachedFromWindow() { release(); super.onDetachedFromWindow(); }
}
