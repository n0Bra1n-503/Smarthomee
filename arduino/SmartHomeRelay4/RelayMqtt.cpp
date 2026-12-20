#include "RelayMqtt.h"

#include <Arduino.h>
#include <atomic>
#include <cJSON.h>
#include <esp_mac.h>
#include <mqtt_client.h>
#include <time.h>

#if __has_include("LocalMqttConfig.h")
#include "LocalMqttConfig.h"
#else
constexpr char mqttBrokerUri[] = "";
constexpr char mqttUsername[] = "";
constexpr char mqttPassword[] = "";
constexpr char mqttCaCertificate[] = "";
constexpr char mqttTimeServer[] = "";
constexpr bool mqttAllowPlaintext = false;
#endif

namespace {
struct BrokerProfile {
  String uri;
  String username;
  String password;
  String ca;
  String timeServer;
  bool allowPlaintext;
};

BrokerProfile profile{mqttBrokerUri, mqttUsername, mqttPassword, mqttCaCertificate,
                      mqttTimeServer, mqttAllowPlaintext};

const char *stringField(const cJSON *json, const char *key) {
  const char *value = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(json, key));
  return value ? value : "";
}

bool readProfile(const char *text, BrokerProfile &next) {
  cJSON *json = cJSON_ParseWithOpts(text, nullptr, true);
  if (!cJSON_IsObject(json)) {
    cJSON_Delete(json);
    return false;
  }
  next = {stringField(json, "uri"), stringField(json, "username"),
          stringField(json, "password"), stringField(json, "ca"),
          stringField(json, "time_server"),
          cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(json, "bench_plaintext"))};
  cJSON_Delete(json);
  const bool tls = next.uri.startsWith("mqtts://") && next.ca.length() &&
                   next.timeServer.length();
  const bool bench = next.uri.startsWith("mqtt://") && next.allowPlaintext;
  return (tls || bench) && next.uri.length() <= 255 &&
         next.username.length() && next.username.length() <= 128 &&
         next.password.length() && next.password.length() <= 256;
}

constexpr size_t maxChannels = 16;
esp_mqtt_client_handle_t client = nullptr;
RelayCommand applyCommand = nullptr;
size_t channelCount = 0;
char deviceId[32];
char availability[64];
char commandTopics[maxChannels][72];
char stateTopics[maxChannels][72];
bool lastState[maxChannels];
bool discoverySent = false;
bool startFailed = false;
bool timeRequested = false;
std::atomic<bool> connected{false};
std::atomic<bool> announce{false};

bool sendRetained(const char *topic, const char *message) {
  return esp_mqtt_client_enqueue(client, topic, message, 0, 1, 1, true) >= 0;
}

bool publishDiscovery() {
  for (size_t i = 0; i < channelCount; ++i) {
    const unsigned number = i + 1;
    char topic[92];
    char config[512];
    snprintf(topic, sizeof(topic), "homeassistant/switch/%s/channel_%u/config",
             deviceId, number);
    snprintf(config, sizeof(config),
             "{\"name\":\"Channel %u\",\"unique_id\":\"%s_%u\","
             "\"command_topic\":\"%s\",\"state_topic\":\"%s\","
             "\"availability_topic\":\"%s\",\"qos\":1,"
             "\"device\":{\"identifiers\":[\"%s\"],\"name\":\"SmartHome Relay %.6s\","
             "\"manufacturer\":\"SmartHome\",\"model\":\"ESP32 Relay\"}}",
             number, deviceId, number, commandTopics[i], stateTopics[i],
             availability, deviceId, deviceId + strlen(deviceId) - 6);
    if (!sendRetained(topic, config)) return false;
  }
  return true;
}

