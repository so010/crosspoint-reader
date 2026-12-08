#pragma once

// Log output on a TinyUSB CDC port of the ESP32-S3 USB-OTG controller, for X4 Pro
// units whose USB Serial/JTAG is fused off. Built only with CROSSPOINT_OTG_SERIAL_LOG;
// the port starts only when OTG_SERIAL_LOG_MARKER exists on the SD card.
// The SDK registers its MSC interface at static init, so the host sees the CDC port
// plus an empty drive, and USB Drive reports Connected at once: leave it by ejecting
// on the host. The OTG PHY stays selected across restarts until a power-on reset.

namespace otg_serial_log {

constexpr const char* OTG_SERIAL_LOG_MARKER = "/.crosspoint/otg_serial_log";

#if CROSSPOINT_OTG_SERIAL_LOG
// Copies log lines into a RAM history. No USB access, so it is safe first in setup().
void beginCapture();
// Starts the port when `allowed` and the marker exists; otherwise stops the capture.
// Call after Storage.begin(), with allowed=false in recovery mode.
bool begin(bool allowed);
// Soft-disconnects from the host before deep sleep.
void end();
#else
inline void beginCapture() {}
inline bool begin(bool) { return false; }
inline void end() {}
#endif

}  // namespace otg_serial_log
