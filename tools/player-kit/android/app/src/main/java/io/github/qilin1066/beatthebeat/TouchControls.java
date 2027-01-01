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
    private final int size, opacity;  // percent: the start screen's
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private Insets safe = Insets.NONE;
    private TouchLayout layout;
    private boolean menu;
    // A controller is in use: nothing is drawn over the picture until the next touch.
    private boolean idle;
    private final String places;  // where the player put the buttons (TouchLayout.places)
    private final boolean feel;   // a short tick of the phone at each press
    // The buttons being put elsewhere (TouchLayoutActivity), the one under the finger, and what a finger's drag began with.
    private final boolean moving;
    private final boolean anywhere;  // (TouchLayout.anywhere)
    private int dragged = -1;
    private float grabX, grabY;
    TouchControls(Context context, boolean enabled, int size, int opacity, String places, boolean feel, boolean moving, boolean anywhere) {
        super(context); this.enabled=enabled; this.size=size; this.opacity=opacity; this.places=places; this.feel=feel; this.moving=moving; this.anywhere=anywhere;
        setContentDescription("Wii Remote buttons for the game");
        setFocusable(false);
        setVisibility(enabled ? VISIBLE : INVISIBLE);
    }
    private void rebuild() {
        release();
        if (getWidth() <= 0 || getHeight() <= 0) return;
        layout = new TouchLayout(getWidth(),getHeight(),getResources().getDisplayMetrics().density,safe.left,safe.top,safe.right,safe.bottom,size,places);
        layout.anywhere=anywhere;
        layout.mode(enabled,menu);
    }
    // A controller in use: the overlay steps aside, unless a finger is on it now.
    void controllerUsed() {
        if (idle || !enabled || (layout != null && layout.held != 0)) return;
        idle=true; invalidate();
    }
    // A colour as designed, less visible at an opacity under 100 percent.
    private int shade(int alpha, int red, int green, int blue) { return Color.argb(alpha*opacity/100,red,green,blue); }
    @Override public WindowInsets onApplyWindowInsets(WindowInsets insets) {
        safe=insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
        rebuild(); return super.onApplyWindowInsets(insets);
    }
    @Override protected void onSizeChanged(int w, int h, int oldw, int oldh) { super.onSizeChanged(w,h,oldw,oldh); rebuild(); }
    void release() { if (layout != null) layout.clear(); if (!moving) GameActivity.nativeTouch(0); invalidate(); }
    // Where the buttons are now (TouchLayoutActivity keeps it).
    String places() { return layout == null ? places : layout.places(); }
    boolean changed() { return layout != null && layout.changed; }
    // A finger puts a button elsewhere: it follows where there is room, and stays at the last such place.
    private boolean move(MotionEvent event) {
        float x=event.getX(), y=event.getY();
        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                dragged=layout.at(x,y);
                if (dragged >= 0) { grabX=layout.buttons[dragged].x-x; grabY=layout.buttons[dragged].y-y; }
                break;
            case MotionEvent.ACTION_MOVE: if (dragged >= 0) layout.put(dragged,x+grabX,y+grabY); break;
            case MotionEvent.ACTION_UP: performClick(); dragged=-1; break;
            case MotionEvent.ACTION_CANCEL: dragged=-1; break;
            default: break;
        }
        invalidate(); return true;
    }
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
        if (moving) return move(event);
        int before=layout.held;
        layout.again=0;
        int action=event.getActionMasked(), at=event.getActionIndex();
        if (idle && action == MotionEvent.ACTION_DOWN) { idle=false; invalidate(); }  // (and the touch is taken as ever)
        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
            if (!layout.down(event.getPointerId(at),event.getX(at),event.getY(at)) && action == MotionEvent.ACTION_DOWN) return false;
        } else if (action == MotionEvent.ACTION_MOVE) {
            for (int i=0;i<event.getPointerCount();++i) layout.move(event.getPointerId(i),event.getX(i),event.getY(i));
        } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP) {
            layout.move(event.getPointerId(at),event.getX(at),event.getY(at));
            layout.up(event.getPointerId(at));
            if (action == MotionEvent.ACTION_UP) performClick();
        } else if (action == MotionEvent.ACTION_CANCEL) layout.clear();
        // (A second thumb on a button the first still holds is a press too: let go of for the game, and pressed again.)
        if (layout.again != 0) GameActivity.nativeTouch(before & ~layout.again);
        GameActivity.nativeTouch(layout.held);
        // (After the game has it: the tick never holds the press back.)
        if (feel && ((layout.held & ~before) != 0 || layout.again != 0)) performHapticFeedback(android.view.HapticFeedbackConstants.KEYBOARD_TAP);
        invalidate(); return true;
    }
    @Override public boolean performClick() { super.performClick(); return true; }
    // The buttons' labels in the player's language, looked up once each.
    private final java.util.Map<String, String> words = new java.util.HashMap<>();
    private String word(String label) { return words.computeIfAbsent(label, text -> Say.it(getContext(), text)); }
    private void button(Canvas canvas, TouchLayout.Button b, boolean pressed) {
        String label = word(b.label);
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(pressed ? shade(215,70,145,110) : b.code == TouchLayout.A ? shade(170,35,60,120) : shade(145,24,28,35));
        canvas.drawCircle(b.x,b.y,b.radius,paint);
        paint.setStyle(Paint.Style.STROKE); paint.setStrokeWidth(1.5f*layout.scale); paint.setColor(shade(210,240,240,245));
        canvas.drawCircle(b.x,b.y,b.radius,paint);
        paint.setStyle(Paint.Style.FILL); paint.setTextAlign(Paint.Align.CENTER); paint.setTextSize(b.radius*.6f);
        float width=paint.measureText(label);
        if (width > b.radius*1.5f) paint.setTextSize(paint.getTextSize()*b.radius*1.5f/width);
        canvas.drawText(label,b.x,b.y-(paint.ascent()+paint.descent())/2,paint);
    }
    @Override protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        if (layout == null || !enabled || layout.menu || idle) return;
        for (TouchLayout.Button b : layout.buttons) button(canvas,b,moving ? dragged >= 0 && layout.buttons[dragged] == b : (layout.held & b.code) == b.code);
    }
    @Override protected void onDetachedFromWindow() { release(); super.onDetachedFromWindow(); }
}
