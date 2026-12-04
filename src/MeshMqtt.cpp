#include "MeshMqtt.h"

#include <ArduinoJson.h>
#include <BaseCore.h>
#ifndef BRMESH_LINUX
#include <WiFi.h>
#endif
#include <mqtt_client.h>

#include <atomic>
#include <deque>
#include <map>
#include <mutex>
#ifdef BRMESH_LINUX
#include <optional>
#endif

#include "GroupEffectJson.h"
#include "MeshHub.h"
#include "MeshScenes.h"

namespace MeshMqtt {

namespace {

struct Inbound {
  String topic;
  String payload;
  bool retained;
};

const char* g_fw = "";
String g_node;   // brmesh_<mac>
String g_base;   // brmesh/<node>
esp_mqtt_client_handle_t g_client = nullptr;
std::atomic_bool g_connected = false;
std::atomic_bool g_justConnected = false;
bool g_restart = false;
#ifdef BRMESH_LINUX
// A failed initial connect can leave no libmosquitto worker. An existing
// worker gets time to reconnect itself before we replace a stalled client.
constexpr uint32_t START_RETRY_MS = 2000;
constexpr uint32_t STALLED_CLIENT_MS = 45000;
std::optional<uint32_t> g_lastStart;
std::optional<uint32_t> g_offlineSince;
#endif

std::mutex g_inboxLock;
std::deque<Inbound> g_inbox;

std::map<String, String> g_published;  // uid -> topic name its state was last published under

String topicBase(const String& name) { return g_base + "/light/" + name; }
String configTopic(const char* component, const String& object) {
  return MeshHub::settings().mqttPrefix + "/" + component + "/" + g_node + "/" + object + "/config";
}

void publish(const String& topic, const String& payload, bool retain) {
  if (!g_client || !g_connected) return;
  esp_mqtt_client_publish(g_client, topic.c_str(), payload.c_str(), payload.length(), 0,
                          retain ? 1 : 0);
}

const char* modeName(uint8_t mode) {
  switch (mode) {
    case MeshHub::MODE_RGB: return "rgb";
    case MeshHub::MODE_CT: return "color_temp";
    case MeshHub::MODE_WHITE: return "white";
    case MeshHub::MODE_BRIGHTNESS: return "brightness";
    default: return "onoff";
  }
}

void publishState(const MeshHub::Light& l) {
  uint8_t caps = MeshHub::supportedCaps(l);
  JsonDocument doc;
  doc["state"] = l.on ? "ON" : "OFF";
  doc["color_mode"] = modeName(l.mode);
  if (caps & fastcon::CAP_DIM) doc["brightness"] = l.brightness;
  if (caps & fastcon::CAP_RGB) {
    JsonObject c = doc["color"].to<JsonObject>();
    c["r"] = l.r;
    c["g"] = l.g;
    c["b"] = l.b;
  }
  if (caps & fastcon::CAP_CT) doc["color_temp"] = l.mireds;
  String out;
  serializeJson(doc, out);
  publish(lightTopic(l) + "/state", out, true);
}

void addDevice(JsonDocument& doc, const MeshHub::Light* l) {
  JsonObject dev = doc["device"].to<JsonObject>();
  if (l) {
    dev["identifiers"].add(g_node + "_" + l->uid);
    dev["name"] = l->name;
    dev["manufacturer"] = "BRMesh";
    dev["model"] = String("BRMesh ") + fastcon::typeName(l->type);
    dev["via_device"] = g_node;
  } else {
    dev["identifiers"].add(g_node);
    dev["name"] = BaseCore::hostname();
    dev["manufacturer"] = "BRMesh";
#ifdef BRMESH_LINUX
    dev["model"] = "BRMesh Hub (Linux)";
    dev["configuration_url"] = BaseCore::configurationUrl();
#else
    dev["model"] = "BRMesh Hub (" CONFIG_IDF_TARGET ")";
    dev["configuration_url"] = "http://" + WiFi.localIP().toString() + "/";
#endif
    dev["sw_version"] = g_fw;
  }
}

void publishLightConfig(const MeshHub::Light& l) {
  uint8_t caps = MeshHub::supportedCaps(l);
  JsonDocument doc;
  doc["name"] = nullptr;  // entity takes the device (light) name
  doc["unique_id"] = g_node + "_" + l.uid;
  doc["schema"] = "json";
  doc["command_topic"] = lightTopic(l) + "/set";
  doc["state_topic"] = lightTopic(l) + "/state";
  doc["availability_topic"] = g_base + "/status";
  doc["brightness"] = (caps & fastcon::CAP_DIM) != 0;
  JsonArray modes = doc["supported_color_modes"].to<JsonArray>();
  if (caps & fastcon::CAP_RGB) modes.add("rgb");
  if (caps & fastcon::CAP_CT) modes.add("color_temp");
  if (caps & fastcon::CAP_WHITE) modes.add("white");
  if (modes.size() == 0) modes.add((caps & fastcon::CAP_DIM) ? "brightness" : "onoff");
  if (caps & fastcon::CAP_CT) {
    doc["min_mireds"] = MeshHub::MIN_MIREDS;
    doc["max_mireds"] = MeshHub::MAX_MIREDS;
  }
  addDevice(doc, &l);
  String out;
  serializeJson(doc, out);
  publish(configTopic("light", l.uid), out, true);
}

void publishHubConfig() {
  JsonDocument doc;
  doc["name"] = "Scan for lights";
  doc["unique_id"] = g_node + "_scan";
  doc["command_topic"] = g_base + "/scan";
  doc["availability_topic"] = g_base + "/status";
  doc["icon"] = "mdi:magnify-scan";
  addDevice(doc, nullptr);
  String out;
  serializeJson(doc, out);
  publish(configTopic("button", "scan"), out, true);
}

// Clears the retained state left under a light's previous topic name.
void forgetOldTopic(const MeshHub::Light& l) {
  if (!g_connected) return;  // publishAll() on connect catches up
  String now = MeshHub::topicName(l);
  auto it = g_published.find(l.uid);
  if (it != g_published.end() && it->second != now) publish(topicBase(it->second) + "/state", "", true);
  g_published[l.uid] = now;
}

String groupAssignmentTopic(const String& uid) {
  return g_base + "/light/" + uid + "/group/set";
}

String groupStateTopic(const String& uid) {
  return g_base + "/light/" + uid + "/group/state";
}

void publishGroupState(const MeshHub::Light& l) {
  publish(groupStateTopic(l.uid), l.nativeGroup < 0 ? String("") : String(l.nativeGroup), true);
}

void publishGroupAssignmentConfig(const MeshHub::Light& l) {
  JsonDocument doc;
  doc["name"] = "Assign native group";
  doc["unique_id"] = g_node + "_" + l.uid + "_native_group";
  doc["command_topic"] = groupAssignmentTopic(l.uid);
  doc["availability_topic"] = g_base + "/status";
  doc["entity_category"] = "config";
  doc["icon"] = "mdi:group";
  doc["retain"] = false;
  // Published only after the hub starts transmitting the assignment, not RF readback.
  doc["state_topic"] = groupStateTopic(l.uid);
  doc["optimistic"] = false;
  JsonArray options = doc["options"].to<JsonArray>();
  for (unsigned n = 0; n <= fastcon::kMaxUserGroup; ++n) options.add(String(n));
  addDevice(doc, &l);
  String out;
  serializeJson(doc, out);
  // Clear discovery for the old textbox. This does not change any group.
  publish(configTopic("number", l.uid + String("_native_group")), "", true);
  publish(configTopic("select", l.uid + String("_native_group")), out, true);
  publishGroupState(l);
}

void publishLight(const MeshHub::Light& l) {
  forgetOldTopic(l);
  publishLightConfig(l);
  publishGroupAssignmentConfig(l);
  publishState(l);
}

uint32_t g_sceneRevision = 0;
const char* scenePrefix = "scene_";
String sceneTopic(unsigned slot) { return g_base + "/scenes/" + (slot ? String(slot) : String("stop")) + "/set"; }

void publishScenes() {
  for (unsigned i = 0; i <= MeshScenes::slots; ++i) {
    const auto topic = configTopic("button", String(scenePrefix) + (i ? String(i) : String("stop")));
    const char* n = i ? MeshScenes::name(i) : "Stop scene";
    if (i && !MeshScenes::runnable(i)) { publish(topic, "", true); continue; }
    JsonDocument doc;
    doc["name"] = n;
    doc["unique_id"] = g_node + "_" + scenePrefix + (i ? String(i) : String("stop"));
    doc["command_topic"] = sceneTopic(i);
    doc["availability_topic"] = g_base + "/status";
    doc["retain"] = false;
    doc["payload_press"] = "PRESS";
    doc["icon"] = i ? "mdi:palette" : "mdi:stop";
    addDevice(doc, nullptr);
    String out; serializeJson(doc, out);
    publish(topic, out, true);
  }
  g_sceneRevision = MeshScenes::revision();
}

void publishAll() {
  publish(g_base + "/status", "online", true);
  publishHubConfig();
  publishScenes();
  for (const auto& l : MeshHub::lights()) {
    // Before 1.2 the topics used the device ID; clear what is left there.
    if (MeshHub::topicName(l) != l.uid) publish(topicBase(l.uid) + "/state", "", true);
    publishLight(l);
  }
}

void onEvent(void*, esp_event_base_t, int32_t id, void* data) {
  auto* e = static_cast<esp_mqtt_event_handle_t>(data);
  switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED:
      g_connected = true;
      g_justConnected = true;
      break;
    case MQTT_EVENT_DISCONNECTED:
      g_connected = false;
#ifdef BRMESH_LINUX
      g_justConnected = false;
#endif
      break;
    case MQTT_EVENT_DATA:
      // Commands are small; ignore anything split over several events.
      if (e->current_data_offset == 0 && e->data_len == e->total_data_len && e->data_len < 1024) {
        std::lock_guard<std::mutex> lock(g_inboxLock);
        if (g_inbox.size() < 16)
          g_inbox.push_back({String(e->topic, e->topic_len), String(e->data, e->data_len), e->retain != 0});
      }
      break;
    default:
      break;
  }
}

void stop() {
  if (!g_client) return;
  esp_mqtt_client_stop(g_client);
  esp_mqtt_client_destroy(g_client);
  g_client = nullptr;
  g_connected = false;
  g_justConnected = false;
}

void start() {
  const MeshHub::Settings& s = MeshHub::settings();
  String uri = "mqtt://" + s.mqttHost + ":" + String(s.mqttPort);
  String lwt = g_base + "/status";
  esp_mqtt_client_config_t cfg = {};
  cfg.broker.address.uri = uri.c_str();
  cfg.credentials.client_id = g_node.c_str();
  if (s.mqttUser.length()) cfg.credentials.username = s.mqttUser.c_str();
  if (s.mqttPass.length()) cfg.credentials.authentication.password = s.mqttPass.c_str();
  cfg.session.last_will.topic = lwt.c_str();
  cfg.session.last_will.msg = "offline";
  cfg.session.last_will.qos = 1;
  cfg.session.last_will.retain = 1;
  cfg.session.keepalive = 30;
  cfg.network.reconnect_timeout_ms = 10000;
  cfg.buffer.size = 2048;
  g_client = esp_mqtt_client_init(&cfg);  // copies the strings
  if (!g_client) {
    MeshHub::log("MQTT: client init failed");
    return;
  }
  esp_mqtt_client_register_event(g_client, MQTT_EVENT_ANY, onEvent, nullptr);
#ifdef BRMESH_LINUX
  const int rc = esp_mqtt_client_start(g_client);
  if (rc != 0) {
    MeshHub::log("MQTT: start failed (%d); retrying automatically", rc);
    stop();
    return;
  }
#else
  esp_mqtt_client_start(g_client);
#endif
  MeshHub::log("MQTT: connecting to %s", uri.c_str());
}

void handleCommand(MeshHub::Light& l, const String& payload) {
  JsonDocument doc;
  if (deserializeJson(doc, payload)) return;
  MeshHub::Control c;
  if (doc["state"].is<const char*>()) c.on = strcmp(doc["state"], "ON") == 0 ? 1 : 0;
  if (doc["brightness"].is<int>()) c.brightness = doc["brightness"].as<int>();
  if (doc["color"].is<JsonObject>()) {
    c.r = doc["color"]["r"] | 0;
    c.g = doc["color"]["g"] | 0;
    c.b = doc["color"]["b"] | 0;
  }
  if (doc["color_temp"].is<int>()) c.mireds = doc["color_temp"].as<int>();
  if (doc["white"].is<int>()) {
    c.mode = MeshHub::MODE_WHITE;
    c.brightness = doc["white"].as<int>();
  }
  MeshHub::control(l, c);
}

void handleInbound(const Inbound& m) {
  const MeshHub::Settings& s = MeshHub::settings();
  if (m.topic == s.mqttPrefix + "/status") {
    if (m.payload == "online") publishAll();  // Home Assistant restarted
    return;
  }
  if (m.topic == g_base + "/scan") {
    MeshHub::scan();
    return;
  }
  const String scenes = g_base + "/scenes/";
  if (m.topic.startsWith(scenes) && m.topic.endsWith("/set")) {
    if (!g_connected || m.retained || m.payload != "PRESS") return;
    const String key = m.topic.substring(scenes.length(), m.topic.length() - 4);
    if (key == "stop") { MeshScenes::stop(); return; }
    for (unsigned i = 1; i <= MeshScenes::slots; ++i) if (key == String(i)) {
      if (const auto* error = MeshScenes::run(i)) MeshHub::log("Scene: %s", error);
      return;
    }
    return;
  }
  const String groups = g_base + "/group/";
  if (m.topic.startsWith(groups) && m.topic.endsWith("/effect/set")) {
    if (!g_connected || m.retained) return;
    const int group = GroupEffectJson::groupNumber(
        m.topic.substring(groups.length(), m.topic.length() - 11));
    JsonDocument doc;
    if (!group || deserializeJson(doc, m.payload) || !doc.is<JsonObject>()) return;
    const auto result = GroupEffectJson::enqueue(group, doc.as<JsonObjectConst>());
    if (result.error) MeshHub::log("MQTT group %u: %s", static_cast<unsigned>(group), result.error);
    return;
  }
  String prefix = g_base + "/light/";
  if (m.topic.startsWith(prefix) && m.topic.endsWith("/group/set")) {
    if (!g_connected || m.retained) return;
    // Stable mesh device ID, not a display name or implicitly addressed group.
    String uid = m.topic.substring(prefix.length(), m.topic.length() - 10);
    MeshHub::Light* l = MeshHub::find(uid);
    if (!l) return;
    const String value = m.payload;
    if (!value.length() || value.length() > 16) return;
    // HA's Number command can be formatted as "42.0". Accept only a
    // whole nonnegative decimal value, with an optional zero fraction.
    int group = 0;
    bool digits = false, decimal = false, fraction = false;
    for (char c : value) {
      if (c == '.' && digits && !decimal) { decimal = true; continue; }
      if (c < '0' || c > '9') return;
      if (decimal) {
        if (c != '0') return;
        fraction = true;
      } else {
        digits = true;
        group = group * 10 + c - '0';
        if (group > fastcon::kMaxUserGroup) return;
      }
    }
    if (!digits || (decimal && !fraction)) return;
    if (!MeshHub::assignGroup(*l, group))
      MeshHub::log("MQTT: could not queue native group assignment for %s", l->name);
    return;
  }
  if (m.topic.startsWith(prefix) && m.topic.endsWith("/set")) {
    String name = m.topic.substring(prefix.length(), m.topic.length() - 4);
    MeshHub::Light* l = MeshHub::findByTopic(name);
    if (!l) l = MeshHub::find(name);  // device ID still works
    if (l) handleCommand(*l, m.payload);
  }
}

}  // namespace

