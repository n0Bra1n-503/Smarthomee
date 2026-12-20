# Home Assistant and Mosquitto

**Mosquitto is the MQTT broker.** It runs on the local Home Assistant machine
and carries commands and state between Home Assistant and the ESP32. Home
Assistant groups all four switches under one device and records their state
changes in its local history when Recorder is enabled.

1. In Home Assistant, add the **MQTT** integration under **Settings →
   Devices & services**. On Home Assistant OS, select the official
   **Mosquitto broker** app when prompted. With Home Assistant Container,
   run Mosquitto separately and point the integration to it.
2. Create a dedicated broker username and password for this relay. The
   official Mosquitto app exposes additional device accounts in its
   `logins` configuration. Give the ESP32 the broker's LAN address.
3. Follow the [QR enrollment guide](../../mobile/README.md#qr-setup-and-home-assistant-enrollment)
   to create the private hub card from those broker settings.
4. Build and upload the sketch with the same local HTTPS identity as before,
   then enroll it from the app.
   After the ESP32 joins Wi-Fi, look for **Connected to local MQTT broker.**
   In Home Assistant's MQTT integration, look for **SmartHome Relay**
   followed by the board suffix.

## Broker transport

- **TLS for installation.** Configure Mosquitto's TLS listener on port
  `8883` with a server certificate and private key. Use username/password
  authentication with that listener (`require_certificate: false` for the
  official Mosquitto app). Set `mqttBrokerUri` to
  `mqtts://<broker-host>:8883`, with a host matching the server certificate,
  paste the broker's public CA certificate into `mqttCaCertificate`, and
  set `mqttTimeServer` to a reachable LAN NTP server. The ESP32 waits for
  time synchronization before starting MQTT so certificate validation works
  with the internet disconnected. Use the CA certificate only in the sketch.
- **Quick bench test.** On a trusted test LAN, use
  `mqtt://<broker-LAN-IP>:1883` and generate the hub card with
  `--bench-plaintext`. This sends the MQTT login and messages without
  encryption. Keep the broker off the public internet.

See [Home Assistant MQTT setup](https://www.home-assistant.io/integrations/mqtt/)
for broker installation and TLS configuration.

## Bench test

With low-voltage loads, toggle each switch in Home Assistant, from its
physical switch, and through the existing HTTPS API if available. Check
that Home Assistant reflects the relay state each time. Disconnect WAN and
repeat. Stop the broker and verify the physical switches still respond.
Restart the broker and verify availability and all four states recover.

For QR-based setup, use the [mobile enrollment guide](../../mobile/README.md#qr-setup-and-home-assistant-enrollment).
The QR path stores broker settings on the device and takes precedence over
the compiled-in bench configuration. The ten-flip gesture removes the stored
broker profile and Wi-Fi credentials. The relay keeps its original setup QR
code. When transferring an enrolled board, the previous owner can revoke its
broker login independently on the hub.
