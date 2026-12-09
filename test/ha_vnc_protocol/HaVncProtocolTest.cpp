#include <gtest/gtest.h>

#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

#include "ha/VncProtocol.h"

using namespace ha::vnc;

namespace {

// Replays scripted server bytes and records what the client sends.
class Script final : public Reader, public Writer {
 public:
  void add(std::initializer_list<uint8_t> bytes) { input.insert(input.end(), bytes); }
  void add(const std::string& text) { input.insert(input.end(), text.begin(), text.end()); }
  void add16(uint16_t v) { add({static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v)}); }
  void add32(uint32_t v) {
    add16(static_cast<uint16_t>(v >> 16));
    add16(static_cast<uint16_t>(v));
  }
  // A little-endian RGB565 pixel.
  void addPixel(uint16_t rgb565) { add({static_cast<uint8_t>(rgb565), static_cast<uint8_t>(rgb565 >> 8)}); }
  void addRect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, int32_t encoding) {
    add16(x);
    add16(y);
    add16(w);
    add16(h);
    add32(static_cast<uint32_t>(encoding));
  }
  void addUpdate(uint16_t rects) {
    add({0, 0});
    add16(rects);
  }

  bool read(uint8_t* dst, size_t length) override {
    if (input.size() - position < length) return false;
    memcpy(dst, input.data() + position, length);
    position += length;
    return true;
  }
  bool write(const uint8_t* src, size_t length) override {
    output.insert(output.end(), src, src + length);
    return true;
  }

  bool consumed() const { return position == input.size(); }

  std::vector<uint8_t> input;
  std::vector<uint8_t> output;
  size_t position = 0;
};

constexpr uint16_t WHITE = 0xFFFF;
constexpr uint16_t BLACK = 0x0000;
constexpr uint16_t PURE_RED = 0xF800;

void addServerInit(Script& s, uint16_t width, uint16_t height) {
  s.add16(width);
  s.add16(height);
  for (int i = 0; i < 16; ++i) s.add({0});
  s.add32(4);
  s.add("test");
}

std::string hex(const uint8_t* bytes, size_t length) {
  std::string out;
  char digits[3];
  for (size_t i = 0; i < length; ++i) {
    snprintf(digits, sizeof(digits), "%02x", bytes[i]);
    out += digits;
  }
  return out;
}

struct Screen {
  explicit Screen(uint16_t w, uint16_t h) : size{w, h}, gray(w * h, 0x55), scratch(Decoder::scratchBytes(w)) {}
  Decoder decoder() { return Decoder(gray.data(), size, scratch.data()); }
  uint8_t at(int x, int y) const { return gray[y * size.width + x]; }
  ServerSize size;
  std::vector<uint8_t> gray;
  std::vector<uint8_t> scratch;
};

}  // namespace

TEST(VncAuth, MatchesTheFipsDesVector) {
  // VNC reverses the bits of each password byte to form the key, so this
  // password gives the textbook key 133457799BBCDFF1.
  const char password[] = {'\xc8', '\x2c', '\xea', '\x9e', '\xd9', '\x3d', '\xfb', '\x8f', '\0'};
  uint8_t challenge[16] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef,
                           0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};
  uint8_t response[16];
  authResponse(challenge, password, response);
  EXPECT_EQ(hex(response, 16), "85e813540f0ab40585e813540f0ab405");
}

TEST(VncAuth, MatchesOpenSslForAShortPassword) {
  // openssl enc -des-ecb -nopad with the bit-reversed, zero-padded "secret" as key.
  uint8_t challenge[16];
  for (int i = 0; i < 16; ++i) challenge[i] = static_cast<uint8_t>(i * 17 + 3);
  uint8_t response[16];
  authResponse(challenge, "secret", response);
  EXPECT_EQ(hex(response, 16), "c99f3ad0e4ca1690371d3185dc2bec24");
}

TEST(VncAuth, UsesOnlyTheFirstEightBytes) {
  uint8_t challenge[16] = {};
  uint8_t a[16];
  uint8_t b[16];
  authResponse(challenge, "12345678", a);
  authResponse(challenge, "12345678-and-more", b);
  EXPECT_EQ(hex(a, 16), hex(b, 16));
}

TEST(VncLogin, Version38WithoutPassword) {
  Script s;
  s.add("RFB 003.008\n");
  s.add({2, 16, 1});
  s.add32(0);
  addServerInit(s, 480, 800);
  ServerSize size;
  ASSERT_EQ(login(s, s, "", size), LoginResult::Ok);
  EXPECT_EQ(size.width, 480);
  EXPECT_EQ(size.height, 800);
  EXPECT_TRUE(s.consumed());
  const std::string expected = std::string("RFB 003.008\n") + '\x01' + '\x01';
  EXPECT_EQ(std::string(s.output.begin(), s.output.end()), expected);
}

