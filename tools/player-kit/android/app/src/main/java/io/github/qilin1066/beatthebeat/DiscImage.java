package io.github.qilin1066.beatthebeat;

import java.nio.charset.StandardCharsets;

// What the first bytes of a chosen file say about it, before gigabytes are copied (plain Java:
// tools/tests/android/DiscImageTest.java). The app's recompiler reads .rvz and .wia images by itself
// (qilin extract); the other formats keep a Wii disc encrypted, and it reads none of those.
final class DiscImage {
    static final int START = 0x60;             // the bytes `problem` needs
    private static final int DISC_HEADER = 0x58;  // where a WIA or RVZ keeps the disc's own header

    private DiscImage() {}

    // Why this file can't be taken, for the player, or null if it can.
    static String problem(byte[] start) {
        if (start.length < START) return "This file is too short to be a disc image.";
        boolean rvz = start[0] == 'R' && start[1] == 'V' && start[2] == 'Z' && start[3] == 1;
        boolean wia = start[0] == 'W' && start[1] == 'I' && start[2] == 'A' && start[3] == 1;
        if (!rvz && !wia)
            return "On the phone the app reads .rvz and .wia images only. Convert yours to .rvz in Dolphin on a computer (right-click the "
                + "game, Convert File), or choose the folder you extracted the disc into.";
        byte[] id = java.util.Arrays.copyOfRange(start, DISC_HEADER, DISC_HEADER + 8);
        return wrongGame(id);
    }

    // The disc header's first eight bytes: the game's ID (six), the disc's number and its revision. Null for
    // either release, revision 0.
    static String wrongGame(byte[] id) {
        String game = new String(id, 0, 6, StandardCharsets.US_ASCII);
        if ((game.equals("SOME01") || game.equals("SOMP01")) && id[7] == 0) return null;
        if (!game.matches("[A-Z0-9]{6}")) return "This isn't the disc of a Wii game.";
        return "This is " + game + " revision " + (id[7] & 0xff) + ". The app needs the North American disc SOME01 "
            + "(Rhythm Heaven Fever) or the Europe/Australia disc SOMP01 (Beat the Beat: Rhythm Paradise), revision 0.";
    }
}
