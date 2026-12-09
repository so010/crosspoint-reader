#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

// The client side of the VNC (RFB) protocol, without sockets or Arduino: the
// login, and server messages applied to an 8-bit gray copy of the screen.
// RFC 6143 describes the protocol.
namespace ha::vnc {

// Blocking byte source. read() fails on a closed connection or a stall.
class Reader {
 public:
  virtual ~Reader() = default;
  virtual bool read(uint8_t* dst, size_t length) = 0;
  bool skip(size_t length);
};

class Writer {
 public:
  virtual ~Writer() = default;
  virtual bool write(const uint8_t* src, size_t length) = 0;
};

enum class LoginResult : uint8_t {
  Ok,
  IoError,        // connection closed or stalled
  NotVnc,         // no RFB version string
  Refused,        // the server sent a reason instead of security types
  NeedsPassword,  // only password login is offered and none is set
  Unsupported,    // neither no login nor password login is offered
  AuthFailed,
};

struct ServerSize {
  uint16_t width = 0;
  uint16_t height = 0;
};

// Version, security and init messages. password may be empty; VNC uses at most
// its first 8 bytes.
LoginResult login(Reader& in, Writer& out, const char* password, ServerSize& size);

// SetPixelFormat (16-bit RGB565, little-endian) and SetEncodings
// (Hextile, CopyRect, Raw, and the cursor shape so the pointer is not drawn into the screen).
bool sendSetup(Writer& out);
bool sendUpdateRequest(Writer& out, bool incremental, const ServerSize& size);

// PointerEvent buttons: bit 0 is the left button; wheel steps are a press and
// release of bit 3 (up) or bit 4 (down).
constexpr uint8_t BUTTON_LEFT = 1 << 0;
constexpr uint8_t BUTTON_WHEEL_UP = 1 << 3;
constexpr uint8_t BUTTON_WHEEL_DOWN = 1 << 4;
bool sendPointerEvent(Writer& out, uint8_t buttons, uint16_t x, uint16_t y);

// VNC password login: the 16-byte challenge encrypted with DES, the password
// (zero-padded to 8 bytes, each byte's bits reversed) as the key.
void authResponse(const uint8_t challenge[16], const char* password, uint8_t response[16]);

inline uint8_t grayFromRgb565(const uint16_t pixel) {
  const uint32_t r = ((pixel >> 11) & 0x1F) * 255 / 31;
  const uint32_t g = ((pixel >> 5) & 0x3F) * 255 / 63;
  const uint32_t b = (pixel & 0x1F) * 255 / 31;
  return static_cast<uint8_t>((77 * r + 150 * g + 29 * b) >> 8);
}

// Black or white for one e-ink pixel. Near-white is white; every other gray is
// darkened before a 4x4 ordered dither, so the light card borders and chart
// lines of Home Assistant stay visible. Ordered dithering keeps unchanged
// pixels unchanged, so a fast refresh only touches what changed.
inline bool inkIsBlack(const uint8_t gray, const int x, const int y) {
  constexpr uint8_t WHITE_FROM = 236;
  constexpr uint8_t BAYER4[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
  if (gray >= WHITE_FROM) return false;
  const int tone = gray * 3 / 4;
  return tone < BAYER4[((y & 3) << 2) | (x & 3)] * 16 + 8;
}

// Where the server screen sits on the display: a smaller one is centered, a
// larger one shows its top left part.
struct Placement {
  int left = 0;
  int top = 0;
};

inline Placement placeFrame(const int screenWidth, const int screenHeight, const ServerSize frame) {
  return {std::max(0, (screenWidth - frame.width) / 2), std::max(0, (screenHeight - frame.height) / 2)};
}

// A display point as a server screen point; false outside the server screen.
inline bool displayToServer(const int screenWidth, const int screenHeight, const ServerSize frame, const int x,
                            const int y, uint16_t& serverX, uint16_t& serverY) {
  const Placement at = placeFrame(screenWidth, screenHeight, frame);
  const int fx = x - at.left;
  const int fy = y - at.top;
  if (fx < 0 || fy < 0 || fx >= frame.width || fy >= frame.height) return false;
  serverX = static_cast<uint16_t>(fx);
  serverY = static_cast<uint16_t>(fy);
  return true;
}

enum class MessageResult : uint8_t {
  Error,          // closed, stalled, or a message this client cannot read
  Other,          // bell or clipboard text
  Update,         // a screen update that changed no pixels (pointer shape only)
  ChangedUpdate,  // a screen update that changed pixels
};

// Applies server messages to a gray copy of the server screen.
class Decoder {
 public:
  // gray: width * height bytes. scratch: at least scratchBytes(width).
  Decoder(uint8_t* gray, ServerSize size, uint8_t* scratch);

  static size_t scratchBytes(uint16_t width);

  MessageResult readMessage(Reader& in);

 private:
  MessageResult readUpdate(Reader& in);
  bool readPixels(Reader& in, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
  bool readPixel(Reader& in, uint8_t& gray);
  bool readCopyRect(Reader& in, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
  bool readHextile(Reader& in, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
  void fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint8_t gray);

  uint8_t* gray;
  ServerSize size;
  uint8_t* scratch;
};

}  // namespace ha::vnc
