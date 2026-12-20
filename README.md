# Smarthomee

A local-first smart home prototype for a four-channel ESP32 retrofit relay.

- [Arduino sketch](arduino/SmartHomeRelay4/SmartHomeRelay4.ino) for the four-channel controller.
- [Windows factory label station](tools/FACTORY.md) for labeling flashed relays.
- [Home Assistant and Mosquitto setup](arduino/SmartHomeRelay4/README.md) for the local server.
- [Mobile setup](mobile/README.md) for Flutter, iPhone, and Android.
- [ESP-IDF firmware](firmware/README.md) for the separate firmware prototype.

The Arduino controller supports physical switches, BLE Wi-Fi provisioning,
and authenticated local relay control. Generate a separate TLS identity
for each bench device using the instructions in the mobile setup guide.
