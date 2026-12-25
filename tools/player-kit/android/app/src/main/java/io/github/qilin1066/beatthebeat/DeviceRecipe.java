package io.github.qilin1066.beatthebeat;

import android.content.Context;
import java.io.File;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;

final class DeviceRecipe {
    private DeviceRecipe() {}

    static File input(Context context) { return LauncherActivity.discFolder(context); }
    static File identityFile(Context context) { return new File(input(context), "sys/main.dol"); }
    static List<String> compilerFlags() { return List.of("-DQILIN_APPROX_ESTIMATES", "-fno-fast-math"); }

    static void checkDisc(Context context, Path work, File disc) throws IOException, InterruptedException {
        DeviceBuild.runAgain(context, work, "Disc check", List.of(DeviceBuild.tool(context, "qilin_lift").getPath(),
            "identify", disc.getPath(), "--json", "--build", "Rhythm Heaven Fever"), () -> {});
    }

    static void generate(Context context, File disc, Path kit, Path stage, Path output)
            throws IOException, InterruptedException {
        String qilin = DeviceBuild.tool(context, "qilin_lift").getPath();
        String dol = new File(disc, "sys/main.dol").getPath();
        String symbols = stage.resolve("pal_symbols.txt").toString();
        DeviceBuild.runAgain(context, stage, "Game symbols", List.of(qilin, "symbols", dol, "--decomp",
            kit.resolve("rhf").toString(), "-o", symbols), () -> Files.deleteIfExists(stage.resolve("pal_symbols.txt")));
        DeviceBuild.runAgain(context, stage, "Game recompiler", List.of(qilin, "lift", dol,
            "--out", output.toString(), "--runtime", "--symbols", symbols), () -> DeviceBuild.emptyFolder(output));
    }

    // DeviceBuild.selfTest's game: a main.dol of one function (li r3,0; blr), recompiled as a
    // build recompiles the game, into output.
    static void selfTest(Context context, Path stage, Path output) throws IOException, InterruptedException {
        ByteBuffer dol = ByteBuffer.allocate(0x120);  // big-endian, as the Wii's
        dol.putInt(0x00, 0x100);         // text section 0: its place in the file,
        dol.putInt(0x48, 0x80004000);    // its address
        dol.putInt(0x90, 0x20);          // and size
        dol.putInt(0xE0, 0x80004000);    // the entry point
        dol.putInt(0x100, 0x38600000);   // li r3,0
        dol.putInt(0x104, 0x4E800020);   // blr
        for (int at = 0x108; at < 0x120; at += 4) dol.putInt(at, 0x60000000);  // nop
        Path program = stage.resolve("main.dol");
        Files.write(program, dol.array());
        String qilin = DeviceBuild.tool(context, "qilin_lift").getPath();
        DeviceBuild.run(context, stage, "Self-test recompiler", List.of(qilin, "lift", program.toString(),
            "--out", output.toString()));
        // What `lift --runtime` adds for the game's libraries (natives.cpp, symbols.cpp), empty here,
        // as tools/player-kit/link_check.cpp has them.
        Files.write(output.resolve("selftest_natives.cpp"), String.join("\n",
            "#include \"native.hpp\"",
            "namespace qilin::rt {",
            "extern const NativeEntry g_natives[] = {{0, nullptr, nullptr}};",
            "extern const size_t g_native_count = 0;",
            "extern const Symbol g_symbols[] = {{0, nullptr}};",
            "extern const size_t g_symbol_count = 0;",
            "}", "").getBytes(StandardCharsets.UTF_8));
    }
}
