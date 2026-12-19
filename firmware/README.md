# SmartHome four-channel relay firmware

This is a low-voltage bench prototype for a classic ESP32 Dev Module. The
channel table in `main/main.c` is the hardware profile. The firmware derives
its channel count from that table so other boards can supply a different
profile.

| Channel | Relay control GPIO | Physical switch GPIO |
| --- | --- | --- |
| 1 | 21 | 18 |
| 2 | 22 | 19 |
| 3 | 23 | 26 |
| 4 | 25 | 27 |

Verify the pinout of your specific dev board and the relay module's 3.3 V input
compatibility and polarity. The example profile assumes active-low relay inputs.
Use an appropriate driver and hardware bias that holds each relay inactive
while the ESP32 is starting or resetting. Firmware sets the inactive level
before enabling each output, and initializes all four channels to off.
For a low-voltage dry contact, the input uses an internal pull-up and reads low
when the contact closes to ESP32 ground. Keep mains wiring out of bench tests.

## Build and bring-up

From an activated ESP-IDF 5.4.2 terminal, run these commands in this directory.

```powershell
idf.py set-target esp32
idf.py build
idf.py -p COM5 flash monitor
```

Replace `COM5` with the actual ESP32 port. First boot advertises as
`SmartHome_XXXXXX`. Use an Espressif BLE provisioning client with Security 1
and the per-device proof of possession printed in the serial monitor. Use a
2.4 GHz Wi-Fi network. The monitor reports when the device gets an IP address
and when provisioning ends. A previously configured ESP32 tries to reconnect
to its saved Wi-Fi after reboot, with Bluetooth off.

The serial setup code is for bench use. A shipped unit should give its owner
the code through a device label and keep it out of logs.

## Wall switch reset

After setup, flip the **channel 1** physical switch **ten times within eight
seconds**. Each stable change of position counts as one flip. Changes to
channels 2–4 never contribute. The tenth flip turns all relays off, clears the
saved Wi-Fi configuration, and restarts the ESP32 in BLE pairing mode. The
unit keeps its original setup code. The switch works without Wi-Fi, including
when the old router has been removed.

For bench verification, flip each switch and check that only its own relay
changes. Try nine flips, ten spread across multiple switches, and ten with
more than eight seconds between the first and last. Then try ten valid flips
with the router off. Verify all relays are off after reboot and the same
device is discoverable over BLE.

This milestone includes physical switching and BLE-to-Wi-Fi setup. The
authenticated local relay-control API and Flutter client are the next
integration step.