void begin(const char* fwVersion) {
  g_fw = fwVersion;
#ifdef BRMESH_LINUX
  g_node = "brmesh_" + BaseCore::nodeSuffix();
#else
  uint64_t mac = ESP.getEfuseMac();
  char id[20];
  snprintf(id, sizeof(id), "brmesh_%02x%02x%02x", (uint8_t)(mac >> 24), (uint8_t)(mac >> 32),
           (uint8_t)(mac >> 40));
  g_node = id;
#endif
  g_base = "brmesh/" + g_node;

  MeshHub::Listener l;
  l.stateChanged = [](const MeshHub::Light& x) { publishState(x); };
  l.groupChanged = [](const MeshHub::Light& x) { publishGroupState(x); };
  l.lightAdded = [](const MeshHub::Light& x) { publishLight(x); };
  l.lightRemoved = [](const String& uid) {
    publish(configTopic("light", uid), "", true);
    publish(configTopic("number", uid + "_native_group"), "", true);
    publish(configTopic("select", uid + "_native_group"), "", true);
    publish(groupStateTopic(uid), "", true);
    auto it = g_published.find(uid);
    if (it != g_published.end()) {
      publish(topicBase(it->second) + "/state", "", true);
      g_published.erase(it);
    }
  };
  l.settingsChanged = [] { g_restart = true; };
  MeshHub::setListener(l);
}

