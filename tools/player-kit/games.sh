# The game's details for the packaging scripts (sourced), as Toy Commander's
# and Punch-Out's games.sh. Everything game-specific in a download comes from
# here: the README templates' @NAME@ places (fill) and kit/game.txt
# (write_game_txt), which is all the launcher knows about the game
# (tools/player-kit/launcher/ADOPTING.md).
#
# `game` is the per-user data folder's name, qilin/beatthebeat, which the
# game itself has used since v0.16.0 (settings.cpp's game_data_dir): the
# launcher's remembered folder and build cache sit beside the player's saves.
game=beatthebeat
REPO="Qilin1066/RhythmHeavenFever--QilinRecomp"
TITLE="Beat the Beat"; PACKAGE="RhythmHeavenFever--QilinRecomp"; EXE="BeatTheBeat.exe"; BOOT="main.dol"
# `build` is identify.cpp's downloads' name, which takes both releases (KnownBuild's `download`, builds.cpp).
BUILD_TITLE="Rhythm Heaven Fever"; PRODUCT="SOME01 or SOMP01"; DISC_VERSION="0"
RELEASE="the North American release (Rhythm Heaven Fever, disc SOME01) or the Europe/Australia one (Beat the Beat: Rhythm Paradise, disc SOMP01), revision 0"
STUDIO="Nintendo, Wii, 2012"
# The oldest macOS the Mac download is for (README-macos.txt.in names it too): its Info.plist
# says it to Finder, and check-macos.sh holds every part to it.
MACOS_MINIMUM=14.5
# The game's full name, for the READMEs' prose; TITLE ("Play Beat the Beat",
# the app, the menu entry) is short and holds nothing a file name can't.
FULL_TITLE="Rhythm Heaven Fever"
# Fills a template's @NAME@ places with the game's details.
fill() {
    sed -e "s|@GAME@|$game|g" -e "s|@FULL_TITLE@|$FULL_TITLE|g" -e "s|@TITLE@|$TITLE|g" -e "s|@PACKAGE@|$PACKAGE|g" -e "s|@EXE@|$EXE|g" \
        -e "s|@BOOT@|$BOOT|g" -e "s|@BUILD_TITLE@|$BUILD_TITLE|g" -e "s|@RELEASE@|$RELEASE|g" -e "s|@STUDIO@|$STUDIO|g" \
        -e "s|@REPO@|$REPO|g" "$1"
}
# Writes kit/game.txt, one name=value a line:
#   write_game_txt <file> <exe> <compiler> [<compiler_args>]
# with Windows line ends where GAME_TXT_CRLF=1. Every key is written, the
# launcher's defaults too, so the file says the whole story: the game's
# names, the data it builds from (an extracted disc's folder; `build` is
# the downloads' name for the known builds (builds.cpp), which `qilin identify --build`
# checks), how it is recompiled, what a compile needs, how the game starts
# (BeatTheBeat <folder>, qilin_run's command line), and where releases are
# published (tags vX.Y.Z).
#
# The steps (the same as building qilin_run by hand):
#   1. qilin symbols: the decomp's names (kit/rhf, CC0) ported to the
#      player's own main.dol, into work/pal_symbols.txt (derived from the
#      game, so made there and never shipped; port_symbols.py in C++);
#   2. qilin lift --runtime: main.dol to C++ in work/gen, the replaced
#      libraries calling the kit's native code by those names.
# Both write the same text every time for the same main.dol, so a second
# build recompiles nothing (qilin leaves unchanged files alone).
#
# compile_memory_mb: measured, not guessed. The largest of the 37 files
# qilin lift --runtime writes from the supported main.dol (lifted_003.cpp,
# 1.9 MB of C++) peaked at 420 MB (zig and its clang together) compiled with
# the kit's cxxflags and -march=native by zig 0.17.1's clang 22 on Windows
# x86-64 (2026-11-28; the next largest, also 1.9 MB, at 403 MB). 800 leaves
# about 90% for the other compilers (llvm-mingw's, Apple's), ARM64 and a
# larger file after a lifter change. The whole lift's output (gen/) is 32 MB.
#
# The Mac app's "Play on iPad" (launcher/ios_install.cpp) needs no keys of
# its own: it takes game (the iOS kit's libbeatthebeat_ios_kit.a, the bundle
# identifier), title, input and input_noun (the folder is copied as it is
# into the app's Documents, where recomp/runtime/ios.cpp finds it), the steps
# and compile_memory_mb from here, and the rest from ios-kit/build-flags.txt.
#
# old_files: none. These downloads are the project's first; before them
# install.cmd built the game into %LOCALAPPDATA%\Programs (with its own
# uninstaller), never into a download folder, so nothing of it is here.
write_game_txt() {
    {
        printf 'game=%s\ntitle=%s\nexe=%s\nboot=%s\n' "$game" "$TITLE" "$2" "$BOOT"
        # The game's own data folder variable (settings.cpp's game_data_dir reads it first): the launcher follows it.
        printf 'save_env=BEATTHEBEAT_SAVE_DIR\n'
        # The Wii's Reset ends the game with status 5 (restart.hpp), and the player's PNG textures are read from here.
        printf 'restarts=1\ntexture_packs=textures/load\n'
        printf 'build=%s\nproduct=%s\ndisc_version=%s\nrelease=%s\n' "$BUILD_TITLE" "$PRODUCT" "$DISC_VERSION" "$RELEASE"
        printf 'package=%s\nrepo=%s\nrelease_tag_prefix=v\nrelease_asset_prefix=%s-\n' "$PACKAGE" "$REPO" "$PACKAGE"
        printf 'input=folder\ninput_noun=disc\ndolphin_images=wbfs;iso;rvz;wia;gcz;ciso\nnative_images=rvz;wia\n'
        printf 'input_hint=Choose your disc image (.wbfs, .iso, .rvz, .wia, .gcz or .ciso), or the folder you extracted the disc into (the one holding sys and either files or root, or the DATA folder inside it), or sys/main.dol inside the extracted disc. Nothing is uploaded: an .rvz or .wia image is read by this download, the others by Dolphin\x27s disc tool, which it downloads once from dolphin-emu.org.\n'
        # The disc's sys folder or its main.dol, chosen or dropped, stands for the disc's folder (the launcher
        # refused them: "That's a file, not a folder"); ADOPTING.md's input_inside.
        printf 'input_inside=sys/main.dol\n'
        printf 'identify={qilin} identify {input} --json --build {game:build}\n'
        printf 'step.1={qilin} symbols {input}/sys/main.dol --decomp {kit}/rhf -o {work}/pal_symbols.txt\n'
        printf 'step.2={qilin} lift {input}/sys/main.dol --out {gen} --runtime --symbols {work}/pal_symbols.txt\n'
        printf 'compile_memory_mb=800\nbuild_space_mb=2048\ncache_mb=2048\nrun_args={input}\n'
        # "Save crash report" once the game stopped with an error, with its newest F9 capture (its data folder's).
        printf 'crash_report=1\ncrash_captures=captures\n'
        printf '# Nothing from before the launcher is in a download folder (install.cmd installed elsewhere).\n'
        printf 'old_files=\nold_input_file=\n'
        printf 'compiler=%s\n' "$3"
        if [ -n "${4:-}" ]; then printf 'compiler_args=%s\n' "$4"; fi
    } | if [ "${GAME_TXT_CRLF:-0}" = 1 ]; then sed 's/$/\r/'; else cat; fi > "$1"
}
