#if CROSSPOINT_HA_DASHBOARD

#include "HaConfig.h"

#include <ArduinoJson.h>
#include <HalStorage.h>
#include <Logging.h>
#include <ObfuscationUtils.h>
#include <PersistableStore.h>

#include <cstdlib>
#include <cstring>

namespace ha {

namespace {

constexpr const char* HTTP_PREFIX = "http://";
constexpr const char* HTTPS_PREFIX = "https://";
// Long-lived access tokens are JWTs of about 180 characters.
constexpr size_t MAX_TOKEN_LENGTH = 1024;
constexpr uint16_t HA_DEFAULT_PORT = 8123;
// The first display of the VNC Web Browser add-on.
constexpr uint16_t VNC_DEFAULT_PORT = 5901;

// "http://host[:port][/...]"; a path after the host is ignored.
bool parseUrl(const char* url, HaConfig& out) {
  const size_t prefixLength = strlen(HTTP_PREFIX);
  if (strncmp(url, HTTP_PREFIX, prefixLength) != 0) return false;
  std::string hostPort = url + prefixLength;
  const size_t slash = hostPort.find('/');
  if (slash != std::string::npos) hostPort.resize(slash);
  out.port = HA_DEFAULT_PORT;
  const size_t colon = hostPort.rfind(':');
  if (colon != std::string::npos) {
    char* end = nullptr;
    const long port = strtol(hostPort.c_str() + colon + 1, &end, 10);
    if (*end != '\0' || port <= 0 || port > 65535) return false;
    out.port = static_cast<uint16_t>(port);
    hostPort.resize(colon);
  }
  out.host = std::move(hostPort);
  return !out.host.empty();
}

}  // namespace

ConfigStatus loadConfig(HaConfig& out) {
  if (!Storage.exists(CONFIG_FILE)) return ConfigStatus::Missing;
  JsonDocument doc;
  if (!PersistableStoreBase::readDocFromFile(CONFIG_FILE, doc)) return ConfigStatus::Invalid;

  const char* url = doc["url"] | "";
  if (strncmp(url, HTTPS_PREFIX, strlen(HTTPS_PREFIX)) == 0) return ConfigStatus::NotHttp;
  if (!parseUrl(url, out)) return ConfigStatus::Invalid;
  out.dashboard = doc["dashboard"] | "";

  if (doc["token"].is<const char*>()) {
    out.token = doc["token"].as<const char*>();
    doc.remove("token");
    doc["token_obf"] = obfuscation::obfuscateToBase64(out.token);
    if (!PersistableStoreBase::writeDocToFile(CONFIG_FILE, doc)) LOG_ERR("HA", "Could not obfuscate the token");
  } else {
    bool ok = false;
    bool tooLong = false;
    out.token = obfuscation::deobfuscateFromBase64(doc["token_obf"] | "", MAX_TOKEN_LENGTH, &ok, &tooLong);
    if (!ok || tooLong) return ConfigStatus::Invalid;
  }
  return out.token.empty() ? ConfigStatus::Invalid : ConfigStatus::Ok;
}

ConfigStatus loadVncConfig(VncConfig& out) {
  if (!Storage.exists(CONFIG_FILE)) return ConfigStatus::Missing;
  JsonDocument doc;
  if (!PersistableStoreBase::readDocFromFile(CONFIG_FILE, doc)) return ConfigStatus::Invalid;
  JsonObject vnc = doc["vnc"];
  if (vnc.isNull()) return ConfigStatus::Missing;

  out.host = vnc["host"] | "";
  const long port = vnc["port"] | static_cast<long>(VNC_DEFAULT_PORT);
  if (out.host.empty() || port <= 0 || port > 65535) return ConfigStatus::Invalid;
  out.port = static_cast<uint16_t>(port);

  // An empty password means none, in either form.
  if (vnc["password"].is<const char*>()) {
    out.password = vnc["password"].as<const char*>();
    vnc.remove("password");
    vnc.remove("password_obf");
    if (!out.password.empty()) vnc["password_obf"] = obfuscation::obfuscateToBase64(out.password);
    if (!PersistableStoreBase::writeDocToFile(CONFIG_FILE, doc)) LOG_ERR("HA", "Could not obfuscate the VNC password");
  } else if (vnc["password_obf"].is<const char*>() && *vnc["password_obf"].as<const char*>() != '\0') {
    bool ok = false;
    bool tooLong = false;
    out.password =
        obfuscation::deobfuscateFromBase64(vnc["password_obf"].as<const char*>(), MAX_TOKEN_LENGTH, &ok, &tooLong);
    if (!ok || tooLong) return ConfigStatus::Invalid;
  }
  return ConfigStatus::Ok;
}

}  // namespace ha

#endif  // CROSSPOINT_HA_DASHBOARD
