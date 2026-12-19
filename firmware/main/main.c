#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>

#include "driver/gpio.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "wifi_provisioning/manager.h"
#include "wifi_provisioning/scheme_ble.h"

#include "switch_input.h"

typedef struct {
    gpio_num_t relay;
    gpio_num_t input;
    bool active_low;
} channel_config_t;

static const channel_config_t channels[] = {
    {GPIO_NUM_21, GPIO_NUM_18, true},
    {GPIO_NUM_22, GPIO_NUM_19, true},
    {GPIO_NUM_23, GPIO_NUM_26, true},
    {GPIO_NUM_25, GPIO_NUM_27, true},
};

#define CHANNEL_COUNT (sizeof(channels) / sizeof(channels[0]))

static const char *TAG = "relay";
static switch_input_t inputs[CHANNEL_COUNT];
static bool relay_states[CHANNEL_COUNT];
static atomic_bool provisioned;
static char pairing_code[33];

static void save_setup_complete(bool complete)
{
    nvs_handle_t settings;
    ESP_ERROR_CHECK(nvs_open("setup", NVS_READWRITE, &settings));
    ESP_ERROR_CHECK(nvs_set_u8(settings, "complete", complete));
    ESP_ERROR_CHECK(nvs_commit(settings));
    nvs_close(settings);
}

static bool setup_complete(void)
{
    nvs_handle_t settings;
    ESP_ERROR_CHECK(nvs_open("setup", NVS_READWRITE, &settings));
    uint8_t complete = 0;
    const esp_err_t result = nvs_get_u8(settings, "complete", &complete);
    if (result != ESP_ERR_NVS_NOT_FOUND) {
        ESP_ERROR_CHECK(result);
    }
    nvs_close(settings);
    return complete == 1;
}

static void set_relay(size_t channel, bool on)
{
    ESP_ERROR_CHECK(gpio_set_level(channels[channel].relay,
                                   on != channels[channel].active_low));
    relay_states[channel] = on;
}

static void init_channels(void)
{
    for (size_t i = 0; i < CHANNEL_COUNT; ++i) {
        // Preload the inactive level before enabling the output driver.
        set_relay(i, false);
        ESP_ERROR_CHECK(gpio_set_direction(channels[i].relay, GPIO_MODE_OUTPUT));

        const gpio_config_t config = {
            .pin_bit_mask = 1ULL << channels[i].input,
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_ENABLE,
        };
        ESP_ERROR_CHECK(gpio_config(&config));
        inputs[i].raw_level = gpio_get_level(channels[i].input);
        inputs[i].stable_level = inputs[i].raw_level;
    }
}

static void scan_switches(void *arg)
{
    (void)arg;
    for (;;) {
        const int64_t now_ms = esp_timer_get_time() / 1000;
        for (size_t i = 0; i < CHANNEL_COUNT; ++i) {
            const switch_event_t event = switch_input_update(
                &inputs[i], gpio_get_level(channels[i].input), now_ms,
                i == 0 && atomic_load(&provisioned));

            if (event == SWITCH_RESET_REQUESTED) {
                for (size_t channel = 0; channel < CHANNEL_COUNT; ++channel) {
                    set_relay(channel, false);
                }
                ESP_LOGI(TAG, "Reset gesture accepted; clearing Wi-Fi and restarting");
                save_setup_complete(false);
                ESP_ERROR_CHECK(esp_wifi_restore());
                esp_restart();
            }
            if (event == SWITCH_FLIPPED) {
                set_relay(i, !relay_states[i]);
                ESP_LOGI(TAG, "Channel %u %s", (unsigned)(i + 1),
                         relay_states[i] ? "on" : "off");
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static void load_pairing_code(void)
{
    nvs_handle_t identity;
    ESP_ERROR_CHECK(nvs_open("identity", NVS_READWRITE, &identity));
    size_t length = sizeof(pairing_code);
    esp_err_t result = nvs_get_str(identity, "setup_code", pairing_code, &length);
    if (result == ESP_ERR_NVS_NOT_FOUND) {
        uint32_t random_words[4];
        esp_fill_random(random_words, sizeof(random_words));
        snprintf(pairing_code, sizeof(pairing_code),
                 "%08" PRIx32 "%08" PRIx32 "%08" PRIx32 "%08" PRIx32,
                 random_words[0], random_words[1], random_words[2], random_words[3]);
        ESP_ERROR_CHECK(nvs_set_str(identity, "setup_code", pairing_code));
        ESP_ERROR_CHECK(nvs_commit(identity));
    } else {
        ESP_ERROR_CHECK(result);
    }
    nvs_close(identity);
}

static void network_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_PROV_EVENT) {
        switch (id) {
        case WIFI_PROV_CRED_FAIL:
            ESP_LOGW(TAG, "Wi-Fi setup failed; retry in the provisioning app");
            ESP_ERROR_CHECK(wifi_prov_mgr_reset_sm_state_on_failure());
            break;
        case WIFI_PROV_CRED_SUCCESS:
            save_setup_complete(true);
            atomic_store(&provisioned, true);
            break;
        case WIFI_PROV_END:
            wifi_prov_mgr_deinit();
            ESP_LOGI(TAG, "Provisioning ended; Bluetooth is off");
            break;
        default:
            break;
        }
    } else if (base == WIFI_EVENT && atomic_load(&provisioned) &&
               (id == WIFI_EVENT_STA_START || id == WIFI_EVENT_STA_DISCONNECTED)) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_connect());
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = data;
        ESP_LOGI(TAG, "Wi-Fi connected at " IPSTR, IP2STR(&event->ip_info.ip));
    }
}

static void init_network(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(esp_netif_create_default_wifi_sta() != NULL
                    ? ESP_OK : ESP_ERR_NO_MEM);
    const wifi_init_config_t wifi = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wifi));

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_PROV_EVENT, ESP_EVENT_ANY_ID,
                                               network_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                               network_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                               network_event, NULL));

    const wifi_prov_mgr_config_t provisioning = {
        .scheme = wifi_prov_scheme_ble,
        .scheme_event_handler = WIFI_PROV_SCHEME_BLE_EVENT_HANDLER_FREE_BTDM,
        .wifi_prov_conn_cfg = {.wifi_conn_attempts = 3},
    };
    ESP_ERROR_CHECK(wifi_prov_mgr_init(provisioning));
    bool has_wifi;
    ESP_ERROR_CHECK(wifi_prov_mgr_is_provisioned(&has_wifi));
    if (has_wifi && setup_complete()) {
        atomic_store(&provisioned, true);
        wifi_prov_mgr_deinit();
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
        ESP_ERROR_CHECK(esp_wifi_start());
        return;
    }
    if (has_wifi) {
        // Power may have failed before the previous setup finished.
        ESP_ERROR_CHECK(esp_wifi_restore());
    }

    uint8_t mac[6];
    char name[20];
    ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_WIFI_STA));
    snprintf(name, sizeof(name), "SmartHome_%02X%02X%02X", mac[3], mac[4], mac[5]);
    // Start Wi-Fi hardware before generating the first device secret.
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    load_pairing_code();
    ESP_ERROR_CHECK(wifi_prov_mgr_start_provisioning(
        WIFI_PROV_SECURITY_1, pairing_code, name, NULL));
    ESP_LOGI(TAG, "BLE setup: %s, Security 1, proof of possession: %s",
             name, pairing_code);
}

void app_main(void)
{
    init_channels();
    ESP_ERROR_CHECK(nvs_flash_init());
    init_network();
    ESP_ERROR_CHECK(xTaskCreate(scan_switches, "switches", 4096, NULL, 5, NULL)
                    == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}
