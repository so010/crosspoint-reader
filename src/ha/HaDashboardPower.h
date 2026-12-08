#pragma once

// Power rules of the Home Assistant dashboard: awake on USB power; on battery,
// the normal auto-sleep timeout applies, the dashboard stays on screen with the
// sleep icon, and waking returns to it.
namespace ha {

#if CROSSPOINT_HA_DASHBOARD
// Set by the dashboard activity while it is in front.
void setDashboardOpen(bool open);
// Called first in enterDeepSleep(): remembers in RTC memory whether the dashboard was open.
void noteSleep();
// The sleep that is starting keeps the dashboard frame (set by noteSleep()).
bool sleepKeepsDashboard();
// True once after a deep-sleep wake from the dashboard; clears the flag.
bool takeWakeIntoDashboard();
#else
inline void noteSleep() {}
inline bool sleepKeepsDashboard() { return false; }
inline bool takeWakeIntoDashboard() { return false; }
#endif

}  // namespace ha
