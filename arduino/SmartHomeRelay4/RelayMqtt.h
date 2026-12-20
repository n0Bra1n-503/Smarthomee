#pragma once

#include <stddef.h>

using RelayCommand = void (*)(size_t channel, bool on);

bool validRelayMqttProfile(const char *json);
bool configureRelayMqtt(const char *json);
void startRelayMqtt(size_t channels, RelayCommand command);
void syncRelayMqtt(const bool *states);