TEST(VncLogin, Version38WithPassword) {
  Script s;
  s.add("RFB 003.008\n");
  s.add({2, 1, 2});
  for (uint8_t i = 0; i < 16; ++i) s.add({i});
  s.add32(0);
  addServerInit(s, 10, 10);
  ServerSize size;
  ASSERT_EQ(login(s, s, "pw", size), LoginResult::Ok);
  ASSERT_EQ(s.output.size(), 12u + 1 + 16 + 1);
  EXPECT_EQ(s.output[12], 2);  // password login is preferred when a password is set
  uint8_t challenge[16];
  for (uint8_t i = 0; i < 16; ++i) challenge[i] = i;
  uint8_t response[16];
  authResponse(challenge, "pw", response);
  EXPECT_EQ(hex(s.output.data() + 13, 16), hex(response, 16));
}

TEST(VncLogin, PasswordNeededButNotSet) {
  Script s;
  s.add("RFB 003.008\n");
  s.add({1, 2});
  ServerSize size;
  EXPECT_EQ(login(s, s, "", size), LoginResult::NeedsPassword);
}

TEST(VncLogin, OnlyUnknownSecurityTypes) {
  Script s;
  s.add("RFB 003.008\n");
  s.add({2, 16, 19});
  ServerSize size;
  EXPECT_EQ(login(s, s, "pw", size), LoginResult::Unsupported);
}

TEST(VncLogin, WrongPassword) {
  Script s;
  s.add("RFB 003.008\n");
  s.add({1, 2});
  for (int i = 0; i < 16; ++i) s.add({0});
  s.add32(1);
  ServerSize size;
  EXPECT_EQ(login(s, s, "pw", size), LoginResult::AuthFailed);
}

TEST(VncLogin, RefusedWithReason) {
  Script s;
  s.add("RFB 003.008\n");
  s.add({0});
  s.add32(4);
  s.add("busy");
  ServerSize size;
  EXPECT_EQ(login(s, s, "", size), LoginResult::Refused);
  EXPECT_TRUE(s.consumed());
}

TEST(VncLogin, Version33ServerChoosesNoLogin) {
  Script s;
  s.add("RFB 003.003\n");
  s.add32(1);
  addServerInit(s, 2, 2);
  ServerSize size;
  ASSERT_EQ(login(s, s, "", size), LoginResult::Ok);
  // No security choice and no result in 3.3: version, then ClientInit.
  EXPECT_EQ(std::string(s.output.begin(), s.output.end()), std::string("RFB 003.003\n") + '\x01');
}

TEST(VncLogin, NotAVncServer) {
  Script s;
  s.add("HTTP/1.1 400");
  ServerSize size;
  EXPECT_EQ(login(s, s, "", size), LoginResult::NotVnc);
}

TEST(VncLogin, ConnectionClosedEarly) {
  Script s;
  s.add("RFB 003.008\n");
  ServerSize size;
  EXPECT_EQ(login(s, s, "", size), LoginResult::IoError);
}

TEST(VncSetup, AsksForRgb565AndHextile) {
  Script s;
  ASSERT_TRUE(sendSetup(s));
  ASSERT_EQ(s.output.size(), 20u + 4 + 16);
  EXPECT_EQ(s.output[4], 16);  // bits per pixel
  EXPECT_EQ(s.output[6], 0);   // little-endian
  EXPECT_EQ(s.output[7], 1);   // true colour
  EXPECT_EQ(s.output[14], 11);
  EXPECT_EQ(s.output[20], 2);  // SetEncodings
  EXPECT_EQ(s.output[23], 4);
  EXPECT_EQ(hex(s.output.data() + 24, 16),
            "0000000500000001"
            "00000000ffffff11");
}

TEST(VncInput, PointerEventBytes) {
  Script s;
  ASSERT_TRUE(sendPointerEvent(s, BUTTON_LEFT, 0x0102, 0x0304));
  EXPECT_EQ(hex(s.output.data(), s.output.size()), "050101020304");
}

TEST(VncInput, WheelButtonsAreFourAndFive) {
  EXPECT_EQ(BUTTON_WHEEL_UP, 0x08);
  EXPECT_EQ(BUTTON_WHEEL_DOWN, 0x10);
}

