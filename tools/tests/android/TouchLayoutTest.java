package io.github.qilin1066.beatthebeat;

// The Android overlay's pointer model (TouchLayout.java) on a desktop JVM:
// tools/tests/android_touch_test.py compiles and runs it (CTest, where a JDK
// is installed).
public final class TouchLayoutTest {
    static int checks;
    static void check(boolean value, String message) {
        ++checks;
        if (!value) throw new AssertionError(message);
    }
    static TouchLayout.Button button(TouchLayout l, int code) {
        for (TouchLayout.Button b : l.buttons) if (b.code == code) return b;
        throw new AssertionError("missing button " + code);
    }
    public static void main(String[] args) {
        TouchLayout l=new TouchLayout(1920,1080,3,40,0,0,24,100);
        l.mode(true,false);
        TouchLayout.Button a=l.a, b=l.b, both=l.both, up=button(l,TouchLayout.UP), plus=button(l,TouchLayout.PLUS);
        check(a.code == 0x0800 && b.code == 0x0400 && both.code == 0x0C00, "A, B and A+B are the Wii Remote's bits (input.hpp)");
        check(button(l,TouchLayout.DOWN).code == 0x0004 && button(l,TouchLayout.LEFT).code == 0x0001 && button(l,TouchLayout.RIGHT).code == 0x0002
              && up.code == 0x0008 && plus.code == 0x0010 && button(l,TouchLayout.MINUS).code == 0x1000 && button(l,TouchLayout.HOME).code == 0x8000,
              "the d-pad, -, HOME and + are the Wii Remote's bits (input.hpp)");
        for (TouchLayout.Button x : l.buttons)
            check((x.code & ~(0x0800|0x0400|0x0008|0x0004|0x0001|0x0002|0x0010|0x1000|0x8000)) == 0,
                  "no 1, 2 or other bits: the game doesn't use them");
        check(a.radius >= 2*up.radius && b.radius >= 2*up.radius, "A and B are the large buttons, for rhythm");
        check(a.x > l.both.x - 1 && a.y > both.y, "A+B sits above A");
        check(b.x < a.x && Math.abs(b.y-a.y) < a.radius, "B is across from A, for the other thumb");

        check(l.down(10,a.x,a.y) && l.held == 0x0800, "a tap on A holds A at once");
        check(l.down(11,b.x,b.y) && l.held == (0x0800|0x0400), "a second thumb on B holds both");
        l.up(10); check(l.held == 0x0400, "letting go of A keeps B");
        l.up(11); check(l.held == 0, "letting go of B holds nothing");
        check(l.down(12,both.x,both.y) && l.held == (0x0800|0x0400), "A+B holds both with one finger");
        l.up(12);
        check(l.down(13,a.x+a.radius*0.9f,a.y) && l.held == 0x0800, "A's edge still counts");
        l.move(13,a.x,a.y-a.radius*3); check(l.held == 0, "dragging off A releases it");
        l.move(13,a.x,a.y); check(l.held == 0x0800, "dragging back onto A holds it again");
        l.move(13,both.x,both.y); check(l.held == 0, "a finger only holds the button it landed on");
        l.up(13);
        check(l.down(20,up.x,up.y) && l.down(21,a.x,a.y) && l.held == (0x0008|0x0800), "a menu's arrow and A together");
        l.clear(); check(l.held == 0, "cancel/background cannot leave a button held");
        // (3 pixels a dp here.)
        check(l.down(30,a.x-a.radius-20,a.y) && l.held == 0x0800, "a thumb just beside A means A");
        l.move(30,a.x-a.radius-40,a.y); check(l.held == 0x0800, "and holds it while it only rolls off a little");
        l.move(30,a.x-a.radius-60,a.y); check(l.held == 0, "further off it lets go");
        l.move(30,a.x-a.radius-20,a.y); check(l.held == 0, "and its edge alone doesn't press again");
        l.move(30,a.x,a.y); check(l.held == 0x0800 && l.again == 0, "back on A does");
        check(l.down(31,a.x,a.y) && l.held == 0x0800 && l.again == 0x0800, "a second thumb on a held A is a press of its own");
        check(l.down(32,b.x,b.y) && l.again == 0, "B's first is not one again");
        l.clear();
        l.anywhere=true;
        check(l.down(33,500,540) && l.held == 0x0400, "anywhere: the left half is B");
        l.move(33,1500,540); check(l.held == 0x0400, "and stays it until the finger lifts");
        check(l.down(34,1200,540) && l.held == (0x0400|0x0800), "the right half is A");
        l.up(33); l.up(34);
        check(l.held == 0 && l.down(35,up.x,up.y) && l.held == 0x0008, "the buttons keep their own places");
        l.clear(); l.anywhere=false;

        l.mode(true,true); check(l.held == 0, "opening the settings menu lets go of everything");
        check(!l.down(1,a.x,a.y), "the overlay doesn't take taps meant for the settings menu, at A's place");
        check(!l.down(2,960,540), "nor in the open space");
        l.mode(true,false);
        check(!l.down(3,960,540), "taps between the buttons go on to the game's surface");
        l.mode(false,false);
        check(!l.down(4,a.x,a.y), "the launcher's switch turns the buttons off");

        for (int[] size : new int[][] {{1280,720,2},{1920,1080,3},{2560,1600,2},{800,480,1},{2400,1080,3},{3200,1440,4}}) for (int percent : new int[] {TouchLayout.SMALLEST,85,100,TouchLayout.LARGEST,500}) {
            float left=32, top=16, right=24, bottom=16;
            l=new TouchLayout(size[0],size[1],size[2],left,top,right,bottom,percent);
            for (TouchLayout.Button x : l.buttons) {
                check(x.x-x.radius >= left && x.x+x.radius <= size[0]-right && x.y-x.radius >= top && x.y+x.radius <= size[1]-bottom,
                      "buttons stay in the safe area");
                for (TouchLayout.Button y : l.buttons) if (x != y)
                    check(Math.hypot(x.x-y.x,x.y-y.y) > x.radius+y.radius,"button hit areas do not overlap");
                // GameActivity's Settings button: 96 x 48 dp, 8 dp down and 12 dp in from the top right.
                float d=size[2], sx0=size[0]-right-12*d-96*d, sy1=top+8*d+48*d;
                check(x.x+x.radius < sx0 || x.y-x.radius > sy1, "nothing lies under the Settings button");
            }
        }
        // Windows in dp: a phone halved side by side and upright, a small phone, half a tablet, a phone, a tablet. Every
        // button takes a thumb (48 dp), or what the player's own smaller size leaves of that.
        for (int[] window : new int[][] {{400,360},{360,800},{640,360},{600,900},{800,360},{1280,800}}) for (int percent : new int[] {70,100,120}) {
            float d=2.5f, w=window[0]*d, h=window[1]*d;
            l=new TouchLayout(w,h,d,0,0,0,0,percent);
            String where=" ("+window[0]+" x "+window[1]+" dp, "+percent+"%)";
            for (TouchLayout.Button x : l.buttons) {
                check(2*x.radius/d >= 48*Math.min(100,percent)/100f-0.01f, x.label+" is large enough for a thumb"+where);
                check(x.x-x.radius >= 0 && x.x+x.radius <= w && x.y-x.radius >= 0 && x.y+x.radius <= h, x.label+" stays in the window"+where);
                for (TouchLayout.Button y : l.buttons) if (x != y)
                    check(Math.hypot(x.x-y.x,x.y-y.y) > x.radius+y.radius, x.label+" and "+y.label+" are apart"+where);
                check(x.x+x.radius < w-108*d || x.y-x.radius > 56*d, x.label+" is clear of Settings"+where);
            }
            check(l.a.radius > button(l,TouchLayout.UP).radius && l.b.radius > button(l,TouchLayout.UP).radius, "A and B stay the largest"+where);
        }
        // A window too small for that still has them all inside and apart.
        l=new TouchLayout(600,300,2,0,0,0,0,100);
        for (TouchLayout.Button x : l.buttons) for (TouchLayout.Button y : l.buttons) if (x != y)
            check(Math.hypot(x.x-y.x,x.y-y.y) > x.radius+y.radius, "a tiny window's buttons are apart");
        // The player's own places: kept, used again at another size of screen, and never on top of each other.
        l=new TouchLayout(2400,1080,3,0,0,0,0,100);
        int bi=l.at(l.b.x,l.b.y);
        check(bi == 1 && l.at(1200,540) == -1, "the button under a finger");
        check(!l.changed && !l.put(bi,l.a.x,l.a.y) && !l.changed, "nothing moved: nothing to keep");
        check(l.put(bi,l.b.x+150,l.buttons[bi].y-60) && l.buttons[bi].x > l.b.x && l.changed, "B is moved");
        float bx=l.buttons[bi].x;
        check(!l.put(bi,l.a.x,l.a.y) && l.buttons[bi].x == bx, "not onto A: it stays where it was");
        check(!l.put(5,2400,0), "nor under Settings");
        check(l.put(4,-500,l.buttons[4].y) && l.buttons[4].x >= l.buttons[4].radius, "nor past the screen's side");
        String places=l.places();
        TouchLayout again=new TouchLayout(2400,1080,3,0,0,0,0,100,places);
        check(Math.abs(again.b.x-bx) < 1 && again.places().equals(places), "the places are used at the next start");
        TouchLayout larger=new TouchLayout(3200,1440,4,0,0,0,0,100,places);
        check(Math.abs(larger.b.x-bx*4/3) < 2, "and in proportion on another screen");
        TouchLayout designed=new TouchLayout(900,2000,2.5f,0,0,0,0,100), upright=new TouchLayout(900,2000,2.5f,0,0,0,0,100,places);
        for (int i=0; i < upright.buttons.length; ++i) for (int j=0; j < i; ++j)
            check(Math.hypot(upright.buttons[i].x-upright.buttons[j].x,upright.buttons[i].y-upright.buttons[j].y) > upright.buttons[i].radius+upright.buttons[j].radius,
                  "where they don't fit, the buttons are as designed");
        for (String bad : new String[] {"nonsense","1:2","2048:x:y",";;"}) {
            TouchLayout plain=new TouchLayout(900,2000,2.5f,0,0,0,0,100,bad);
            check(plain.a.x == designed.a.x && plain.b.y == designed.b.y, "places that don't read are left aside");
        }
        System.out.println("Touch layout: " + checks + " checks passed");
    }
}
