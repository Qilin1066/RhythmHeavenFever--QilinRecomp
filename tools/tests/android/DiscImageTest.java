package io.github.qilin1066.beatthebeat;

import java.nio.charset.StandardCharsets;

// What the app says about a chosen disc image from its first bytes (DiscImage), on a desktop JVM.
public final class DiscImageTest {
    private static int checks;

    private static void check(boolean condition, String what) {
        ++checks;
        if (!condition) throw new AssertionError(what);
    }

    private static byte[] image(String magic, String game, int revision) {
        byte[] start = new byte[DiscImage.START];
        System.arraycopy(magic.getBytes(StandardCharsets.US_ASCII), 0, start, 0, 3);
        start[3] = 1;
        System.arraycopy(game.getBytes(StandardCharsets.US_ASCII), 0, start, 0x58, 6);
        start[0x5F] = (byte) revision;
        return start;
    }

    public static void main(String[] args) {
        check(DiscImage.problem(image("RVZ", "SOME01", 0)) == null, "the American disc as RVZ");
        check(DiscImage.problem(image("WIA", "SOMP01", 0)) == null, "the European disc as WIA");
        check(DiscImage.problem(image("RVZ", "SOMP01", 1)).contains("revision 1"), "another revision");
        check(DiscImage.problem(image("RVZ", "SOMJ01", 0)).contains("SOMJ01"), "the Japanese disc");
        check(DiscImage.problem(image("RVZ", "\0\0\0\0\0\0", 0)).contains("isn't the disc"), "no game");
        check(DiscImage.problem(image("CIS", "SOMP01", 0)).contains(".rvz"), "a format it doesn't read");
        check(DiscImage.problem(new byte[10]).contains("too short"), "a short file");
        System.out.println("DiscImage: " + checks + " checks passed");
    }
}
