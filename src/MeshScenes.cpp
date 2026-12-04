#include "MeshScenes.h"

#include <Preferences.h>
#include <cstring>
#include <algorithm>
#ifdef BRMESH_LINUX
#include <exception>
#endif
#include "MeshHub.h"
#include "MeshRadio.h"

namespace MeshScenes {
namespace {
enum Mode : uint8_t { steady, cycle, fade, flash, nativeFade, nativeFlash };
const char* const modes[] = {"steady", "cycle", "fade", "flash", "native_fade", "native_flash"};
bool isNative(Mode mode) { return mode == nativeFade || mode == nativeFlash; }
struct Colour { uint8_t r, g, b; };
struct Groups {
  uint8_t ids[MeshHub::kMaxSceneGroups] = {};
  uint8_t count = 0;
  bool operator==(const Groups& other) const {
    return count == other.count && memcmp(ids, other.ids, count) == 0;
  }
};
struct Scene {
  char name[33] = {};
  Groups groups;
  Mode mode = steady;
  uint8_t count = 0, speed = 50;
  uint16_t step = 4, duration = 30;
  Colour colours[9] = {};
};
Scene scenes[slots];
struct Run {
  Scene scene;
  uint32_t start = 0, lastStopAttempt = 0;
  Groups stopRemaining;
  unsigned slot = 0;
  bool active = false, stopping = false, timerStarted = false, stopAttempted = false, clearFailed = false;
} runState;
uint32_t rev = 0;
constexpr const char* activeKey = "scActiveGroups";
constexpr const char* legacyActiveKey = "scActiveGroup";
const char* readGroups(JsonVariantConst in, Groups& out, bool allowEmpty = false) {
  const auto a = in.as<JsonArrayConst>();
  if (!a || (!allowEmpty && a.size() == 0) || a.size() > MeshHub::kMaxSceneGroups)
    return "Choose 1–64 numbered groups.";
  for (const auto v : a) {
    if (!v.is<int>() || v.as<int>() < 1 || v.as<int>() > fastcon::kMaxUserGroup)
      return "Choose valid numbered groups.";
    const auto id = static_cast<uint8_t>(v.as<int>());
    if (std::find(out.ids, out.ids + out.count, id) != out.ids + out.count)
      return "Choose each group only once.";
    out.ids[out.count++] = id;
  }
  std::sort(out.ids, out.ids + out.count);
  return nullptr;
}
void writeGroups(JsonArray a, const Groups& groups) {
  for (unsigned i = 0; i < groups.count; ++i) a.add(groups.ids[i]);
}
void writeGroupFields(JsonObject o, const Groups& groups) {
  writeGroups(o["groups"].to<JsonArray>(), groups);
  if (groups.count == 1) o["group"] = groups.ids[0];
}


// Restore only the Stop target. Never replay an effect after restart.
bool rememberStopTargets(const Groups& groups) {
#ifdef BRMESH_LINUX
  try {
#endif
  Preferences p;
  if (!p.begin("brmesh", false)) return false;
  JsonDocument d;
  writeGroups(d.to<JsonArray>(), groups);
  String data; serializeJson(d, data);
  const bool wrote = p.putString(activeKey, data) == data.length();
  if (wrote) p.putUChar(legacyActiveKey, groups.count == 1 ? groups.ids[0] : 0);
  p.end();
  if (!wrote || !p.begin("brmesh", true)) return false;
  const bool saved = p.getString(activeKey, "") == data;
  p.end();
  return saved;
#ifdef BRMESH_LINUX
  } catch (const std::exception&) {
    return false;
  }
#endif
}

bool hasGroup(unsigned group) {
  for (const auto& l : MeshHub::lights())
    if (l.addr && l.nativeGroup == group) return true;
  return false;
}

int digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool parseColour(const char* s, Colour& out) {
  if (!s || strlen(s) != 7 || s[0] != '#') return false;
  uint8_t bytes[3];
  for (unsigned i = 0; i < 3; ++i) {
    const int hi = digit(s[1 + i*2]), lo = digit(s[2 + i*2]);
    if (hi < 0 || lo < 0) return false;
    bytes[i] = static_cast<uint8_t>(16*hi + lo);
  }
  out = {bytes[0], bytes[1], bytes[2]};
  return true;
}

int nativeColour(Colour c) {
  if ((c.r != 0 && c.r != 255) || (c.g != 0 && c.g != 255) ||
      (c.b != 0 && c.b != 255)) return -1;
  return (c.r ? 2 : 0) | (c.g ? 4 : 0) | (c.b ? 1 : 0);
}

const char* read(JsonObjectConst o, Scene& out, bool saved) {
  const char* n = o["name"].as<const char*>();
  if (saved && (!n || !strlen(n) || strlen(n) > 32 || !n[strspn(n, " \t\r\n")]))
    return "Enter a scene name (1–32 bytes).";
  if (n && strlen(n) <= 32) memcpy(out.name, n, strlen(n)+1);
  if (o["groups"].isUnbound()) {
    if (!o["group"].is<int>() || o["group"].as<int>() < 1 ||
        o["group"].as<int>() > fastcon::kMaxUserGroup) return "Choose a numbered group.";
    out.groups.ids[out.groups.count++] = o["group"].as<int>();
  } else if (const auto* err = readGroups(o["groups"], out.groups)) return err;
  const char* m = o["mode"].as<const char*>();
  unsigned mode = 0;
  for (; mode < sizeof(modes)/sizeof(*modes); ++mode)
    if (m && strcmp(m, modes[mode]) == 0) break;
  if (mode == sizeof(modes)/sizeof(*modes)) return "Choose a scene type.";
  out.mode = static_cast<Mode>(mode);
  if (!o["duration"].is<int>() || o["duration"].as<int>() < (isNative(out.mode) ? 0 : 1) ||
      o["duration"].as<int>() > 3600) return "Choose Until stopped (0) or a duration of 1–3600 seconds.";
  out.duration = o["duration"].as<int>();
  if (!isNative(out.mode) || !o["step"].isUnbound()) {
    if (!o["step"].is<int>() || o["step"].as<int>() < 1 ||
        o["step"].as<int>() > 120) return "Time per colour must be 1–120 seconds.";
    out.step = o["step"].as<int>();
  }
  if (isNative(out.mode)) {
    if (!o["speed"].is<int>() || o["speed"].as<int>() < 1 ||
        o["speed"].as<int>() > 100) return "Native speed must be 1–100.";
    out.speed = o["speed"].as<int>();
  }
  const auto cs = o["colours"].as<JsonArrayConst>();
  if (!cs || cs.size() < 1 || cs.size() > 9) return "Choose 1–9 colours.";
  if (out.mode == steady && cs.size() != 1) return "Steady scenes use one colour.";
  if ((out.mode == fade || out.mode == cycle || out.mode == nativeFade) && cs.size() < 2)
    return "Choose two or more colours for this scene type.";
  for (auto v : cs) {
    auto& colour = out.colours[out.count++];
    if (!parseColour(v.as<const char*>(), colour)) return "Use valid colour values.";
    if (isNative(out.mode) && nativeColour(colour) < 0)
      return "Native effects only support the preset colours.";
  }
  return nullptr;
}

void write(JsonObject o, const Scene& s) {
  o["name"] = s.name;
  writeGroupFields(o, s.groups);
  o["mode"] = modes[s.mode];
  o["step"] = s.step;
  o["speed"] = s.speed;
  o["duration"] = s.duration;
  auto a = o["colours"].to<JsonArray>();
  for (unsigned i = 0; i < s.count; ++i) {
    char hex[8];
    const auto c = s.colours[i];
    snprintf(hex, sizeof(hex), "#%02x%02x%02x", c.r, c.g, c.b);
    a.add(String(hex));
  }
}

void key(char* k, unsigned slot) { snprintf(k, 8, "sc%02u", slot); }

bool hasGroups(const Groups& groups) {
  for (unsigned i = 0; i < groups.count; ++i)
    if (!hasGroup(groups.ids[i])) return false;
  return true;
}
const char* start(const Scene& s, unsigned slot) {
  if (!hasGroups(s.groups)) return "At least one selected group has no assigned lights.";
  if (!MeshRadio::ready()) return "Bluetooth is not ready.";
  if (runState.stopping) return "Wait for the current scene to stop.";
  // Switching to a superset gives every previously active light a new
  // effect and keeps every Stop target. Never silently drop a target.
  if (runState.active &&
      !std::includes(s.groups.ids, s.groups.ids + s.groups.count,
                     runState.scene.groups.ids,
                     runState.scene.groups.ids + runState.scene.groups.count))
    return "Stop the current scene before running without one of its groups.";
  if (!isNative(s.mode)) return "This older scene must be saved as a native effect before it can run.";
  const Groups previous = runState.active ? runState.scene.groups : Groups{};
  const Groups& next = s.groups;
  const bool changed = !(next == previous);
  if (changed && !rememberStopTargets(next))
    return "Could not save the scene’s stop targets.";
  MeshHub::GroupEffect fx;
  fx.flash = s.mode == nativeFlash;
  fx.count = s.count;
  fx.speed = s.speed;
  for (unsigned i = 0; i < s.count; ++i) fx.steps[i] = nativeColour(s.colours[i]);
  if (!MeshHub::startGroupEffects(s.groups.ids, s.groups.count, fx)) {
    if (changed && !rememberStopTargets(previous))
      MeshHub::log("Could not restore the remembered scene stop targets.");
    return "The radio queue is full.";
  }
  runState = {};
  runState.scene = s;
  runState.slot = slot;
  runState.active = true;
  return nullptr;
}

} // namespace

void begin() {
  Preferences p;
  if (!p.begin("brmesh", true)) return;
  for (unsigned i = 1; i <= slots; ++i) {
    char k[8]; key(k,i);
    const String data = p.getString(k, "");
    if (!data.length()) continue;
    JsonDocument d;
    Scene s;
    if (!deserializeJson(d, data) && !read(d.as<JsonObjectConst>(), s, true)) scenes[i-1] = s;
  }
  const String stored = p.getString(activeKey, "");
  const uint8_t legacy = p.getUChar(legacyActiveKey, 0);
  p.end();
  Groups targets;
  if (stored.length()) {
    JsonDocument d;
    if (deserializeJson(d, stored) || readGroups(d.as<JsonVariantConst>(), targets, true)) return;
  } else if (legacy && legacy <= fastcon::kMaxUserGroup) {
    targets.ids[targets.count++] = legacy;
  }
  if (targets.count) {
    runState = {};
    runState.scene.groups = targets;
    runState.scene.duration = 0;
    runState.active = true;
  }
}

void writeList(JsonArray out) {
  for (unsigned i = 1; i <= slots; ++i) if (*scenes[i-1].name) {
    auto o = out.add<JsonObject>();
    o["slot"] = i;
    o["runnable"] = runnable(i);
    write(o, scenes[i-1]);
  }
}

const char* name(unsigned slot) {
  return slot && slot <= slots ? scenes[slot-1].name : "";
}

bool runnable(unsigned slot) {
  return *name(slot) && isNative(scenes[slot-1].mode);
}

const char* save(unsigned slot, JsonObjectConst in) {
  if (slot > slots) return "Unknown scene.";
  if (!slot) {
    for (unsigned i = 1; i <= slots; ++i) if (!*name(i)) { slot = i; break; }
    if (!slot) return "All 12 scene slots are in use.";
  } else if (!*name(slot)) return "Unknown scene.";
  Scene s;
  if (const auto* err = read(in, s, true)) return err;
  if (!isNative(s.mode)) return "Choose Native Fade or Native Flash.";
  if (!hasGroups(s.groups)) return "At least one selected group has no assigned lights.";
  for (unsigned i = 1; i <= slots; ++i)
    if (i != slot && strcmp(name(i), s.name) == 0) return "That scene name is already in use.";
  char k[8]; key(k,slot);
  Preferences p;
  if (!p.begin("brmesh", false)) return "Could not open scene storage.";
  JsonDocument d; write(d.to<JsonObject>(),s);
  String data; serializeJson(d,data);
  const bool ok = p.putString(k,data) == data.length();
  p.end();
  if (!ok || !p.begin("brmesh", true)) return "Could not save scene.";
  const bool saved = p.getString(k, "") == data;
  p.end();
  if (!saved) return "Could not verify saved scene.";
  scenes[slot-1] = s;
  ++rev;
  return nullptr;
}

const char* erase(unsigned slot) {
  if (!*name(slot)) return "Unknown scene.";
  if (runState.active && slot == runState.slot) return "Stop this scene before deleting it.";
  char k[8]; key(k,slot);
  Preferences p;
  if (!p.begin("brmesh", false)) return "Could not open scene storage.";
  p.remove(k);
  p.end();
  if (!p.begin("brmesh", true)) return "Could not verify scene removal.";
  const bool gone = p.getString(k, "").isEmpty();
  p.end();
  if (!gone) return "Could not remove scene.";
  scenes[slot-1] = {};
  ++rev;
  return nullptr;
}

const char* preview(JsonObjectConst in) {
  Scene s;
  if (const auto* err = read(in,s,false)) return err;
  return start(s,0);
}

const char* run(unsigned slot) {
  if (!*name(slot)) return "Unknown scene.";
  return start(scenes[slot-1],slot);
}

const char* stop() {
  if (runState.active && !runState.stopping) {
    runState.stopRemaining = runState.scene.groups;
    runState.stopping = true;
  }
  return nullptr;
}

void writeActive(JsonObject out) {
  out["active"] = runState.active;
  if (runState.active) {
    writeGroupFields(out, runState.scene.groups);
    out["slot"] = runState.slot;
    out["until_stopped"] = runState.scene.duration == 0;
    out["stopping"] = runState.stopping;
  }
}

uint32_t revision() { return rev; }

void loop() {
  if (!runState.active) return;
  const auto& s = runState.scene;
  if (!runState.stopping && s.duration && !runState.timerStarted &&
      MeshRadio::ready() && !MeshRadio::busy() &&
      !MeshHub::groupStartsPending(s.groups.ids, s.groups.count)) {
    runState.start = millis();
    runState.timerStarted = true;
  }
  const auto now = millis();
  if (!runState.stopping && s.duration && runState.timerStarted &&
      now - runState.start >= s.duration*1000u) stop();
  if (!runState.stopping || !MeshRadio::ready() || MeshRadio::busy()) return;
  auto& remaining = runState.stopRemaining;
  if (MeshHub::groupStopsPending(remaining.ids, remaining.count)) return;
  if (runState.stopAttempted && now - runState.lastStopAttempt < 1000u && remaining.count) return;
  if (remaining.count) {
    if (MeshHub::stopGroupEffects(remaining.ids, remaining.count)) {
      runState.stopAttempted = true;
      runState.lastStopAttempt = now;
    }
  } else if (!runState.clearFailed || now - runState.lastStopAttempt >= 1000u) {
    // Do not clear recovery data while an off frame is still queued or
    // being advertised. This tracks local sends, not bulb acknowledgement.
    if (rememberStopTargets(Groups{})) runState = {};
    else {
      runState.clearFailed = true;
      runState.lastStopAttempt = now;
      MeshHub::log("Could not clear the remembered scene stop targets.");
    }
  }
}

static bool removeGroup(Groups& groups, uint8_t group) {
  auto end = groups.ids + groups.count;
  auto found = std::find(groups.ids, end, group);
  if (found == end) return false;
  std::move(found + 1, end, found);
  --groups.count;
  return true;
}

void noteGroupOffSent(uint8_t group) {
  if (runState.stopping) removeGroup(runState.stopRemaining, group);
}

bool releaseStoppingGroup(uint8_t group) {
  if (!runState.stopping) return true;
  Groups targets = runState.scene.groups;
  if (!removeGroup(targets, group)) return true;
  // Commit the takeover before replacing queued Off jobs. A restart must
  // not bring the old Stop back for this group, even if other Offs remain.
  if (!rememberStopTargets(targets)) return false;
  runState.scene.groups = targets;
  removeGroup(runState.stopRemaining, group);
  return true;
}
} // namespace MeshScenes
