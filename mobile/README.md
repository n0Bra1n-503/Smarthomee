# SmartHome local relay prototype

The mobile app connects directly to the ESP32 by IP over HTTPS. It pins the
individual board's certificate fingerprint and authenticates commands with a
local control code. It polls the four channel states once a second so changes
from physical switches appear in the app. Connection details stay in memory.

## Firmware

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

On a Mac with Flutter and Xcode installed, run this from the project root:

```sh
sh mobile/initialize-ios.sh
open mobile/ios/Runner.xcworkspace
```

In Xcode, select the **Runner** target and choose your development team under
**Signing & Capabilities**. Connect and unlock your iPhone, trust the Mac,
and enable **Developer Mode** on the phone. Select the iPhone as the run
destination in Xcode and run the app, or use `flutter run` from `mobile`.

Put the iPhone on the same Wi-Fi network as the ESP32. Enter its IP address,
certificate fingerprint, and local control code. Allow **Local Network**
access when iOS asks. If access was denied, enable SmartHome under
**Settings → Privacy & Security → Local Network**.

See [Flutter's iOS setup guide](https://docs.flutter.dev/platform-integration/ios/setup)
for device and signing setup.

## Android

With Flutter and the Android SDK installed, run
`./mobile/Initialize-Android.ps1` once. Then run `flutter run` from
`mobile` with the Android phone connected. Open the app on the same Wi-Fi
network as the relay and enter the ESP32 IP, fingerprint, and local control
code. This prototype uses Serial Monitor for device setup details and the
Espressif provisioning app for BLE.

On a low-voltage bench setup, toggle each channel in the app and verify the
corresponding relay. Flip a wall switch and check that the app updates.
Repeat with the router's internet connection disconnected. Also verify
that an incorrect certificate fingerprint or local control code is rejected.
