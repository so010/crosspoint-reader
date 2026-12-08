#pragma once

#include <ArduinoJson.h>

#include <cstddef>
#include <cstdint>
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
  // The choices of a select or input_select entity; empty for other domains.
  std::vector<std::string> options;
};

enum class ConfigResult { Ok, Strategy, NoEntities };

// What Confirm on a row does, from the entity's domain and current state.
enum class RowAction : uint8_t {
  None,    // a heading, a sensor, or an entity without a usable state
  Toggle,  // light, switch, input_boolean, fan that is on or off
  Press,   // script, scene, button, input_button
  Select,  // select, input_select with options: pick one
};

// One Home Assistant service call for one entity, such as light.turn_off.
struct HaServiceCall {
  std::string domain;
  std::string service;
  std::string entityId;
  // Sent as service_data.option when not empty (select_option).
  std::string option;
};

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
  RowAction rowAction(size_t view, size_t row) const;
  // The call Confirm makes on a Toggle or Press row. A toggle sends turn_off
  // when the screen shows it on (shownOn) and turn_on otherwise, so the user
  // gets what they saw, and a repeated press cannot undo itself. For a Select
  // row, select_option without the option. False for any other row.
  bool rowCall(size_t view, size_t row, bool shownOn, HaServiceCall& call) const;
  // The options of a Select row and the current one; empty otherwise.
  const std::vector<std::string>& rowOptions(size_t view, size_t row) const;
  std::string rowState(size_t view, size_t row) const;

 private:
  const HaEntityState* stateOf(const std::string& entityId) const;
  std::string friendlyName(const HaRow& row) const;
  size_t sharedPrefixLength(size_t view, size_t row) const;

  std::vector<HaView> viewList;
  std::map<std::string, HaEntityState> states;
};

}  // namespace ha
