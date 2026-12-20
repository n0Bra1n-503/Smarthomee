#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiProv.h>
#include <atomic>
#include <driver/gpio.h>
#include <esp_mac.h>
#include <esp_random.h>
#include <esp_wifi.h>
#include <esp_https_server.h>
#include <freertos/semphr.h>
#include <mbedtls/sha256.h>
#include <mbedtls/x509_crt.h>
#include <mutex>
#include "LocalTlsIdentity.h"
#include "RelayMqtt.h"

#if !CONFIG_ESP_PROTOCOMM_SUPPORT_SECURITY_VERSION_1
#error "Select an Arduino ESP32 3.x core with provisioning Security 1 enabled."
#endif

struct ChannelConfig {
  gpio_num_t relayPin;
  uint8_t switchPin;
  bool activeLow;
};

// Bench profile. Confirm the module's input polarity before connecting it.
constexpr ChannelConfig channels[] = {
    {GPIO_NUM_21, 18, true},
    {GPIO_NUM_22, 19, true},
    {GPIO_NUM_23, 26, true},
    {GPIO_NUM_25, 27, true},
};
constexpr size_t channelCount = sizeof(channels) / sizeof(channels[0]);
constexpr size_t resetChannel = 0;  // Channel 1 on the board.
constexpr uint8_t resetFlipCount = 10;
constexpr uint32_t resetWindowMs = 8000;
constexpr uint32_t debounceMs = 35;

struct ChannelState {
  bool relayOn;
  bool rawSwitchLevel;
  bool stableSwitchLevel;
  uint32_t rawChangedAt;
};

ChannelState state[channelCount] = {};
Preferences settings;
bool settingsReady = false;
bool configured = false;
char pairingName[20];
char pairingCode[33];
char factoryDeviceId[13];
bool factoryLabelReady = false;
uint8_t resetFlips = 0;
uint32_t firstFlipAt = 0;
SemaphoreHandle_t relayLock;
bool relayResetInProgress = false;
bool bleFinished = false;
char accessCode[33];
httpd_handle_t localServer = nullptr;
std::mutex enrollmentLock;
String incomingHubProfile;
String pendingHubProfile;
bool hubUploadOpen = false;
bool hubProfileReady = false;
char deviceFingerprint[65];

// The Arduino Wi-Fi callback runs on a separate task. Settings are written
// from setup() and loop(). Relay access from network tasks uses relayLock.
std::atomic<bool> provisioningSucceeded{false};
std::atomic<bool> provisioningFailed{false};
std::atomic<bool> provisioningEnded{false};
std::atomic<bool> ipAcquired{false};

void setRelay(size_t i, bool on) {
  gpio_set_level(channels[i].relayPin, on != channels[i].activeLow);
  state[i].relayOn = on;
}

void setRelayFromMqtt(size_t channel, bool on) {
  xSemaphoreTake(relayLock, portMAX_DELAY);
  if (!relayResetInProgress) setRelay(channel, on);
  xSemaphoreGive(relayLock);
}

void initChannels() {
  for (size_t i = 0; i < channelCount; ++i) {
    // Load the inactive output level before enabling the pin driver.
    setRelay(i, false);
    gpio_set_direction(channels[i].relayPin, GPIO_MODE_OUTPUT);
    pinMode(channels[i].switchPin, INPUT_PULLUP);
    const bool level = digitalRead(channels[i].switchPin) == HIGH;
    state[i].rawSwitchLevel = level;
    state[i].stableSwitchLevel = level;
  }
}

void onNetworkEvent(arduino_event_id_t event) {
  switch (event) {
    case ARDUINO_EVENT_PROV_CRED_SUCCESS:
      provisioningSucceeded = true;
      break;
    case ARDUINO_EVENT_PROV_CRED_FAIL:
      provisioningFailed = true;
      break;
    case ARDUINO_EVENT_PROV_END:
      provisioningEnded = true;
      break;
    case ARDUINO_EVENT_WIFI_STA_GOT_IP:
      ipAcquired = true;
      break;
    default:
      break;
  }
}

