# The experimental Android kit's CMake side (ARM64; Mario Kart: Double Dash!!
# QilinRecomp's, for this runtime): included from CMakeLists.txt when the
# NDK's toolchain file sets ANDROID. tools/player-kit/package-android.py lays
# the kit out, and the player's PC builds the app from it
# (tools/player-kit/android/build-apk.py).
#
# The kit holds no lifted code. Its one archive, the runtime (linked whole:
# its native functions register from static initialisers) with what it
# links (the DOL loader, Dear ImGui, SDL3), is linked whole into the app's
# one shared library, libmain.so, with the code the player's PC lifts from
# their own main.dol: whole, so SDL's JNI entry points and SDL_main are kept
# too, and the Java activity loads that single library.
#   lib/libbeatthebeat_android_kit.a
function(qilin_player_kit_android)
    if(NOT TARGET SDL3-static)
        message(FATAL_ERROR "the Android kit needs SDL3 built statically (it is fetched: no system SDL3)")
    endif()
    set(archive "${CMAKE_BINARY_DIR}/android-kit/lib/libbeatthebeat_android_kit.a")
    set(mri "CREATE \"${archive}\"\n")
    foreach(library IN LISTS kit_whole kit_libraries)
        string(APPEND mri "ADDLIB \"$<TARGET_FILE:${library}>\"\n")
    endforeach()
    string(APPEND mri "SAVE\nEND\n")
    file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/android-kit/merge.mri" CONTENT "${mri}")
    add_custom_command(OUTPUT "${archive}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_BINARY_DIR}/android-kit/lib"
        COMMAND "${CMAKE_COMMAND}" "-DAR=${CMAKE_AR}" "-DMRI=${CMAKE_BINARY_DIR}/android-kit/merge.mri"
                "-DOUT=${archive}" -P "${CMAKE_SOURCE_DIR}/tools/player-kit/merge.cmake"
        DEPENDS ${kit_whole} ${kit_libraries} "${CMAKE_BINARY_DIR}/android-kit/merge.mri"
        COMMENT "Merging the Android kit's libraries" VERBATIM)
    add_custom_target(beatthebeat_android_kit ALL DEPENDS "${archive}")
    # Linked as the app links it, with stand-ins for the lifted code
    # (link_check.cpp): no symbol may be left undefined, and every segment
    # is aligned for 16 KB pages, which newer devices use.
    add_library(beatthebeat_android_link_check SHARED tools/player-kit/link_check.cpp)
    target_include_directories(beatthebeat_android_link_check PRIVATE recomp/runtime)
    target_link_libraries(beatthebeat_android_link_check PRIVATE "-Wl,--whole-archive" "${archive}" "-Wl,--no-whole-archive"
                          SDL3::SDL3-static)
    target_link_options(beatthebeat_android_link_check PRIVATE -Wl,--no-undefined -Wl,-z,max-page-size=16384)
    add_dependencies(beatthebeat_android_link_check beatthebeat_android_kit)
endfunction()
