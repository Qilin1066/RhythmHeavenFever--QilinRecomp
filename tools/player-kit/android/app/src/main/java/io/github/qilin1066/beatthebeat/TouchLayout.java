package io.github.qilin1066.beatthebeat;

import java.util.HashMap;
import java.util.Map;

// The touch controls' geometry and multi-finger input, without Android:
// the desktop's JVM test (tools/tests/android/TouchLayoutTest.java) runs
// this same code. Each button holds Wii Remote buttons, the runtime's own
// bits (recomp/runtime/input.hpp), which GameActivity hands to the game as
// the finger lands (android_touch.hpp).
//
// Laid out for a rhythm game played with two thumbs: a large A at the
// bottom right and a large B at the bottom left, so both can be pressed
// together, and an A+B button above A for doing it with one thumb. The
// d-pad at the top left and the remote's -, HOME and + at the top are for
// the game's menus. Nothing is drawn where the Settings button sits (top
// right, GameActivity's).
final class TouchLayout {
    static final int A = 0x0800, B = 0x0400, PLUS = 0x0010, MINUS = 0x1000, HOME = 0x8000,
                     UP = 0x0008, DOWN = 0x0004, LEFT = 0x0001, RIGHT = 0x0002;
    static final class Button {
        final String label;
        final int code;
        final float x, y, radius;
        Button(String label, int code, float x, float y, float radius) {
            this.label = label; this.code = code; this.x = x; this.y = y; this.radius = radius;
        }
        boolean contains(float px, float py) { return away(px,py) <= 0; }
        // How far outside the button a point is (under 0: on it).
        float away(float px, float py) { return (float)Math.hypot(px-x,py-y)-radius; }
    }
    private static final class Pointer {
        final Button button;
        final boolean free;  // landed on no button (anywhere): the side's button for as long as it is down
        float x, y;
        boolean on = true;
        Pointer(Button button, boolean free, float x, float y) { this.button = button; this.free = free; this.x = x; this.y = y; }
    }
    // dp: a thumb that lands this far beside a button still means it, and one that rolls this far off it still holds
    // it. At the very edge a thumb's own tremble let go and pressed again, each a press in the song.
    private static final float NEAR = 10, ROLL = 16;
    final float scale;
    final Button a, b, both;
    final Button[] buttons;
    private final Map<Integer, Pointer> pointers = new HashMap<>();
    boolean menu, enabled;
    int held;
    int again;  // what the last finger to land pressed that another was holding already: a press of its own
    boolean anywhere;  // a finger on no button presses B on the left half of the screen, A on the right
    boolean changed;  // a button was put elsewhere (put)
    // The view's size and its safe insets (system bars, a camera's cut-out),
    // in pixels; density: pixels per dp. Designed on an 800 x 420 area and
    // scaled to the safe area, each part kept to its corner. size: the player's
    // own scale of the buttons, in percent (100: as designed).
    //
    // In half a phone's screen, or an upright one, that scale alone left
    // buttons of 20 dp, too small to hit: none is under 48 dp where they have
    // the room, and in a narrow window -, HOME and + go to the left, above the
    // arrows. Only where even that is too much are they smaller.
    static final int SMALLEST = 70, LARGEST = 120;
    private static final float THUMB = 24;  // dp: the least radius
    private final float density, left, top, right, bottom, width, height;
    TouchLayout(float width, float height, float density, float left, float top, float right, float bottom, int size) {
        this(width,height,density,left,top,right,bottom,size,"");
    }
    // moved: where the player put the buttons (places()). Used where all of them fit so (not in a window of quite
    // another shape: the buttons are where they were designed then).
    TouchLayout(float width, float height, float density, float left, float top, float right, float bottom, int size, String moved) {
        this.width = width; this.height = height; this.density = density;
        this.left = left; this.top = top; this.right = right; this.bottom = bottom;
        float chosen = Math.max(SMALLEST,Math.min(LARGEST,size))/100f;
        scale = Math.min(density*1.1f, Math.min((width-left-right)/800, (height-top-bottom)/420))*chosen;
        Button[] placed = null;
        for (int tenth = 10; tenth > 0 && placed == null; --tenth) {
            float least = THUMB*density*Math.min(1,chosen)*tenth/10;
            for (boolean narrow : new boolean[] {false,true}) {
                Button[] tried = place(least,narrow);
                if (placed == null && fits(tried)) placed = tried;
            }
        }
        Button[] own = moved(placed != null ? placed : place(0,false), moved);
        buttons = own != null ? own : placed != null ? placed : place(0,false);
        a = buttons[0]; b = buttons[1]; both = buttons[2];
    }
    // The buttons with none under `least` in radius; narrow: -, HOME and + above the arrows, not in the middle.
    private Button[] place(float least, boolean narrow) {
        float edge = height-bottom, margin = 20*scale;
        float ar = Math.max(78*scale,1.6f*least), br = Math.max(70*scale,1.6f*least), bothr = Math.max(36*scale,least),
              padr = Math.max(26*scale,least), small = Math.max(22*scale,least);
        float ax = width-right-margin-ar, ay = edge-margin-ar;
        float apart = Math.max(64*scale,2*small+8*scale), row = top+margin+small;
        float mid = narrow ? left+margin+small+apart : left+(width-left-right)/2;
        float pad = 2.2f*padr, cx = left+margin+pad+padr, cy = (narrow ? row+small : top)+margin+pad+padr;
        return new Button[] {
            new Button("A", A, ax, ay, ar),
            new Button("B", B, left+margin+br, edge-margin-br, br),
            new Button("A+B", A|B, ax, ay-ar-14*scale-bothr, bothr),
            new Button("▲", UP, cx, cy-pad, padr),
            new Button("▼", DOWN, cx, cy+pad, padr),
            new Button("◀", LEFT, cx-pad, cy, padr),
            new Button("▶", RIGHT, cx+pad, cy, padr),
            new Button("-", MINUS, mid-apart, row, small),
            new Button("HOME", HOME, mid, row, small),
            new Button("+", PLUS, mid+apart, row, small)
        };
    }
    // `designed` with the places of `moved`, or null if there are none or they don't fit here.
    private Button[] moved(Button[] designed, String moved) {
        if (moved == null || moved.isEmpty()) return null;
        Button[] out = designed.clone();
        try {
            for (String one : moved.split(";")) {
                String[] part = one.split(":");
                int code = Integer.parseInt(part[0]);
                float x = left+(width-left-right)*Integer.parseInt(part[1])/10000f, y = top+(height-top-bottom)*Integer.parseInt(part[2])/10000f;
                for (int i = 0; i < out.length; ++i)
                    if (out[i].code == code) out[i] = new Button(out[i].label,code,x,y,out[i].radius);
            }
        } catch (NumberFormatException | ArrayIndexOutOfBoundsException e) {
            return null;
        }
        return fits(out) ? out : null;
    }
    // Where the buttons are, for the next layout's `moved`: in ten thousandths of the safe area.
    String places() {
        StringBuilder out = new StringBuilder();
        for (Button b : buttons)
            out.append(out.length() > 0 ? ";" : "").append(b.code).append(':').append(Math.round((b.x-left)*10000/(width-left-right)))
                .append(':').append(Math.round((b.y-top)*10000/(height-top-bottom)));
        return out.toString();
    }
    // The button at x, y, or -1; and that one put elsewhere, if it is clear of the others and of Settings there.
    int at(float x, float y) {
        for (int i = buttons.length-1; i >= 0; --i) if (buttons[i].contains(x,y)) return i;
        return -1;
    }
    boolean put(int which, float x, float y) {
        Button was = buttons[which];
        buttons[which] = new Button(was.label,was.code,Math.max(left+was.radius,Math.min(width-right-was.radius,x)),
            Math.max(top+was.radius,Math.min(height-bottom-was.radius,y)),was.radius);
        if (fits(buttons)) return changed = true;
        buttons[which] = was;
        return false;
    }
    // Whether all are in the safe area, apart from each other and clear of GameActivity's Settings button
    // (96 x 48 dp, 8 dp down and 12 dp in from the top right).
    private boolean fits(Button[] placed) {
        float settings = width-right-108*density, under = top+56*density;
        for (int i = 0; i < placed.length; ++i) {
            Button x = placed[i];
            if (x.x-x.radius < left || x.x+x.radius > width-right || x.y-x.radius < top || x.y+x.radius > height-bottom) return false;
            if (x.x+x.radius >= settings && x.y-x.radius <= under) return false;
            for (int j = 0; j < i; ++j)
                if (Math.hypot(x.x-placed[j].x,x.y-placed[j].y) <= x.radius+placed[j].radius+2*density) return false;
        }
        return true;
    }
    // Touch controls on (the launcher's choice) and the settings menu shut:
    // the buttons take fingers. Any change lets go of everything held.
    void mode(boolean enabled, boolean menu) {
        if (this.enabled != enabled || this.menu != menu) clear();
        this.enabled = enabled; this.menu = menu;
    }
    // A finger landing: false if it isn't on a button, so it goes on to
    // what is under the overlay (the settings menu's surface).
    boolean down(int id, float x, float y) {
        Button found = null;
        again = 0;
        if (!enabled || menu) return false;
        float nearest = NEAR*density;
        for (Button button : buttons) if (button.away(x,y) <= nearest) { found = button; nearest = button.away(x,y); }
        boolean free = found == null && anywhere;
        if (free) found = x < width/2 ? b : a;
        if (found == null) return false;
        again = held & found.code;
        pointers.put(id,new Pointer(found,free,x,y)); sample(); return true;
    }
    // A finger moving: its button is held while it stays on it, and again
    // if it comes back (a finger only ever holds the button it landed on).
    void move(int id, float x, float y) {
        Pointer p = pointers.get(id);
        if (p != null) { p.x=x; p.y=y; sample(); }
    }
    void up(int id) {
        pointers.remove(id);
        sample();
    }
    void clear() { pointers.clear(); held=again=0; }
    private void sample() {
        held=0;
        for (Pointer p : pointers.values()) {
            p.on = p.free || p.button.away(p.x,p.y) <= (p.on ? ROLL*density : 0);
            if (p.on) held |= p.button.code;
        }
    }
}