bool loadDeviceSecret(const char *key, char (&secret)[33]) {
  if (settings.getString(key, secret, sizeof(secret)) == sizeof(secret)) {
    return true;
  }

  // Wi-Fi has already been started, so the hardware RNG has an RF source.
  constexpr char hex[] = "0123456789abcdef";
  uint8_t bytes[16];
  esp_fill_random(bytes, sizeof(bytes));
  for (size_t i = 0; i < sizeof(bytes); ++i) {
    secret[i * 2] = hex[bytes[i] >> 4];
    secret[i * 2 + 1] = hex[bytes[i] & 0x0f];
  }
  secret[sizeof(secret) - 1] = '\0';
  return settings.putString(key, secret) == sizeof(secret) - 1;
}

bool loadDeviceFingerprint() {
  mbedtls_x509_crt certificate;
  mbedtls_x509_crt_init(&certificate);
  uint8_t hash[32];
  const bool success =
      mbedtls_x509_crt_parse(&certificate,
          reinterpret_cast<const uint8_t *>(deviceCertificate), sizeof(deviceCertificate)) == 0 &&
      mbedtls_sha256(certificate.raw.p, certificate.raw.len, hash, 0) == 0;
  mbedtls_x509_crt_free(&certificate);
  if (!success) return false;
  for (size_t i = 0; i < sizeof(hash); ++i) {
    snprintf(deviceFingerprint + i * 2, 3, "%02x", static_cast<unsigned>(hash[i]));
  }
  return true;
}

esp_err_t enrollmentRequest(uint32_t, const uint8_t *input, ssize_t length,
                            uint8_t **output, ssize_t *outputLength, void *) {
  std::lock_guard<std::mutex> guard(enrollmentLock);
  const char *reply = "invalid";
  char identity[97];
  if (length == 1 && input[0] == 'I' && deviceFingerprint[0] && accessCode[0]) {
    snprintf(identity, sizeof(identity), "%s%s", accessCode, deviceFingerprint);
    reply = identity;
  } else if (length == 1 && input[0] == 'B') {
    incomingHubProfile = "";
    pendingHubProfile = "";
    hubProfileReady = false;
    hubUploadOpen = true;
    reply = "ok";
  } else if (length > 1 && length <= 121 && input[0] == 'D' && hubUploadOpen &&
             incomingHubProfile.length() + length - 1 <= 3000 &&
             memchr(input + 1, 0, length - 1) == nullptr &&
             incomingHubProfile.concat(reinterpret_cast<const char *>(input + 1), length - 1)) {
    reply = "ok";
  } else if (length == 1 && input[0] == 'C' && hubUploadOpen) {
    hubUploadOpen = false;
    if (validRelayMqttProfile(incomingHubProfile.c_str())) {
      pendingHubProfile = std::move(incomingHubProfile);
      hubProfileReady = true;
      reply = "ok";
    }
    incomingHubProfile = "";
  } else if (length == 1 && input[0] == 'S') {
    hubUploadOpen = false;
    incomingHubProfile = "";
    pendingHubProfile = "";
    hubProfileReady = false;
    reply = "ok";
  }
  *output = reinterpret_cast<uint8_t *>(strdup(reply));
  if (!*output) return ESP_ERR_NO_MEM;
  *outputLength = strlen(reply);
  return ESP_OK;
}

bool saveEnrollment() {
  std::lock_guard<std::mutex> guard(enrollmentLock);
  const char *saved = hubProfileReady ? pendingHubProfile.c_str() : "standalone";
  if (settings.putString("hub_profile", saved) != strlen(saved)) return false;
  const bool success = configureRelayMqtt(hubProfileReady ? saved : "");
  pendingHubProfile = "";
  incomingHubProfile = "";
  hubUploadOpen = false;
  hubProfileReady = false;
  return success;
}

bool authenticated(httpd_req_t *request) {
  constexpr char prefix[] = "Bearer ";
  char value[sizeof(prefix) + sizeof(accessCode) - 1];
  if (httpd_req_get_hdr_value_str(request, "Authorization", value, sizeof(value)) != ESP_OK ||
      strlen(value) != sizeof(value) - 1 || strncmp(value, prefix, sizeof(prefix) - 1) != 0) {
    return false;
  }
  unsigned difference = 0;
  for (size_t i = 0; i < sizeof(accessCode) - 1; ++i) {
    difference |= value[sizeof(prefix) - 1 + i] ^ accessCode[i];
  }
  return difference == 0;
}

