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
// gray copy of the server screen, asks for changes at most once a second and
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
  uint8_t failedAttempts = 0;
  bool connected = false;
  bool requestPending = false;
  bool wasLive = false;
  bool frameChanged = false;
};

}  // namespace ha
