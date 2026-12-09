#if CROSSPOINT_HA_DASHBOARD

#include "VncClient.h"

#include <Arduino.h>
#include <Logging.h>
#include <Memory.h>
#include <WiFi.h>
#include <lwip/sockets.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace ha {

namespace {

// Connecting and logging in block the main loop; on a local network both are quick.
constexpr int32_t CONNECT_TIMEOUT_MS = 3000;
constexpr unsigned long LOGIN_STALL_MS = 2000;
// Once a message has started, the rest must follow within this time.
constexpr unsigned long STALL_MS = 5000;
// The wait before a retry doubles from the first value up to the second.
constexpr unsigned long RETRY_FIRST_MS = 5000;
constexpr unsigned long RETRY_MAX_MS = 60000;
// The server answers a request only when the screen changes, so this is the
// fastest the copy can follow, for example during a chart animation.
constexpr unsigned long REQUEST_INTERVAL_MS = 1000;
// For this long after a tap or scroll, changes are asked for right away (with a
// short floor), so the result of the input arrives quickly.
constexpr unsigned long INPUT_FOLLOW_MS = 3000;
constexpr unsigned long INPUT_REQUEST_INTERVAL_MS = 50;
// While the screen is still, nothing crosses the connection. Repeating the
// request (the server merges it with the pending one) makes a closed
// connection fail; TCP keepalive finds a server that vanished without closing.
constexpr unsigned long REPEAT_REQUEST_MS = 20000;
constexpr int KEEPALIVE_IDLE_S = 30;
constexpr int KEEPALIVE_INTERVAL_S = 10;
constexpr int KEEPALIVE_COUNT = 3;
// Messages read per loop pass. Each is read to its end; one update can be a
// whole screen (up to about 750 KB), and a stalled one blocks the loop for up to STALL_MS.
constexpr int MESSAGES_PER_LOOP = 4;
// Two gray copies (this one and the shown one) must fit in PSRAM with room to spare.
constexpr uint32_t MAX_PIXELS = 1024 * 1024;
constexpr uint16_t MAX_SIDE = 2048;

class SocketIo final : public vnc::Reader, public vnc::Writer {
 public:
  SocketIo(WiFiClient& socket, const unsigned long stallMs) : socket(socket), stallMs(stallMs) {}

  bool read(uint8_t* dst, size_t length) override {
    unsigned long lastProgressMs = millis();
    while (length > 0) {
      const int available = socket.available();
      if (available > 0) {
        const int got = socket.read(dst, std::min(length, static_cast<size_t>(available)));
        if (got > 0) {
          dst += got;
          length -= static_cast<size_t>(got);
          lastProgressMs = millis();
          continue;
        }
      }
      if (!socket.connected() || millis() - lastProgressMs >= stallMs) return false;
      delay(1);
    }
    return true;
  }

  bool write(const uint8_t* src, const size_t length) override { return socket.write(src, length) == length; }

 private:
  WiFiClient& socket;
  unsigned long stallMs;
};

// Collects pointer events so one gesture is one write (the socket sends each write at once).
class InputBatch final : public vnc::Writer {
 public:
  bool write(const uint8_t* src, const size_t length) override {
    if (length > sizeof(bytes) - used) return false;
    memcpy(bytes + used, src, length);
    used += length;
    return true;
  }

  const uint8_t* data() const { return bytes; }
  size_t size() const { return used; }

 private:
  // A pointer event is 6 bytes: room for the move, every step of the longest scroll, and the park.
  uint8_t bytes[6 * (2 + 2 * VncClient::MAX_SCROLL_STEPS)] = {};
  size_t used = 0;
};

void enableKeepalive(WiFiClient& socket) {
  const int on = 1;
  socket.setSocketOption(SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on));
  socket.setSocketOption(IPPROTO_TCP, TCP_KEEPIDLE, &KEEPALIVE_IDLE_S, sizeof(KEEPALIVE_IDLE_S));
  socket.setSocketOption(IPPROTO_TCP, TCP_KEEPINTVL, &KEEPALIVE_INTERVAL_S, sizeof(KEEPALIVE_INTERVAL_S));
  socket.setSocketOption(IPPROTO_TCP, TCP_KEEPCNT, &KEEPALIVE_COUNT, sizeof(KEEPALIVE_COUNT));
}

}  // namespace