esp_err_t relayApi(httpd_req_t *request) {
  if (!authenticated(request)) {
    httpd_resp_set_status(request, "401 Unauthorized");
    httpd_resp_sendstr(request, "Unauthorized");
    return ESP_FAIL;
  }

  size_t channel = channelCount;
  char desired = '0';
  if (request->method == HTTP_PUT) {
    constexpr char prefix[] = "/api/relays/";
    const char *id = request->uri + sizeof(prefix) - 1;
    if (strlen(request->uri) != sizeof(prefix) || *id < '1' ||
        static_cast<size_t>(*id - '1') >= channelCount) {
      return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND, "Unknown channel");
    }
    if (request->content_len != 1 || httpd_req_recv(request, &desired, 1) != 1 ||
        (desired != '0' && desired != '1')) {
      httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Expected 0 or 1");
      return ESP_FAIL;
    }
    channel = *id - '1';
  }

  xSemaphoreTake(relayLock, portMAX_DELAY);
  if (relayResetInProgress) {
    xSemaphoreGive(relayLock);
    httpd_resp_set_status(request, "503 Service Unavailable");
    return httpd_resp_sendstr(request, "Reset in progress");
  }
  if (channel < channelCount) {
    setRelay(channel, desired == '1');
  }
  char json[3 + channelCount * 6];
  size_t length = 0;
  json[length++] = '[';
  for (size_t i = 0; i < channelCount; ++i) {
    length += snprintf(json + length, sizeof(json) - length, "%s%s",
                       i == 0 ? "" : ",", state[i].relayOn ? "true" : "false");
  }
  json[length++] = ']';
  json[length] = '\0';
  xSemaphoreGive(relayLock);

  httpd_resp_set_type(request, "application/json");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  return httpd_resp_sendstr(request, json);
}

void startLocalControl() {
  if (localServer || !configured || !bleFinished || WiFi.status() != WL_CONNECTED) {
    return;
  }
  if (!loadDeviceSecret("lan_code", accessCode)) {
    Serial.println("Could not load the local control code.");
    return;
  }
  httpd_ssl_config_t config = HTTPD_SSL_CONFIG_DEFAULT();
  config.servercert = reinterpret_cast<const uint8_t *>(deviceCertificate);
  config.servercert_len = sizeof(deviceCertificate);
  config.prvtkey_pem = reinterpret_cast<const uint8_t *>(devicePrivateKey);
  config.prvtkey_len = sizeof(devicePrivateKey);
  config.httpd.uri_match_fn = httpd_uri_match_wildcard;
  config.httpd.lru_purge_enable = true;
  config.httpd.max_open_sockets = 3;
  config.httpd.recv_wait_timeout = 3;
  config.httpd.send_wait_timeout = 3;
  if (httpd_ssl_start(&localServer, &config) != ESP_OK) {
    Serial.println("Could not start local HTTPS.");
    return;
  }
  httpd_uri_t read = {};
  read.uri = "/api/relays";
  read.method = HTTP_GET;
  read.handler = relayApi;
  httpd_uri_t write = read;
  write.uri = "/api/relays/*";
  write.method = HTTP_PUT;
  if (httpd_register_uri_handler(localServer, &read) != ESP_OK ||
      httpd_register_uri_handler(localServer, &write) != ESP_OK) {
    httpd_ssl_stop(localServer);
    localServer = nullptr;
    Serial.println("Could not register local relay controls.");
    return;
  }
  Serial.printf("Local control code: %s\n", accessCode);
}

