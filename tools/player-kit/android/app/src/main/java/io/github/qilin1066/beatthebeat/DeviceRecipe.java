package io.github.qilin1066.beatthebeat;

import android.content.Context;
import java.io.File;
import java.io.IOException;
import java.nio.file.Path;
import java.util.List;

final class DeviceRecipe {
    private DeviceRecipe() {}

    static File input(Context context) { return LauncherActivity.discFolder(context); }
    static File identityFile(Context context) { return new File(input(context), "sys/main.dol"); }
    static List<String> compilerFlags() { return List.of("-DQILIN_APPROX_ESTIMATES", "-fno-fast-math"); }

    static void checkDisc(Context context, Path work, File disc) throws IOException, InterruptedException {
        DeviceBuild.run(context, work, "Disc check", List.of(DeviceBuild.tool(context, "qilin_lift").getPath(),
            "identify", disc.getPath(), "--json", "--build", "Beat the Beat: Rhythm Paradise (Europe, Australia)"));
    }

    static void generate(Context context, File disc, Path kit, Path stage, Path output)
            throws IOException, InterruptedException {
        String qilin = DeviceBuild.tool(context, "qilin_lift").getPath();
        String dol = new File(disc, "sys/main.dol").getPath();
        String symbols = stage.resolve("pal_symbols.txt").toString();
        DeviceBuild.run(context, stage, "Game symbols", List.of(qilin, "symbols", dol, "--decomp",
            kit.resolve("rhf").toString(), "-o", symbols));
        DeviceBuild.run(context, stage, "Game recompiler", List.of(qilin, "lift", dol,
            "--out", output.toString(), "--runtime", "--symbols", symbols));
    }
}
