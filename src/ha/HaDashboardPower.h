#pragma once

#include <cstdint>

// Power rules of the Home Assistant screens (the dashboard and HA Remote):
// awake on USB power; on battery, the normal auto-sleep timeout applies, the
// screen stays on the display with the sleep icon, and waking returns to it.
namespace ha {

enum class Screen : uint8_t { None, Dashboard, Remote };

#if CROSSPOINT_HA_DASHBOARD
// Set by a Home Assistant screen while it is in front.
void setOpenScreen(Screen screen);
// Called first in enterDeepSleep(): remembers in RTC memory which screen was open.
void noteSleep();
// The sleep that is starting keeps the screen's frame (set by noteSleep()).
bool sleepKeepsScreen();
// The screen to open after a deep-sleep wake, once; clears the note.
Screen takeWakeScreen();
#else
inline void noteSleep() {}
inline bool sleepKeepsScreen() { return false; }
inline Screen takeWakeScreen() { return Screen::None; }
#endif

}  // namespace ha
