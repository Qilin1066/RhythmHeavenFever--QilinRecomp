// What a phone or tablet says of itself, its heat and its battery saver, and its own motor for touch play. Elsewhere
// nothing. As Mario Kart: Double Dash!! QilinRecomp's. Runtime code: no std::format.
#pragma once

namespace qilin::rt::phone {

// Hot from Android's "severe" on (3 of its 0-6: the clocks are being taken down), until it is "light" again (under 2):
// not to and fro at the edge.
constexpr bool hot_after(bool hot, int status) { return hot ? status >= 2 : status >= 3; }

#if defined(QILIN_ANDROID) || defined(QILIN_IOS)
// The main thread, at most once a second: looks at the heat. True when it became hot, or cool again.
bool look();
void set_saving(bool on);  // the battery saver (any thread)
// Hot, or saving its battery: the picture's extra passes (SMAA, FSR) are left out. The game, its sound and its timing
// are the same.
bool sparing();
#else
inline bool look() { return false; }
inline bool sparing() { return false; }
#endif

#if defined(QILIN_ANDROID)
// The phone's own motor (the main thread, each pass; `strength` 0-100).
void rumble(bool on, unsigned strength);
#endif

}  // namespace qilin::rt::phone