TEST(VncPlacement, SameSizeMapsOneToOne) {
  uint16_t x = 0;
  uint16_t y = 0;
  ASSERT_TRUE(displayToServer(480, 800, {480, 800}, 0, 0, x, y));
  EXPECT_EQ(x, 0);
  EXPECT_EQ(y, 0);
  ASSERT_TRUE(displayToServer(480, 800, {480, 800}, 479, 799, x, y));
  EXPECT_EQ(x, 479);
  EXPECT_EQ(y, 799);
  EXPECT_FALSE(displayToServer(480, 800, {480, 800}, 480, 10, x, y));
  EXPECT_FALSE(displayToServer(480, 800, {480, 800}, -1, 10, x, y));
}

TEST(VncPlacement, SmallerScreenIsCentered) {
  const Placement at = placeFrame(480, 800, {400, 600});
  EXPECT_EQ(at.left, 40);
  EXPECT_EQ(at.top, 100);
  uint16_t x = 0;
  uint16_t y = 0;
  ASSERT_TRUE(displayToServer(480, 800, {400, 600}, 40, 100, x, y));
  EXPECT_EQ(x, 0);
  EXPECT_EQ(y, 0);
  ASSERT_TRUE(displayToServer(480, 800, {400, 600}, 439, 699, x, y));
  EXPECT_EQ(x, 399);
  EXPECT_EQ(y, 599);
  EXPECT_FALSE(displayToServer(480, 800, {400, 600}, 39, 400, x, y));
  EXPECT_FALSE(displayToServer(480, 800, {400, 600}, 240, 700, x, y));
}

TEST(VncPlacement, LargerScreenShowsItsTopLeft) {
  const Placement at = placeFrame(480, 800, {1024, 768});
  EXPECT_EQ(at.left, 0);
  EXPECT_EQ(at.top, 16);
  uint16_t x = 0;
  uint16_t y = 0;
  ASSERT_TRUE(displayToServer(480, 800, {1024, 768}, 479, 16, x, y));
  EXPECT_EQ(x, 479);
  EXPECT_EQ(y, 0);
  EXPECT_FALSE(displayToServer(480, 800, {1024, 768}, 10, 15, x, y));
}

TEST(VncDecoder, RawRectangle) {
  Screen screen(4, 2);
  Script s;
  s.addUpdate(1);
  s.addRect(1, 0, 2, 2, 0);
  s.addPixel(WHITE);
  s.addPixel(BLACK);
  s.addPixel(PURE_RED);
  s.addPixel(WHITE);
  Decoder d = screen.decoder();
  ASSERT_EQ(d.readMessage(s), MessageResult::ChangedUpdate);
  EXPECT_EQ(screen.at(0, 0), 0x55);
  EXPECT_EQ(screen.at(1, 0), 255);
  EXPECT_EQ(screen.at(2, 0), 0);
  EXPECT_EQ(screen.at(1, 1), grayFromRgb565(PURE_RED));
  EXPECT_EQ(screen.at(3, 1), 0x55);
  EXPECT_TRUE(s.consumed());
}

TEST(VncDecoder, HextileBackgroundForegroundAndSubrects) {
  // Two tiles across: the second keeps the first tile's background and foreground.
  Screen screen(20, 4);
  Script s;
  s.addUpdate(1);
  s.addRect(0, 0, 20, 4, 5);
  s.add({2 | 4 | 8});
  s.addPixel(WHITE);
  s.addPixel(BLACK);
  s.add({1, 0x11, 0x00});  // one subrect at (1,1), 1x1
  s.add({8 | 16});         // second tile: coloured subrects only
  s.add({1});
  s.addPixel(PURE_RED);
  s.add({0x00, 0x31});  // at (0,0), 4x2
  Decoder d = screen.decoder();
  ASSERT_EQ(d.readMessage(s), MessageResult::ChangedUpdate);
  EXPECT_EQ(screen.at(0, 0), 255);
  EXPECT_EQ(screen.at(1, 1), 0);
  EXPECT_EQ(screen.at(15, 3), 255);
  EXPECT_EQ(screen.at(16, 0), grayFromRgb565(PURE_RED));
  EXPECT_EQ(screen.at(19, 1), grayFromRgb565(PURE_RED));
  EXPECT_EQ(screen.at(19, 2), 255);  // carried-over white background
  EXPECT_TRUE(s.consumed());
}

TEST(VncDecoder, HextileRawTile) {
  Screen screen(2, 1);
  Script s;
  s.addUpdate(1);
  s.addRect(0, 0, 2, 1, 5);
  s.add({1});
  s.addPixel(BLACK);
  s.addPixel(WHITE);
  Decoder d = screen.decoder();
  ASSERT_EQ(d.readMessage(s), MessageResult::ChangedUpdate);
  EXPECT_EQ(screen.at(0, 0), 0);
  EXPECT_EQ(screen.at(1, 0), 255);
}