void mqttEvent(void *, esp_event_base_t, int32_t id, void *data) {
  const auto event = static_cast<esp_mqtt_event_handle_t>(data);
  if (id == MQTT_EVENT_CONNECTED) {
    for (size_t i = 0; i < channelCount; ++i) {
      if (esp_mqtt_client_subscribe(event->client, commandTopics[i], 1) < 0) {
        Serial.println("MQTT command subscription failed.");
        esp_mqtt_client_reconnect(event->client);
        return;
      }
    }
    announce = true;
    connected = true;
    Serial.println("Connected to local MQTT broker.");
  } else if (id == MQTT_EVENT_DISCONNECTED) {
    connected = false;
    Serial.println("Local MQTT disconnected.");
  } else if (id == MQTT_EVENT_DATA) {
    if (!event->topic || !event->data || event->retain ||
        event->current_data_offset != 0 || event->data_len != event->total_data_len) {
      return;
    }
    const bool on = event->data_len == 2 && memcmp(event->data, "ON", 2) == 0;
    const bool off = event->data_len == 3 && memcmp(event->data, "OFF", 3) == 0;
    if (!on && !off) return;
    for (size_t i = 0; i < channelCount; ++i) {
      if (event->topic_len == strlen(commandTopics[i]) &&
          memcmp(event->topic, commandTopics[i], event->topic_len) == 0) {
        applyCommand(i, on);
        return;
      }
    }
  } else if (id == MQTT_EVENT_ERROR) {
    Serial.println("Local MQTT connection error. Check the broker and credentials.");
  }
}
}  // namespace

bool validRelayMqttProfile(const char *json) {
  BrokerProfile candidate;
  return readProfile(json, candidate);
}

bool configureRelayMqtt(const char *json) {
  if (client) return false;
  if (!json[0]) {
    profile = {};
    return true;
  }
  BrokerProfile candidate;
  if (!readProfile(json, candidate)) return false;
  profile = std::move(candidate);
  return true;
}

void startRelayMqtt(size_t channels, RelayCommand command) {
  if (client || startFailed || !profile.uri.length()) return;
  const bool tls = profile.uri.startsWith("mqtts://");
  const bool plain = profile.uri.startsWith("mqtt://");
  const bool transportConfigured = (tls && profile.ca.length() && profile.timeServer.length()) ||
                                   (plain && profile.allowPlaintext);
  if (channels == 0 || channels > maxChannels || !profile.username.length() ||
      !profile.password.length() ||
      !transportConfigured) {
    startFailed = true;
    Serial.println("Check LocalMqttConfig.h. MQTT is disabled.");
    return;
  }
  if (tls && time(nullptr) < 1704067200) {
    if (!timeRequested) {
      configTime(0, 0, profile.timeServer.c_str());
      timeRequested = true;
      Serial.println("Waiting for local time sync before MQTT TLS.");
    }
    return;
  }

  uint8_t mac[6];
  if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) {
    startFailed = true;
    return;
  }
  snprintf(deviceId, sizeof(deviceId), "smarthome_%02x%02x%02x%02x%02x%02x",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  snprintf(availability, sizeof(availability), "smarthome/%s/availability", deviceId);
  channelCount = channels;
  applyCommand = command;
  for (size_t i = 0; i < channelCount; ++i) {
    const unsigned number = i + 1;
    snprintf(commandTopics[i], sizeof(commandTopics[i]), "smarthome/%s/%u/set",
             deviceId, number);
    snprintf(stateTopics[i], sizeof(stateTopics[i]), "smarthome/%s/%u/state",
             deviceId, number);
  }

  esp_mqtt_client_config_t config = {};
  config.broker.address.uri = profile.uri.c_str();
  config.broker.verification.certificate = tls ? profile.ca.c_str() : nullptr;
  config.credentials.client_id = deviceId;
  config.credentials.username = profile.username.c_str();
  config.credentials.authentication.password = profile.password.c_str();
  config.session.keepalive = 20;
  config.session.last_will.topic = availability;
  config.session.last_will.msg = "offline";
  config.session.last_will.qos = 1;
  config.session.last_will.retain = 1;
  client = esp_mqtt_client_init(&config);
  if (!client || esp_mqtt_client_register_event(client, MQTT_EVENT_ANY, mqttEvent, nullptr) != ESP_OK ||
      esp_mqtt_client_start(client) != ESP_OK) {
    if (client) esp_mqtt_client_destroy(client);
    client = nullptr;
    startFailed = true;
    Serial.println("Could not start local MQTT.");
  }
}

void syncRelayMqtt(const bool *states) {
  if (!client || !connected) return;
  if (announce.exchange(false)) discoverySent = false;
  if (!discoverySent && !publishDiscovery()) return;
  for (size_t i = 0; i < channelCount; ++i) {
    if (!discoverySent || states[i] != lastState[i]) {
      if (!sendRetained(stateTopics[i], states[i] ? "ON" : "OFF")) return;
      lastState[i] = states[i];
    }
  }
  if (!discoverySent) discoverySent = sendRetained(availability, "online");
}