void loop() {
  const MeshHub::Settings& s = MeshHub::settings();
  bool wanted = s.mqttEnabled && s.mqttHost.length() && BaseCore::isConnected() &&
                !BaseCore::isPortalMode();
  if (g_restart || (!wanted && g_client)) {
    g_restart = false;
    stop();
#ifdef BRMESH_LINUX
    g_lastStart.reset();
    g_offlineSince.reset();
#endif
  }
#ifdef BRMESH_LINUX
  if (wanted) {
    const uint32_t now = millis();
    if (g_connected || !g_client) {
      g_offlineSince.reset();
    } else if (!g_offlineSince) {
      g_offlineSince = now;
    } else if (now - *g_offlineSince >= STALLED_CLIENT_MS) {
      MeshHub::log("MQTT: still offline; restarting broker connection");
      stop();
      g_offlineSince.reset();
    }
    if (!g_client && (!g_lastStart || now - *g_lastStart >= START_RETRY_MS)) {
      g_lastStart = now;
      start();
    }
  }
#else
  if (wanted && !g_client) start();
#endif

  if (g_justConnected) {
    g_justConnected = false;
    MeshHub::log("MQTT: connected");
    esp_mqtt_client_subscribe_single(g_client, (g_base + "/light/+/set").c_str(), 0);
    esp_mqtt_client_subscribe_single(g_client, (g_base + "/light/+/group/set").c_str(), 0);
    esp_mqtt_client_subscribe_single(g_client, (g_base + "/group/+/effect/set").c_str(), 0);
    esp_mqtt_client_subscribe_single(g_client, (g_base + "/scenes/+/set").c_str(), 0);
    esp_mqtt_client_subscribe_single(g_client, (g_base + "/scan").c_str(), 0);
    esp_mqtt_client_subscribe_single(g_client, (s.mqttPrefix + "/status").c_str(), 0);
    publishAll();
  }

  if (g_connected && g_sceneRevision != MeshScenes::revision()) publishScenes();

  for (int i = 0; i < 8; i++) {
    Inbound m;
    {
      std::lock_guard<std::mutex> lock(g_inboxLock);
      if (g_inbox.empty()) break;
      m = g_inbox.front();
      g_inbox.pop_front();
    }
    handleInbound(m);
  }
}

bool connected() { return g_connected; }
String lightTopic(const MeshHub::Light& l) { return topicBase(MeshHub::topicName(l)); }
String nodeId() { return g_node; }

}  // namespace MeshMqtt