TEST(VncDecoder, HextileSubrectOutsideItsTileIsAnError) {
  Screen screen(4, 4);
  Script s;
  s.addUpdate(1);
  s.addRect(0, 0, 4, 4, 5);
  s.add({8, 1, 0x22, 0x22});  // (2,2) 3x3 overflows a 4x4 tile
  Decoder d = screen.decoder();
  EXPECT_EQ(d.readMessage(s), MessageResult::Error);
}

TEST(VncDecoder, CopyRectOverlappingDownwards) {
  Screen screen(1, 4);
  screen.gray = {10, 20, 30, 40};
  Script s;
  s.addUpdate(1);
  s.addRect(0, 1, 1, 3, 1);
  s.add16(0);
  s.add16(0);
  Decoder d = screen.decoder();
  ASSERT_EQ(d.readMessage(s), MessageResult::ChangedUpdate);
  EXPECT_EQ(screen.gray, (std::vector<uint8_t>{10, 10, 20, 30}));
}

TEST(VncDecoder, CopyRectOverlappingUpwards) {
  Screen screen(1, 4);
  screen.gray = {10, 20, 30, 40};
  Script s;
  s.addUpdate(1);
  s.addRect(0, 0, 1, 3, 1);
  s.add16(0);
  s.add16(1);
  Decoder d = screen.decoder();
  ASSERT_EQ(d.readMessage(s), MessageResult::ChangedUpdate);
  EXPECT_EQ(screen.gray, (std::vector<uint8_t>{20, 30, 40, 40}));
}

TEST(VncDecoder, CursorShapeIsSkipped) {
  Screen screen(2, 2);
  Script s;
  s.addUpdate(1);
  s.addRect(0, 0, 9, 2, -239);
  for (int i = 0; i < 9 * 2 * 2 + 2 * 2; ++i) s.add({0xAA});
  Decoder d = screen.decoder();
  ASSERT_EQ(d.readMessage(s), MessageResult::Update);
  EXPECT_TRUE(s.consumed());
  EXPECT_EQ(screen.at(0, 0), 0x55);
}

TEST(VncDecoder, RectangleOutsideTheScreenIsAnError) {
  Screen screen(4, 4);
  Script s;
  s.addUpdate(1);
  s.addRect(3, 0, 2, 1, 0);
  Decoder d = screen.decoder();
  EXPECT_EQ(d.readMessage(s), MessageResult::Error);
}

TEST(VncDecoder, UnknownEncodingIsAnError) {
  Screen screen(4, 4);
  Script s;
  s.addUpdate(1);
  s.addRect(0, 0, 1, 1, 16);
  Decoder d = screen.decoder();
  EXPECT_EQ(d.readMessage(s), MessageResult::Error);
}

TEST(VncDecoder, TruncatedUpdateIsAnError) {
  Screen screen(4, 4);
  Script s;
  s.addUpdate(1);
  s.addRect(0, 0, 2, 1, 0);
  s.addPixel(WHITE);
  Decoder d = screen.decoder();
  EXPECT_EQ(d.readMessage(s), MessageResult::Error);
}

TEST(VncDecoder, BellAndClipboardTextAreSkipped) {
  Screen screen(1, 1);
  Script s;
  s.add({2});
  s.add({3, 0, 0, 0});
  s.add32(5);
  s.add("hello");
  Decoder d = screen.decoder();
  EXPECT_EQ(d.readMessage(s), MessageResult::Other);
  EXPECT_EQ(d.readMessage(s), MessageResult::Other);
  EXPECT_TRUE(s.consumed());
}

TEST(VncDecoder, OversizedClipboardTextIsAnError) {
  Screen screen(1, 1);
  Script s;
  s.add({3, 0, 0, 0});
  s.add32(10 * 1024 * 1024);
  Decoder d = screen.decoder();
  EXPECT_EQ(d.readMessage(s), MessageResult::Error);
}

TEST(VncDecoder, UnknownMessageIsAnError) {
  Screen screen(1, 1);
  Script s;
  s.add({1});
  Decoder d = screen.decoder();
  EXPECT_EQ(d.readMessage(s), MessageResult::Error);
}

TEST(VncInk, NearWhiteStaysWhiteAndBlackStaysBlack) {
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) {
      EXPECT_FALSE(inkIsBlack(236, x, y));
      EXPECT_FALSE(inkIsBlack(255, x, y));
      EXPECT_TRUE(inkIsBlack(0, x, y));
    }
  }
}

TEST(VncInk, LightGrayKeepsSomeBlackPixels) {
  // Card borders (about 222) must not vanish.
  int black = 0;
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) black += inkIsBlack(222, x, y) ? 1 : 0;
  }
  EXPECT_GT(black, 0);
  EXPECT_LT(black, 16);
}
