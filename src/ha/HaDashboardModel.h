#pragma once

#include <ArduinoJson.h>

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace ha {

// One list row: an entity, or a group heading when entityId is empty.
struct HaRow {
  std::string entityId;
  // The card's name override for an entity, or the heading text.
  std::string name;
};

struct HaView {
  std::string title;
  std::vector<HaRow> rows;
};

struct HaEntityState {
  std::string state;
  std::string unit;
  std::string friendlyName;
};

enum class ConfigResult { Ok, Strategy, NoEntities };

// What a view shows: rows taken from a Lovelace config (badges, then cards in
// order, one row per entity per view) plus the latest subscribe_entities state.
// Only the main task touches it.
class HaDashboardModel {
 public:
  ConfigResult loadConfig(JsonVariantConst config);
  // Applies a subscribe_entities event: "a" adds, "c" changes, "r" removes.
  // Returns true when a shown name, state or unit changed.
  bool applyEvent(JsonVariantConst event);
  void clearStates() { states.clear(); }

  const std::vector<HaView>& views() const { return viewList; }
  // Every entity of every view, without repeats, in dashboard order.
  std::vector<std::string> entityIds() const;

  // Card name, else the friendly name without the words its group shares.
  std::string rowLabel(size_t view, size_t row) const;
  std::string rowValue(size_t view, size_t row) const;
  // The entity's on/off state when it is a switch-like entity that is on or off.
  bool rowSwitch(size_t view, size_t row, bool& on) const;

 private:
  const HaEntityState* stateOf(const std::string& entityId) const;
  std::string friendlyName(const HaRow& row) const;
  size_t sharedPrefixLength(size_t view, size_t row) const;

  std::vector<HaView> viewList;
  std::map<std::string, HaEntityState> states;
};

}  // namespace ha
