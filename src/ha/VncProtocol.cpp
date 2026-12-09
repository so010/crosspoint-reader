#if CROSSPOINT_HA_DASHBOARD

#include "VncProtocol.h"

#include <algorithm>
#include <cstring>

namespace ha::vnc {

namespace {

constexpr uint8_t SECURITY_NONE = 1;
constexpr uint8_t SECURITY_VNC_AUTH = 2;

constexpr int32_t ENCODING_RAW = 0;
constexpr int32_t ENCODING_COPY_RECT = 1;
constexpr int32_t ENCODING_HEXTILE = 5;
constexpr int32_t ENCODING_CURSOR = -239;

constexpr uint8_t MSG_FRAMEBUFFER_UPDATE = 0;
constexpr uint8_t MSG_BELL = 2;
constexpr uint8_t MSG_CUT_TEXT = 3;

constexpr uint8_t HEXTILE_RAW = 1;
constexpr uint8_t HEXTILE_BACKGROUND = 2;
constexpr uint8_t HEXTILE_FOREGROUND = 4;
constexpr uint8_t HEXTILE_ANY_SUBRECTS = 8;
constexpr uint8_t HEXTILE_SUBRECTS_COLOURED = 16;
constexpr uint32_t TILE = 16;
// Up to 255 coloured subrectangles: 2 colour bytes and 2 position bytes each.
constexpr size_t MAX_SUBRECT_BYTES = 255 * 4;

constexpr uint8_t BYTES_PER_PIXEL = 2;
// Lengths the server states; anything longer is treated as a broken connection.
constexpr uint32_t MAX_TEXT_BYTES = 64 * 1024;
constexpr uint32_t MAX_CURSOR_SIDE = 256;

uint16_t be16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
uint32_t be32(const uint8_t* p) {
  return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
         (static_cast<uint32_t>(p[2]) << 8) | p[3];
}
void putBe16(uint8_t* p, const uint16_t v) {
  p[0] = static_cast<uint8_t>(v >> 8);
  p[1] = static_cast<uint8_t>(v);
}
void putBe32(uint8_t* p, const uint32_t v) {
  putBe16(p, static_cast<uint16_t>(v >> 16));
  putBe16(p + 2, static_cast<uint16_t>(v));
}

bool readBe32(Reader& in, uint32_t& value) {
  uint8_t bytes[4];
  if (!in.read(bytes, sizeof(bytes))) return false;
  value = be32(bytes);
  return true;
}

// Reads a length-prefixed reason string and drops it.
bool skipReason(Reader& in) {
  uint32_t length = 0;
  return readBe32(in, length) && length <= MAX_TEXT_BYTES && in.skip(length);
}

// ---- DES, encryption only, for the VNC password challenge (FIPS 46-3 tables). ----

constexpr uint8_t DES_IP[64] = {58, 50, 42, 34, 26, 18, 10, 2,  60, 52, 44, 36, 28, 20, 12, 4,  62, 54, 46, 38, 30, 22,
                                14, 6,  64, 56, 48, 40, 32, 24, 16, 8,  57, 49, 41, 33, 25, 17, 9,  1,  59, 51, 43, 35,
                                27, 19, 11, 3,  61, 53, 45, 37, 29, 21, 13, 5,  63, 55, 47, 39, 31, 23, 15, 7};
constexpr uint8_t DES_FP[64] = {40, 8,  48, 16, 56, 24, 64, 32, 39, 7,  47, 15, 55, 23, 63, 31, 38, 6,  46, 14, 54, 22,
                                62, 30, 37, 5,  45, 13, 53, 21, 61, 29, 36, 4,  44, 12, 52, 20, 60, 28, 35, 3,  43, 11,
                                51, 19, 59, 27, 34, 2,  42, 10, 50, 18, 58, 26, 33, 1,  41, 9,  49, 17, 57, 25};
constexpr uint8_t DES_E[48] = {32, 1,  2,  3,  4,  5,  4,  5,  6,  7,  8,  9,  8,  9,  10, 11,
                               12, 13, 12, 13, 14, 15, 16, 17, 16, 17, 18, 19, 20, 21, 20, 21,
                               22, 23, 24, 25, 24, 25, 26, 27, 28, 29, 28, 29, 30, 31, 32, 1};
constexpr uint8_t DES_P[32] = {16, 7, 20, 21, 29, 12, 28, 17, 1,  15, 23, 26, 5,  18, 31, 10,
                               2,  8, 24, 14, 32, 27, 3,  9,  19, 13, 30, 6,  22, 11, 4,  25};
constexpr uint8_t DES_PC1[56] = {57, 49, 41, 33, 25, 17, 9,  1,  58, 50, 42, 34, 26, 18, 10, 2,  59, 51, 43,
                                 35, 27, 19, 11, 3,  60, 52, 44, 36, 63, 55, 47, 39, 31, 23, 15, 7,  62, 54,
                                 46, 38, 30, 22, 14, 6,  61, 53, 45, 37, 29, 21, 13, 5,  28, 20, 12, 4};
constexpr uint8_t DES_PC2[48] = {14, 17, 11, 24, 1,  5,  3,  28, 15, 6,  21, 10, 23, 19, 12, 4,
                                 26, 8,  16, 7,  27, 20, 13, 2,  41, 52, 31, 37, 47, 55, 30, 40,
                                 51, 45, 33, 48, 44, 49, 39, 56, 34, 53, 46, 42, 50, 36, 29, 32};
constexpr uint8_t DES_SHIFTS[16] = {1, 1, 2, 2, 2, 2, 2, 2, 1, 2, 2, 2, 2, 2, 2, 1};
constexpr uint8_t DES_S[8][64] = {
    {14, 4,  13, 1, 2,  15, 11, 8, 3, 10, 6, 12, 5,  9,  0,  7,  0,  15, 7,  4,  14, 2,
     13, 1,  10, 6, 12, 11, 9,  5, 3, 8,  4, 1,  14, 8,  13, 6,  2,  11, 15, 12, 9,  7,
     3,  10, 5,  0, 15, 12, 8,  2, 4, 9,  1, 7,  5,  11, 3,  14, 10, 0,  6,  13},
    {15, 1,  8, 14, 6,  11, 3,  4, 9, 7, 2,  13, 12, 0, 5, 10, 3,  13, 4,  7, 15, 2,  8, 14, 12, 0, 1, 10, 6, 9, 11, 5,
     0,  14, 7, 11, 10, 4,  13, 1, 5, 8, 12, 6,  9,  3, 2, 15, 13, 8,  10, 1, 3,  15, 4, 2,  11, 6, 7, 12, 0, 5, 14, 9},
    {10, 0,  9,  14, 6, 3,  15, 5,  1,  13, 12, 7, 11, 4,  2,  8,  13, 7, 0,  9, 3, 4,
     6,  10, 2,  8,  5, 14, 12, 11, 15, 1,  13, 6, 4,  9,  8,  15, 3,  0, 11, 1, 2, 12,
     5,  10, 14, 7,  1, 10, 13, 0,  6,  9,  8,  7, 4,  15, 14, 3,  11, 5, 2,  12},
    {7, 13, 14, 3, 0, 6,  9, 10, 1,  2, 8,  5, 11, 12, 4,  15, 13, 8,  11, 5, 6, 15,
     0, 3,  4,  7, 2, 12, 1, 10, 14, 9, 10, 6, 9,  0,  12, 11, 7,  13, 15, 1, 3, 14,
     5, 2,  8,  4, 3, 15, 0, 6,  10, 1, 13, 8, 9,  4,  5,  11, 12, 7,  2,  14},
    {2,  12, 4, 1,  7,  10, 11, 6, 8, 5,  3, 15, 13, 0,  14, 9,  14, 11, 2,  12, 4,  7,
     13, 1,  5, 0,  15, 10, 3,  9, 8, 6,  4, 2,  1,  11, 10, 13, 7,  8,  15, 9,  12, 5,
     6,  3,  0, 14, 11, 8,  12, 7, 1, 14, 2, 13, 6,  15, 0,  9,  10, 4,  5,  3},
    {12, 1,  10, 15, 9,  2,  6, 8,  0, 13, 3,  4,  14, 7,  5, 11, 10, 15, 4, 2, 7, 12,
     9,  5,  6,  1,  13, 14, 0, 11, 3, 8,  9,  14, 15, 5,  2, 8,  12, 3,  7, 0, 4, 10,
     1,  13, 11, 6,  4,  3,  2, 12, 9, 5,  15, 10, 11, 14, 1, 7,  6,  0,  8, 13},
    {4, 11, 2,  14, 15, 0, 8, 13, 3,  12, 9, 7, 5, 10, 6, 1, 13, 0,  11, 7, 4, 9, 1,  10, 14, 3, 5, 12, 2,  15, 8, 6,
     1, 4,  11, 13, 12, 3, 7, 14, 10, 15, 6, 8, 0, 5,  9, 2, 6,  11, 13, 8, 1, 4, 10, 7,  9,  5, 0, 15, 14, 2,  3, 12},
    {13, 2,  8, 4, 6, 15, 11, 1, 10, 9, 3,  14, 5,  0, 12, 7, 1, 15, 13, 8, 10, 3,  7, 4,  12, 5,  6, 11, 0, 14, 9, 2,
     7,  11, 4, 1, 9, 12, 14, 2, 0,  6, 10, 13, 15, 3, 5,  8, 2, 1,  14, 7, 4,  10, 8, 13, 15, 12, 9, 0,  3, 5,  6, 11},
};

// Bits are numbered from 1 at the most significant bit of an inBits-wide value.
uint64_t permute(const uint64_t in, const uint8_t* table, const int outBits, const int inBits) {
  uint64_t out = 0;
  for (int i = 0; i < outBits; ++i) out = (out << 1) | ((in >> (inBits - table[i])) & 1);
  return out;
}

uint64_t desEncryptBlock(const uint64_t key, const uint64_t block) {
  uint64_t subkeys[16];
  const uint64_t cd = permute(key, DES_PC1, 56, 64);
  uint32_t c = static_cast<uint32_t>(cd >> 28);
  uint32_t d = static_cast<uint32_t>(cd & 0x0FFFFFFF);
  for (int round = 0; round < 16; ++round) {
    const int s = DES_SHIFTS[round];
    c = ((c << s) | (c >> (28 - s))) & 0x0FFFFFFF;
    d = ((d << s) | (d >> (28 - s))) & 0x0FFFFFFF;
    subkeys[round] = permute((static_cast<uint64_t>(c) << 28) | d, DES_PC2, 48, 56);
  }

  const uint64_t permuted = permute(block, DES_IP, 64, 64);
  uint32_t left = static_cast<uint32_t>(permuted >> 32);
  uint32_t right = static_cast<uint32_t>(permuted);
  for (int round = 0; round < 16; ++round) {
    const uint64_t mixed = permute(right, DES_E, 48, 32) ^ subkeys[round];
    uint32_t substituted = 0;
    for (int box = 0; box < 8; ++box) {
      const uint8_t six = static_cast<uint8_t>((mixed >> (42 - 6 * box)) & 0x3F);
      const uint8_t row = static_cast<uint8_t>(((six >> 4) & 2) | (six & 1));
      const uint8_t column = static_cast<uint8_t>((six >> 1) & 0x0F);
      substituted = (substituted << 4) | DES_S[box][row * 16 + column];
    }
    const uint32_t next = left ^ static_cast<uint32_t>(permute(substituted, DES_P, 32, 32));
    left = right;
    right = next;
  }
  return permute((static_cast<uint64_t>(right) << 32) | left, DES_FP, 64, 64);
}

uint8_t reverseBits(uint8_t b) {
  b = static_cast<uint8_t>((b & 0xF0) >> 4 | (b & 0x0F) << 4);
  b = static_cast<uint8_t>((b & 0xCC) >> 2 | (b & 0x33) << 2);
  return static_cast<uint8_t>((b & 0xAA) >> 1 | (b & 0x55) << 1);
}

}  // namespace

bool Reader::skip(size_t length) {
  uint8_t sink[64];
  while (length > 0) {
    const size_t chunk = std::min(length, sizeof(sink));
    if (!read(sink, chunk)) return false;
    length -= chunk;
  }
  return true;
}

void authResponse(const uint8_t challenge[16], const char* password, uint8_t response[16]) {
  uint64_t key = 0;
  const size_t length = strnlen(password, 8);
  for (size_t i = 0; i < 8; ++i) {
    const uint8_t byte = i < length ? static_cast<uint8_t>(password[i]) : 0;
    key = (key << 8) | reverseBits(byte);
  }
  for (int half = 0; half < 2; ++half) {
    uint64_t block = 0;
    for (int i = 0; i < 8; ++i) block = (block << 8) | challenge[half * 8 + i];
    const uint64_t encrypted = desEncryptBlock(key, block);
    for (int i = 0; i < 8; ++i) response[half * 8 + i] = static_cast<uint8_t>(encrypted >> (56 - 8 * i));
  }
}

LoginResult login(Reader& in, Writer& out, const char* password, ServerSize& size) {
  uint8_t version[12];
  if (!in.read(version, sizeof(version))) return LoginResult::IoError;
  if (memcmp(version, "RFB 003.", 8) != 0 || version[11] != '\n') return LoginResult::NotVnc;
  const int minor = (version[8] - '0') * 100 + (version[9] - '0') * 10 + (version[10] - '0');
  if (minor < 3 || minor > 999) return LoginResult::NotVnc;
  // 3.7 and 3.8 choose the security type; 3.3 has the server pick it.
  const int useMinor = minor >= 8 ? 8 : (minor == 7 ? 7 : 3);
  const char* reply = useMinor == 8 ? "RFB 003.008\n" : (useMinor == 7 ? "RFB 003.007\n" : "RFB 003.003\n");
  if (!out.write(reinterpret_cast<const uint8_t*>(reply), 12)) return LoginResult::IoError;

  const bool havePassword = password[0] != '\0';
  uint8_t security = 0;
  if (useMinor == 3) {
    uint32_t type = 0;
    if (!readBe32(in, type)) return LoginResult::IoError;
    if (type == 0) return skipReason(in) ? LoginResult::Refused : LoginResult::IoError;
    if (type != SECURITY_NONE && type != SECURITY_VNC_AUTH) return LoginResult::Unsupported;
    if (type == SECURITY_VNC_AUTH && !havePassword) return LoginResult::NeedsPassword;
    security = static_cast<uint8_t>(type);
  } else {
    uint8_t count = 0;
    if (!in.read(&count, 1)) return LoginResult::IoError;
    if (count == 0) return skipReason(in) ? LoginResult::Refused : LoginResult::IoError;
    uint8_t types[255];
    if (!in.read(types, count)) return LoginResult::IoError;
    bool offersNone = false;
    bool offersPassword = false;
    for (uint8_t i = 0; i < count; ++i) {
      offersNone |= types[i] == SECURITY_NONE;
      offersPassword |= types[i] == SECURITY_VNC_AUTH;
    }
    // A set password is used whenever the server accepts one.
    if (offersPassword && havePassword) {
      security = SECURITY_VNC_AUTH;
    } else if (offersNone) {
      security = SECURITY_NONE;
    } else {
      return offersPassword ? LoginResult::NeedsPassword : LoginResult::Unsupported;
    }
    if (!out.write(&security, 1)) return LoginResult::IoError;
  }

  if (security == SECURITY_VNC_AUTH) {
    uint8_t challenge[16];
    uint8_t response[16];
    if (!in.read(challenge, sizeof(challenge))) return LoginResult::IoError;
    authResponse(challenge, password, response);
    if (!out.write(response, sizeof(response))) return LoginResult::IoError;
  }
  // Version 3.8 always reports the result; older ones only after a password.
  if (useMinor == 8 || security == SECURITY_VNC_AUTH) {
    uint32_t status = 0;
    if (!readBe32(in, status)) return LoginResult::IoError;
    if (status != 0) return LoginResult::AuthFailed;
  }

  // ClientInit: share the desktop with other viewers, such as the add-on's web page.
  const uint8_t shared = 1;
  if (!out.write(&shared, 1)) return LoginResult::IoError;
  uint8_t init[24];
  if (!in.read(init, sizeof(init))) return LoginResult::IoError;
  size.width = be16(init);
  size.height = be16(init + 2);
  const uint32_t nameLength = be32(init + 20);
  if (nameLength > MAX_TEXT_BYTES) return LoginResult::NotVnc;
  return in.skip(nameLength) ? LoginResult::Ok : LoginResult::IoError;
}

bool sendSetup(Writer& out) {
  uint8_t message[20 + 4 + 4 * 4] = {};
  // SetPixelFormat: 16 bpp, depth 16, little-endian, true colour, RGB565.
  message[0] = 0;
  uint8_t* format = message + 4;
  format[0] = 16;
  format[1] = 16;
  format[2] = 0;
  format[3] = 1;
  putBe16(format + 4, 31);
  putBe16(format + 6, 63);
  putBe16(format + 8, 31);
  format[10] = 11;
  format[11] = 5;
  format[12] = 0;
  // SetEncodings, most preferred first.
  uint8_t* encodings = message + 20;
  encodings[0] = 2;
  putBe16(encodings + 2, 4);
  const int32_t list[4] = {ENCODING_HEXTILE, ENCODING_COPY_RECT, ENCODING_RAW, ENCODING_CURSOR};
  for (int i = 0; i < 4; ++i) putBe32(encodings + 4 + 4 * i, static_cast<uint32_t>(list[i]));
  return out.write(message, sizeof(message));
}

bool sendUpdateRequest(Writer& out, const bool incremental, const ServerSize& size) {
  uint8_t message[10] = {3, static_cast<uint8_t>(incremental ? 1 : 0)};
  putBe16(message + 6, size.width);
  putBe16(message + 8, size.height);
  return out.write(message, sizeof(message));
}

bool sendPointerEvent(Writer& out, const uint8_t buttons, const uint16_t x, const uint16_t y) {
  uint8_t message[6] = {5, buttons};
  putBe16(message + 2, x);
  putBe16(message + 4, y);
  return out.write(message, sizeof(message));
}

Decoder::Decoder(uint8_t* gray, const ServerSize size, uint8_t* scratch) : gray(gray), size(size), scratch(scratch) {}

size_t Decoder::scratchBytes(const uint16_t width) {
  return std::max<size_t>(static_cast<size_t>(width) * BYTES_PER_PIXEL, MAX_SUBRECT_BYTES);
}

MessageResult Decoder::readMessage(Reader& in) {
  uint8_t type = 0;
  if (!in.read(&type, 1)) return MessageResult::Error;
  switch (type) {
    case MSG_FRAMEBUFFER_UPDATE:
      return readUpdate(in);
    case MSG_BELL:
      return MessageResult::Other;
    case MSG_CUT_TEXT: {
      uint8_t header[7];
      if (!in.read(header, sizeof(header))) return MessageResult::Error;
      const uint32_t length = be32(header + 3);
      if (length > MAX_TEXT_BYTES || !in.skip(length)) return MessageResult::Error;
      return MessageResult::Other;
    }
    default:
      // SetColourMapEntries never comes for a true-colour format; anything else is unknown.
      return MessageResult::Error;
  }
}

MessageResult Decoder::readUpdate(Reader& in) {
  uint8_t header[3];
  if (!in.read(header, sizeof(header))) return MessageResult::Error;
  const uint16_t count = be16(header + 1);
  bool changed = false;
  for (uint16_t i = 0; i < count; ++i) {
    uint8_t rect[12];
    if (!in.read(rect, sizeof(rect))) return MessageResult::Error;
    const uint32_t x = be16(rect);
    const uint32_t y = be16(rect + 2);
    const uint32_t w = be16(rect + 4);
    const uint32_t h = be16(rect + 6);
    const auto encoding = static_cast<int32_t>(be32(rect + 8));
    if (encoding == ENCODING_CURSOR) {
      if (w > MAX_CURSOR_SIDE || h > MAX_CURSOR_SIDE) return MessageResult::Error;
      if (!in.skip(w * h * BYTES_PER_PIXEL + (w + 7) / 8 * h)) return MessageResult::Error;
      continue;
    }
    if (x + w > size.width || y + h > size.height) return MessageResult::Error;
    bool ok = false;
    switch (encoding) {
      case ENCODING_RAW:
        ok = readPixels(in, x, y, w, h);
        break;
      case ENCODING_COPY_RECT:
        ok = readCopyRect(in, x, y, w, h);
        break;
      case ENCODING_HEXTILE:
        ok = readHextile(in, x, y, w, h);
        break;
      default:
        ok = false;
        break;
    }
    if (!ok) return MessageResult::Error;
    changed |= w > 0 && h > 0;
  }
  return changed ? MessageResult::ChangedUpdate : MessageResult::Update;
}

bool Decoder::readPixels(Reader& in, const uint32_t x, const uint32_t y, const uint32_t w, const uint32_t h) {
  for (uint32_t row = 0; row < h; ++row) {
    if (!in.read(scratch, w * BYTES_PER_PIXEL)) return false;
    uint8_t* dst = gray + (y + row) * size.width + x;
    for (uint32_t col = 0; col < w; ++col) {
      dst[col] = grayFromRgb565(static_cast<uint16_t>(scratch[2 * col] | (scratch[2 * col + 1] << 8)));
    }
  }
  return true;
}

bool Decoder::readPixel(Reader& in, uint8_t& value) {
  uint8_t bytes[2];
  if (!in.read(bytes, sizeof(bytes))) return false;
  value = grayFromRgb565(static_cast<uint16_t>(bytes[0] | (bytes[1] << 8)));
  return true;
}

bool Decoder::readCopyRect(Reader& in, const uint32_t x, const uint32_t y, const uint32_t w, const uint32_t h) {
  uint8_t source[4];
  if (!in.read(source, sizeof(source))) return false;
  const uint32_t sx = be16(source);
  const uint32_t sy = be16(source + 2);
  if (sx + w > size.width || sy + h > size.height) return false;
  // Overlapping areas: copy rows away from the destination's side.
  for (uint32_t i = 0; i < h; ++i) {
    const uint32_t row = sy < y ? h - 1 - i : i;
    memmove(gray + (y + row) * size.width + x, gray + (sy + row) * size.width + sx, w);
  }
  return true;
}

bool Decoder::readHextile(Reader& in, const uint32_t x, const uint32_t y, const uint32_t w, const uint32_t h) {
  // Background and foreground carry over from tile to tile within a rectangle.
  uint8_t background = 0xFF;
  uint8_t foreground = 0;
  for (uint32_t ty = y; ty < y + h; ty += TILE) {
    const uint32_t th = std::min(TILE, y + h - ty);
    for (uint32_t tx = x; tx < x + w; tx += TILE) {
      const uint32_t tw = std::min(TILE, x + w - tx);
      uint8_t flags = 0;
      if (!in.read(&flags, 1)) return false;
      if (flags & HEXTILE_RAW) {
        if (!readPixels(in, tx, ty, tw, th)) return false;
        continue;
      }
      if ((flags & HEXTILE_BACKGROUND) && !readPixel(in, background)) return false;
      fill(tx, ty, tw, th, background);
      if ((flags & HEXTILE_FOREGROUND) && !readPixel(in, foreground)) return false;
      if (!(flags & HEXTILE_ANY_SUBRECTS)) continue;

      uint8_t count = 0;
      if (!in.read(&count, 1)) return false;
      const bool coloured = flags & HEXTILE_SUBRECTS_COLOURED;
      const size_t each = coloured ? 4 : 2;
      if (!in.read(scratch, count * each)) return false;
      for (uint8_t i = 0; i < count; ++i) {
        const uint8_t* sub = scratch + i * each;
        uint8_t colour = foreground;
        if (coloured) {
          colour = grayFromRgb565(static_cast<uint16_t>(sub[0] | (sub[1] << 8)));
          sub += 2;
        }
        const uint32_t sx = sub[0] >> 4;
        const uint32_t sy = sub[0] & 0x0F;
        const uint32_t sw = (sub[1] >> 4) + 1;
        const uint32_t sh = (sub[1] & 0x0F) + 1;
        if (sx + sw > tw || sy + sh > th) return false;
        fill(tx + sx, ty + sy, sw, sh, colour);
      }
    }
  }
  return true;
}

void Decoder::fill(const uint32_t x, const uint32_t y, const uint32_t w, const uint32_t h, const uint8_t value) {
  for (uint32_t row = 0; row < h; ++row) memset(gray + (y + row) * size.width + x, value, w);
}

}  // namespace ha::vnc

#endif  // CROSSPOINT_HA_DASHBOARD
