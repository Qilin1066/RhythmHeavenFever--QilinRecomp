package io.github.qilin1066.beatthebeat;

// Whether the game has been told that it is in front. Another window can keep Android's focus while the player
// plays (a handheld's floating panel, a chat bubble, the other half of a split screen): the game stood still for as
// long. What a player does reaches a window only when it is meant for it, so a touch or a press that arrives puts
// the game in front again. As Mario Kart: Double Dash!! QilinRecomp's. Without Android (PlayFocusTest).
final class PlayFocus {
    private boolean told = true;
    void system(boolean has) { told = has; }
    // A touch or a press came: true if the game must be told that it is in front.
    boolean input() {
        if (told) return false;
        return told = true;
    }
}
