# Windows factory label station

The station reads a factory-enabled four-channel ESP32 over USB and saves a
printable PNG. Its QR uses the same format as the relay card already accepted
by **Add device** in the SmartHome app.

## First-time setup

From the project root in PowerShell, install the dependencies:

```powershell
python -m pip install --user -r .\tools\factory-requirements.txt
```

Flash the latest Arduino sketch on each new board. Use the board's own
`LocalTlsIdentity.h` when building its firmware. Leave the board in first-boot
pairing mode and close Arduino Serial Monitor so the station can open the COM
port. The tool requests the identity from the running sketch, so an operator
doesn't have to capture the boot log or paste a setup secret. A board on
older firmware needs the updated sketch first. A test board that has already
joined Wi-Fi must return to pairing mode before it will answer the request.

## Label a board

```powershell
python .\tools\factory_labels.py --port COM14
```

Use the correct COM port from Device Manager or Arduino IDE. You can omit
`--port` when only one USB serial device is connected. To process boards
continuously, add `--watch` and plug in one board at a time. If the COM
number changes between boards, omit `--port` in watch mode. Unplug each
board after its label is saved, then connect the next. Stop with **Ctrl+C**.

The PNG goes to `setup-cards/factory/labels/<DEVICE-ID>.png` and includes
the human-readable board ID. Before packing, attach the matching label and
verify it on the intended board with the app. Keep the PNGs private because
the QR contains the relay setup secret.

The persistent SQLite registry is
`setup-cards/factory/registry.sqlite3`. It blocks a repeated full device ID,
an overlapping BLE name, or reuse of a setup secret. Reconnecting a registered
board reports a duplicate instead of creating or overwriting a label. Use
the same registry for the whole production batch. Separate local registries
cannot detect each other's duplicates. Back up the registry and labels
together. If a label file already exists without a matching registry entry,
the tool blocks the export so the operator can reconcile it before packing.

The station creates labels for firmware already flashed on the board.
Firmware flashing, certificate generation, and sending PNGs to a printer
remain separate operations.
