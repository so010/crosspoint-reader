#pragma once

#include <cstdint>
#include <string>

namespace ha {

// Written by the user over USB Drive; kept from web and plugin requests (ProtectedPaths).
// {"url": "http://host[:port]", "token": "<long-lived access token>", "dashboard": "<url_path>"}
// The port defaults to 8123; an empty or missing dashboard selects the default one;
// "token" is replaced by an obfuscated "token_obf" on first read.
constexpr const char* CONFIG_FILE = "/.crosspoint/homeassistant.json";

struct HaConfig {
  std::string host;
  uint16_t port = 8123;
  std::string token;
  // Lovelace url_path; empty selects the default dashboard.
  std::string dashboard;
};

enum class ConfigStatus { Ok, Missing, Invalid, NotHttp };

// Reads CONFIG_FILE. A plain "token" is replaced in the file by an obfuscated "token_obf".
ConfigStatus loadConfig(HaConfig& out);

}  // namespace ha
