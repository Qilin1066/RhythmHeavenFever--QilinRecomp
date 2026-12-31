package io.github.qilin1066.beatthebeat;

// Another window keeps the focus and the game is played all the same: told once that it is in front.
final class PlayFocusTest {
    private static void check(boolean value, String message) {
        if (!value) throw new AssertionError(message);
    }

    public static void main(String[] args) {
        PlayFocus focus = new PlayFocus();
        check(!focus.input(), "in front from the start: nothing to tell");
        focus.system(false);
        check(focus.input() && !focus.input(), "a touch while a panel has the focus: told, once");
        focus.system(false);
        check(focus.input(), "the focus lost again: told again");
        focus.system(false);
        focus.system(true);
        check(!focus.input(), "Android gave the focus back itself");
        System.out.println("PlayFocusTest: passed");
    }
}
