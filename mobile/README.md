# SmartHome local relay prototype

The mobile app sets up the ESP32 over Bluetooth and connects directly to it
over HTTPS. It pins the
individual board's certificate fingerprint and authenticates commands with a
local control code. It polls the four channel states once a second so changes
from physical switches appear in the app. Connection details stay in memory.

## QR setup and Home Assistant enrollment

1. Update the ESP32 to the QR-enabled sketch once. An already configured
   relay enters pairing mode after its channel 1 ten-flip reset. In Serial
   Monitor at 115200 baud, find the **BLE device** and **Bench setup code**.
2. Generate the cards locally. From the project root:

   ```sh
   python -m pip install 'qrcode[pil]==8.2'
   mkdir setup-cards
   python tools/setup_qr.py relay setup-cards/relay.png
   python tools/setup_qr.py hub setup-cards/hub.png
   ```

   Enter the device name and setup code for the relay card. For the hub card,
   enter a dedicated Mosquitto device login and the broker details from the
   [Home Assistant guide](../arduino/SmartHomeRelay4/README.md). For the existing
   trusted-LAN port 1883 bench setup, add `--bench-plaintext` to the hub command.
   The encrypted option uses port 8883, the CA certificate, and a LAN time server.

   The setup-code prompt hides input, including pasted text. On macOS you
   can also copy the whole **Setup QR payload:** line from Serial Monitor and
   run `pbpaste | python3 tools/setup_qr.py relay setup-cards/relay.png --from-serial`.
3. In SmartHome, choose **Add device**, scan the relay card, and enter the
   2.4 GHz Wi-Fi details. To add the relay to Home Assistant, also scan the
   hub card and tap **Connect relay and home hub**. To use direct control
   only, leave the hub card blank.
4. Once the board joins Wi-Fi, check **Settings → Devices & services → MQTT**
   in Home Assistant for the four switch entities. The app's Wi-Fi success
   message confirms Wi-Fi only. The ESP32 serial log reports its broker connection.

The hub card contains a reusable broker login. Keep it private, just like
the relay setup card. Use a dedicated relay account without administrator
permissions. This prototype uses the broker account provided by the card.
There is no hub service that issues or revokes a unique broker account
automatically. The ESP32 uses its normal local NVS for the enrollment profile.
The app holds direct-control credentials for the current session.

## Firmware and manual control

1. From the project root, run
   `./arduino/SmartHomeRelay4/New-LocalTlsIdentity.ps1` in PowerShell with
   OpenSSL on PATH. Save the printed SHA-256 fingerprint. Running the script
   again displays the same fingerprint. The generated header contains the
   private key and is ignored by Git. Keep each board's header separate and
   reuse it for that board's firmware updates.
2. Build and upload `SmartHomeRelay4.ino` using ESP32 Dev Module and
   Huge APP. Open Serial Monitor at 115200 baud. If the board already has a
   working Wi-Fi setup, it reconnects. Otherwise, use the existing Espressif
   BLE provisioning flow.
3. Read the device IP and **Local control code** from Serial Monitor. The
   local control code differs from the BLE setup code. A wall-switch reset
   invalidates the local control code. The HTTPS identity is unchanged.

## iPhone

On a Mac with Flutter 3.47 or later and Xcode installed, run this from the
project root. Rerun the setup script for an existing iPhone project to add
the Camera and Bluetooth permission descriptions.

```sh
sh mobile/initialize-ios.sh
open mobile/ios/Runner.xcworkspace
```

In Xcode, select the **Runner** target and choose your development team under
**Signing & Capabilities**. Connect and unlock your iPhone, trust the Mac,
and enable **Developer Mode** on the phone. Select the iPhone as the run
destination in Xcode and run the app, or use `flutter run` from `mobile`.

Put the iPhone on the same Wi-Fi network as the ESP32. Use **Add device**
for QR setup or enter its IP address, certificate fingerprint, and local
control code for manual control. Allow **Local Network**
access when iOS asks. If access was denied, enable SmartHome under
**Settings → Privacy & Security → Local Network**.

See [Flutter's iOS setup guide](https://docs.flutter.dev/platform-integration/ios/setup)
for device and signing setup.

## Android

With Flutter 3.47 or later and the Android SDK installed, run
`./mobile/Initialize-Android.ps1` once. Then run `flutter run` from
`mobile` with the Android phone connected. Open the app on the same Wi-Fi
network as the relay and enter the ESP32 IP, fingerprint, and local control
code for a board already configured, or use **Add device** for QR setup.

On a low-voltage bench setup, toggle each channel in the app and verify the
corresponding relay. Flip a wall switch and check that the app updates.
Repeat with the router's internet connection disconnected. Also verify
that an incorrect certificate fingerprint or local control code is rejected.