void startNetwork() {
  settingsReady = settings.begin("relay4", false);
  if (!settingsReady) {
    Serial.println("Settings unavailable. Physical switches are still active.");
    return;
  }

  WiFi.onEvent(onNetworkEvent);
  WiFi.persistent(true);
  if (!WiFi.mode(WIFI_STA)) {
    Serial.println("Could not start Wi-Fi. Physical switches are still active.");
    return;
  }

  configured = settings.getBool("configured", false);
  if (configured) {
    const String saved = settings.getString("hub_profile", "");
    if (saved.length() && !configureRelayMqtt(saved == "standalone" ? "" : saved.c_str())) {
      configureRelayMqtt("");
      Serial.println("Stored MQTT enrollment is invalid.");
    }
    bleFinished = true;
    WiFi.setAutoReconnect(true);
    WiFi.begin();
    return;
  }

  WiFi.setAutoReconnect(false);
  uint8_t mac[6];
  if (!settings.remove("lan_code") && settings.isKey("lan_code")) {
    Serial.println("Could not clear the previous local control code.");
    return;
  }
  if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK || !loadDeviceSecret("code", pairingCode)) {
    Serial.println("Could not prepare device identity for pairing.");
    return;
  }
  if (!loadDeviceSecret("lan_code", accessCode) || !loadDeviceFingerprint()) {
    Serial.println("Could not prepare local HTTPS credentials for app setup.");
    return;
  }
  snprintf(pairingName, sizeof(pairingName), "PROV_R4_%02X%02X%02X",
           static_cast<unsigned>(mac[3]), static_cast<unsigned>(mac[4]),
           static_cast<unsigned>(mac[5]));
  snprintf(factoryDeviceId, sizeof(factoryDeviceId), "%02X%02X%02X%02X%02X%02X",
           static_cast<unsigned>(mac[0]), static_cast<unsigned>(mac[1]),
           static_cast<unsigned>(mac[2]), static_cast<unsigned>(mac[3]),
           static_cast<unsigned>(mac[4]), static_cast<unsigned>(mac[5]));

  // Start a clean provisioning session, including after an interrupted setup.
#if __has_include(<network_provisioning/manager.h>)
  WiFiProv.initProvision(NETWORK_PROV_SCHEME_BLE, NETWORK_PROV_SCHEME_HANDLER_FREE_BTDM, true);
  if (network_prov_mgr_endpoint_create("smarthome") != ESP_OK) {
    Serial.println("Could not create the BLE enrollment endpoint.");
    return;
  }
  WiFiProv.beginProvision(NETWORK_PROV_SCHEME_BLE,
                          NETWORK_PROV_SCHEME_HANDLER_FREE_BTDM,
                          NETWORK_PROV_SECURITY_1, pairingCode, pairingName,
                          nullptr, nullptr, true);
  if (network_prov_mgr_endpoint_register("smarthome", enrollmentRequest, nullptr) != ESP_OK) {
    Serial.println("Could not register the BLE enrollment endpoint.");
    return;
  }
#else
  WiFiProv.initProvision(WIFI_PROV_SCHEME_BLE, WIFI_PROV_SCHEME_HANDLER_FREE_BTDM, true);
  if (wifi_prov_mgr_endpoint_create("smarthome") != ESP_OK) {
    Serial.println("Could not create the BLE enrollment endpoint.");
    return;
  }
  WiFiProv.beginProvision(WIFI_PROV_SCHEME_BLE,
                          WIFI_PROV_SCHEME_HANDLER_FREE_BTDM,
                          WIFI_PROV_SECURITY_1, pairingCode, pairingName,
                          nullptr, nullptr, true);
  if (wifi_prov_mgr_endpoint_register("smarthome", enrollmentRequest, nullptr) != ESP_OK) {
    Serial.println("Could not register the BLE enrollment endpoint.");
    return;
  }
#endif
  Serial.printf("BLE device: %s\nBench setup code: %s\n", pairingName, pairingCode);
  Serial.printf("Setup QR payload: {\"ver\":\"v1\",\"name\":\"%s\",\"pop\":\"%s\","
                "\"transport\":\"ble\"}\n", pairingName, pairingCode);
  factoryLabelReady = true;
}

void pollFactorySerial() {
  static char command[32];
  static size_t length = 0;
  static bool overflow = false;
  for (size_t count = 0; count < sizeof(command) && Serial.available(); ++count) {
    const int byte = Serial.read();
    if (byte == '\r') continue;
    if (byte == '\n') {
      command[length] = '\0';
      if (!overflow && strcmp(command, "FACTORY_LABEL_V1") == 0) {
        if (factoryLabelReady && !configured) {
          Serial.printf("Factory label payload: {\"device_id\":\"%s\",\"ver\":\"v1\","
                        "\"name\":\"%s\",\"pop\":\"%s\",\"transport\":\"ble\"}\n",
                        factoryDeviceId, pairingName, pairingCode);
        } else {
          Serial.println("Factory label unavailable");
        }
      }
      length = 0;
      overflow = false;
    } else if (length < sizeof(command) - 1) {
      command[length++] = static_cast<char>(byte);
    } else {
      overflow = true;
    }
  }
}