void VncClient::begin(const VncConfig& config) {
  host = config.host;
  port = config.port;
  password = config.password;
  linkState = State::Connecting;
  stopProblem = Problem::None;
  failedAttempts = 0;
  retryDelayMs = 0;
  wasLive = false;
}

void VncClient::end() {
  socket.stop();
  connected = false;
  decoder.reset();
  scratch.reset();
  gray.reset();
  size = {};
  linkState = State::Stopped;
}

void VncClient::loop() {
  if (linkState == State::Stopped) return;
  if (connected) {
    pump();
    return;
  }
  if (millis() - lastAttemptMs < retryDelayMs) return;
  connect();
}

void VncClient::connect() {
  socket.stop();
  if (WiFi.status() != WL_CONNECTED || !socket.connect(host.c_str(), port, CONNECT_TIMEOUT_MS)) {
    LOG_INF("VNC", "Cannot connect to %s:%u", host.c_str(), port);
    connectionFailed();
    return;
  }
  socket.setNoDelay(true);
  enableKeepalive(socket);
  SocketIo io(socket, LOGIN_STALL_MS);
  vnc::ServerSize serverSize;
  switch (vnc::login(io, io, password.c_str(), serverSize)) {
    case vnc::LoginResult::Ok:
      break;
    case vnc::LoginResult::IoError:
      LOG_INF("VNC", "Connection lost during login");
      connectionFailed();
      return;
    case vnc::LoginResult::NotVnc:
      stop(Problem::NotVnc);
      return;
    case vnc::LoginResult::Refused:
      stop(Problem::Refused);
      return;
    case vnc::LoginResult::NeedsPassword:
      stop(Problem::NeedsPassword);
      return;
    case vnc::LoginResult::Unsupported:
      stop(Problem::Unsupported);
      return;
    case vnc::LoginResult::AuthFailed:
      stop(Problem::AuthFailed);
      return;
  }
  if (serverSize.width == 0 || serverSize.height == 0 || serverSize.width > MAX_SIDE || serverSize.height > MAX_SIDE ||
      static_cast<uint32_t>(serverSize.width) * serverSize.height > MAX_PIXELS) {
    LOG_ERR("VNC", "Server screen %ux%u is too large", serverSize.width, serverSize.height);
    stop(Problem::TooLarge);
    return;
  }
  if (!allocate(serverSize)) {
    stop(Problem::NoMemory);
    return;
  }
  if (!vnc::sendSetup(io) || !vnc::sendUpdateRequest(io, false, size)) {
    connectionFailed();
    return;
  }
  LOG_INF("VNC", "Logged in, screen %ux%u", size.width, size.height);
  connected = true;
  failedAttempts = 0;
  retryDelayMs = 0;
  requestPending = true;
  lastRequestMs = millis();
}

// Kept across reconnects while the server's screen size stays the same.
bool VncClient::allocate(const vnc::ServerSize serverSize) {
  if (gray && serverSize.width == size.width && serverSize.height == size.height) {
    decoder.emplace(gray.get(), size, scratch.get());
    return true;
  }
  decoder.reset();
  scratch.reset();
  gray.reset();
  size = {};
  const size_t pixels = static_cast<size_t>(serverSize.width) * serverSize.height;
  gray = HalMemory::allocatePsram(pixels);
  if (!gray) {
    LOG_ERR("VNC", "OOM: screen copy (%u bytes)", static_cast<unsigned>(pixels));
    return false;
  }
  // Parts the server has not sent yet show as white, not as old memory.
  memset(gray.get(), 0xFF, pixels);
  const size_t scratchBytes = vnc::Decoder::scratchBytes(serverSize.width);
  scratch = makeUniqueNoThrow<uint8_t[]>(scratchBytes);
  if (!scratch) {
    LOG_ERR("VNC", "OOM: row buffer (%u bytes)", static_cast<unsigned>(scratchBytes));
    gray.reset();
    return false;
  }
  size = serverSize;
  decoder.emplace(gray.get(), size, scratch.get());
  return true;
}

