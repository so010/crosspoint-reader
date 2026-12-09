#pragma once

#include <HalMemory.h>
#include <WiFiClient.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "HaConfig.h"
#include "VncProtocol.h"

namespace ha {

// One VNC session for HA Remote, run on the main task through loop(). Keeps a
// gray copy of the server screen, asks for changes at most once a second (right
// away for a few seconds after a tap or scroll), sends taps and scrolls, and
// reconnects after a lost connection. A connection attempt blocks the loop for
// up to a few seconds.
class VncClient {
 public:
  enum class State : uint8_t {
    Connecting,  // connecting, waiting for the first screen, or waiting to retry
    Live,        // the screen copy is complete and kept up to date
    Stopped,     // see problem(); nothing retries
  };

  enum class Problem : uint8_t { None, NotVnc, Refused, NeedsPassword, Unsupported, AuthFailed, TooLarge, NoMemory };

  VncClient() = default;
  ~VncClient() { end(); }
  VncClient(const VncClient&) = delete;
  VncClient& operator=(const VncClient&) = delete;

  void begin(const VncConfig& config);
  void end();
  void loop();

  State state() const { return linkState; }
  Problem problem() const { return stopProblem; }
  // Connection attempts that failed since the last login.
  uint8_t connectFailures() const { return failedAttempts; }
  // A connection that showed the screen was lost and is being retried.
  bool reconnecting() const { return linkState == State::Connecting && wasLive; }

  // Pointer input at a server screen point, sent only while Live; false if
  // nothing was sent. A click is a left-button press and release. Afterwards
  // the pointer moves to the bottom left corner.
  bool click(uint16_t x, uint16_t y);
  // steps > 0 scrolls down (the page moves up), steps < 0 up. At most MAX_SCROLL_STEPS each way.
  bool scroll(uint16_t x, uint16_t y, int steps);
  static constexpr int MAX_SCROLL_STEPS = 10;
  // Input was sent in the last few seconds: its result is still arriving.
  bool followingInput() const;

  // True once after the screen copy changed.
  bool takeFrameChanged() { return std::exchange(frameChanged, false); }
  vnc::ServerSize frameSize() const { return size; }
  // size.width * size.height gray bytes; complete while Live.
  const uint8_t* frame() const { return gray.get(); }

 private:
  void connect();
  bool allocate(vnc::ServerSize serverSize);
  void stop(Problem problem);
  // A connection attempt failed: counts toward connectFailures().
  void connectionFailed();
  // An open connection ended; it is retried after the retry delay.
  void dropConnection();
  void pump();
  // Writes one batch of pointer events; a failed write drops the connection.
  bool sendInput(const uint8_t* bytes, size_t length);
  void parkPointer(vnc::Writer& batch) const;

  WiFiClient socket;
  std::string host;
  uint16_t port = 0;
  std::string password;

  vnc::ServerSize size;
  HalMemory::PsramBuffer gray;
  std::unique_ptr<uint8_t[]> scratch;
  std::optional<vnc::Decoder> decoder;

  State linkState = State::Stopped;
  Problem stopProblem = Problem::None;
  unsigned long lastAttemptMs = 0;
  // 0 for the first attempt, 5 s after a drop; doubles after each failed attempt, up to 60 s.
  unsigned long retryDelayMs = 0;
  unsigned long lastRequestMs = 0;
  unsigned long lastInputMs = 0;
  uint8_t failedAttempts = 0;
  bool connected = false;
  bool requestPending = false;
  bool wasLive = false;
  bool frameChanged = false;
  bool inputSent = false;
};

}  // namespace ha
