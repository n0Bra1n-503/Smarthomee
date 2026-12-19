idf_component_register(SRCS "main.c" "switch_input.c" INCLUDE_DIRS "."
    PRIV_REQUIRES esp_driver_gpio esp_event esp_netif esp_timer esp_wifi
                  nvs_flash wifi_provisioning)