void VncClient::pump() {
  if (WiFi.status() != WL_CONNECTED) {
    LOG_INF("VNC", "Wi-Fi lost");
    dropConnection();
    return;
  }
  SocketIo io(socket, STALL_MS);
  // A server with nothing new stays silent: read only what has started to arrive.
  for (int i = 0; i < MESSAGES_PER_LOOP && socket.available() > 0; ++i) {
    switch (decoder->readMessage(io)) {
      case vnc::MessageResult::Error:
        LOG_INF("VNC", "Connection lost");
        dropConnection();
        return;
      case vnc::MessageResult::Other:
        break;
      case vnc::MessageResult::ChangedUpdate:
        requestPending = false;
        frameChanged = true;
        linkState = State::Live;
        wasLive = true;
        break;
      case vnc::MessageResult::Update:
        // The pointer shape only. Before the first picture, ask for the whole screen again.
        requestPending = false;
        break;
    }
  }
  if (!socket.connected() && socket.available() <= 0) {
    LOG_INF("VNC", "Server closed the connection");
    dropConnection();
    return;
  }
  const unsigned long sinceRequestMs = millis() - lastRequestMs;
  const unsigned long intervalMs = followingInput() ? INPUT_REQUEST_INTERVAL_MS : REQUEST_INTERVAL_MS;
  if (requestPending ? sinceRequestMs >= REPEAT_REQUEST_MS : sinceRequestMs >= intervalMs) {
    if (!vnc::sendUpdateRequest(io, linkState == State::Live, size)) {
      dropConnection();
      return;
    }
    requestPending = true;
    lastRequestMs = millis();
  }
}

bool VncClient::click(const uint16_t x, const uint16_t y) {
  InputBatch batch;
  // Move first: a press that arrives with a jump can land as a drag.
  vnc::sendPointerEvent(batch, 0, x, y);
  vnc::sendPointerEvent(batch, vnc::BUTTON_LEFT, x, y);
  vnc::sendPointerEvent(batch, 0, x, y);
  parkPointer(batch);
  return sendInput(batch.data(), batch.size());
}

bool VncClient::scroll(const uint16_t x, const uint16_t y, const int steps) {
  if (steps == 0) return false;
  const uint8_t wheel = steps > 0 ? vnc::BUTTON_WHEEL_DOWN : vnc::BUTTON_WHEEL_UP;
  const int count = std::min(std::abs(steps), MAX_SCROLL_STEPS);
  InputBatch batch;
  vnc::sendPointerEvent(batch, 0, x, y);
  for (int i = 0; i < count; ++i) {
    vnc::sendPointerEvent(batch, wheel, x, y);
    vnc::sendPointerEvent(batch, 0, x, y);
  }
  parkPointer(batch);
  return sendInput(batch.data(), batch.size());
}

// A pointer left on a card keeps its hover highlight in the picture. The bottom
// left corner is usually empty in a Home Assistant dashboard.
void VncClient::parkPointer(vnc::Writer& batch) const { vnc::sendPointerEvent(batch, 0, 0, size.height - 1); }

bool VncClient::followingInput() const { return inputSent && millis() - lastInputMs < INPUT_FOLLOW_MS; }

bool VncClient::sendInput(const uint8_t* bytes, const size_t length) {
  if (!connected || linkState != State::Live) return false;
  if (socket.write(bytes, length) != length) {
    LOG_INF("VNC", "Connection lost while sending input");
    dropConnection();
    return false;
  }
  inputSent = true;
  lastInputMs = millis();
  return true;
}

void VncClient::connectionFailed() {
  const unsigned long nextDelayMs = retryDelayMs == 0 ? RETRY_FIRST_MS : std::min(retryDelayMs * 2, RETRY_MAX_MS);
  dropConnection();
  retryDelayMs = nextDelayMs;
  if (failedAttempts < UINT8_MAX) ++failedAttempts;
}

void VncClient::dropConnection() {
  socket.stop();
  connected = false;
  linkState = State::Connecting;
  lastAttemptMs = millis();
  retryDelayMs = std::max(retryDelayMs, RETRY_FIRST_MS);
}

void VncClient::stop(const Problem problem) {
  socket.stop();
  connected = false;
  linkState = State::Stopped;
  stopProblem = problem;
}

}  // namespace ha

#endif  // CROSSPOINT_HA_DASHBOARD