void resetWiFiAndRestart() {
  xSemaphoreTake(relayLock, portMAX_DELAY);
  relayResetInProgress = true;
  for (size_t i = 0; i < channelCount; ++i) {
    setRelay(i, false);
  }
  xSemaphoreGive(relayLock);
  // Keep the setup code, but discard the owner's network settings.
  if (!settingsReady || settings.putBool("configured", false) == 0) {
    Serial.println("Could not save the reset. Check settings and try again.");
    xSemaphoreTake(relayLock, portMAX_DELAY);
    relayResetInProgress = false;
    xSemaphoreGive(relayLock);
    return;
  }
  if (settings.isKey("hub_profile") && !settings.remove("hub_profile")) {
    Serial.println("Could not erase the stored hub profile.");
  }
  if (esp_wifi_restore() != ESP_OK) {
    Serial.println("Wi-Fi storage will be cleared again at provisioning startup.");
  }
  Serial.println("Restarting in BLE pairing mode.");
  Serial.flush();
  ESP.restart();
}

void pollSwitches() {
  const uint32_t now = millis();
  for (size_t i = 0; i < channelCount; ++i) {
    ChannelState &channel = state[i];
    const bool level = digitalRead(channels[i].switchPin) == HIGH;
    if (level != channel.rawSwitchLevel) {
      channel.rawSwitchLevel = level;
      channel.rawChangedAt = now;
    }
    if (level == channel.stableSwitchLevel || now - channel.rawChangedAt < debounceMs) {
      continue;
    }
    channel.stableSwitchLevel = level;
    if (i == resetChannel) {
      if (resetFlips == 0 || now - firstFlipAt > resetWindowMs) {
        firstFlipAt = now;
        resetFlips = 0;
      }
      if (++resetFlips == resetFlipCount) {
        resetFlips = 0;
        Serial.println("Wall switch reset accepted.");
        resetWiFiAndRestart();
        return;
      }
    }
    xSemaphoreTake(relayLock, portMAX_DELAY);
    const bool on = !channel.relayOn;
    setRelay(i, on);
    xSemaphoreGive(relayLock);
    Serial.printf("Channel %u %s\n", static_cast<unsigned>(i + 1),
                  on ? "ON" : "OFF");
  }
}

void setup() {
  initChannels();
  Serial.begin(115200);
  relayLock = xSemaphoreCreateMutex();
  if (relayLock == nullptr) {
    Serial.println("Could not initialize relay control.");
    abort();
  }
  startNetwork();
}

void loop() {
  if (provisioningSucceeded.exchange(false)) {
    configured = saveEnrollment() && settings.putBool("configured", true) != 0;
    if (!configured) {
      Serial.println("Could not save app setup. Returning to BLE pairing.");
      resetWiFiAndRestart();
    }
    WiFi.setAutoReconnect(true);
    Serial.println(configured ? "Wi-Fi setup saved." : "Could not save setup status.");
  }
  if (provisioningFailed.exchange(false) && !configured) {
    Serial.println("Wi-Fi setup failed. Check the 2.4 GHz network and password.");
    // The provisioning session can remain failed until restarted.
    resetWiFiAndRestart();
  }
  if (provisioningEnded.exchange(false)) {
    bleFinished = true;
    Serial.println("BLE provisioning ended.");
    startLocalControl();
  }
  if (ipAcquired.exchange(false)) {
    Serial.print("Wi-Fi IP: ");
    Serial.println(WiFi.localIP());
    startLocalControl();
  }
  pollSwitches();
  if (configured && bleFinished && WiFi.status() == WL_CONNECTED) {
    startRelayMqtt(channelCount, setRelayFromMqtt);
    bool snapshot[channelCount];
    xSemaphoreTake(relayLock, portMAX_DELAY);
    for (size_t i = 0; i < channelCount; ++i) snapshot[i] = state[i].relayOn;
    xSemaphoreGive(relayLock);
    syncRelayMqtt(snapshot);
  }
  pollFactorySerial();
  delay(5);
}
