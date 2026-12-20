"""Read ESP32 factory identity over USB and create a registered relay label."""

import argparse
from contextlib import closing
import hashlib
import json
from pathlib import Path
import re
import sqlite3
import time

from PIL import Image, ImageDraw, ImageFont
import serial
from serial.tools import list_ports

from setup_qr import make_qr_image, make_relay_payload


REQUEST = b"FACTORY_LABEL_V1\n"
PAYLOAD_PREFIX = b"Factory label payload: "
UNAVAILABLE = b"Factory label unavailable"


class LabelError(Exception):
    pass


def parse_identity(response):
    try:
        identity = json.loads(response)
    except (ValueError, UnicodeError):
        raise LabelError("The ESP32 sent invalid factory data.") from None
    if not isinstance(identity, dict) or identity.get("ver") != "v1" or identity.get("transport") != "ble":
        raise LabelError("The ESP32 sent an unsupported factory payload.")
    device_id = identity.get("device_id")
    if not isinstance(device_id, str) or not re.fullmatch(r"[0-9A-F]{12}", device_id):
        raise LabelError("The ESP32 did not report a valid full device ID.")
    try:
        payload = make_relay_payload(identity.get("name"), identity.get("pop"))
    except ValueError as error:
        raise LabelError(str(error)) from None
    if payload["name"] != f"PROV_R4_{device_id[-6:]}":
        raise LabelError("The BLE name does not match the ESP32 device ID.")
    return device_id, payload


def read_identity(port, timeout):
    with serial.Serial(baudrate=115200, timeout=0.2, write_timeout=1) as connection:
        connection.dtr = False
        connection.rts = False
        connection.port = port
        connection.open()
        deadline = time.monotonic() + timeout
        next_request = 0.0
        pending = b""
        while time.monotonic() < deadline:
            if time.monotonic() >= next_request:
                connection.write(REQUEST)
                next_request = time.monotonic() + 0.75
            pending += connection.read(min(connection.in_waiting or 1, 512))
            *lines, pending = pending.split(b"\n")
            for line in lines:
                line = line.strip()
                if line.startswith(PAYLOAD_PREFIX):
                    return parse_identity(line[len(PAYLOAD_PREFIX):])
                if line == UNAVAILABLE:
                    raise LabelError("The relay is already configured or pairing is unavailable.")
            if len(pending) > 1024:
                pending = b""
    raise LabelError("No factory response. Check the port and flash the factory-enabled sketch.")


def make_label(device_id, payload):
    qr = make_qr_image(payload).get_image().convert("RGB")
    label = Image.new("RGB", (qr.width, qr.height + 58), "white")
    label.paste(qr, (0, 0))
    text = ImageDraw.Draw(label)
    font = ImageFont.load_default(size=17)
    text.text((qr.width // 2, qr.height + 12), f"SmartHome Relay {device_id}",
              font=font, fill="black", anchor="mm")
    text.text((qr.width // 2, qr.height + 34), payload["name"],
              font=font, fill="black", anchor="mm")
    return label


def register_label(output_dir, device_id, payload):
    labels = output_dir / "labels"
    labels.mkdir(parents=True, exist_ok=True)
    output = labels / f"{device_id}.png"
    digest = hashlib.sha256(payload["pop"].encode("ascii")).hexdigest()
    with closing(sqlite3.connect(output_dir / "registry.sqlite3", timeout=10)) as registry:
        registry.execute("""
            CREATE TABLE IF NOT EXISTS relay_labels (
                device_id TEXT PRIMARY KEY,
                ble_name TEXT NOT NULL UNIQUE,
                setup_code_hash TEXT NOT NULL UNIQUE,
                created_utc TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP
            )
        """)
        created_file = False
        try:
            with registry:
                registry.execute("BEGIN IMMEDIATE")
                duplicate = registry.execute(
                    "SELECT device_id, ble_name, setup_code_hash FROM relay_labels "
                    "WHERE device_id = ? OR ble_name = ? OR setup_code_hash = ?",
                    (device_id, payload["name"], digest),
                ).fetchall()
                for old_id, old_name, old_digest in duplicate:
                    if old_id == device_id:
                        raise LabelError(f"Duplicate device ID {device_id}. No new label was created.")
                    if old_name == payload["name"]:
                        raise LabelError(f"BLE name {old_name} is already assigned to device {old_id}.")
                    if old_digest == digest:
                        raise LabelError(f"Setup code is already registered to device {old_id}.")
                registry.execute(
                    "INSERT INTO relay_labels (device_id, ble_name, setup_code_hash) VALUES (?, ?, ?)",
                    (device_id, payload["name"], digest),
                )
                with output.open("xb") as image:
                    created_file = True
                    make_label(device_id, payload).save(image, format="PNG")
        except (OSError, sqlite3.Error, ValueError):
            if created_file:
                output.unlink(missing_ok=True)
            raise
    return output


def label_port(port, output_dir, timeout):
    print(f"Reading {port}…", flush=True)
    device_id, payload = read_identity(port, timeout)
    output = register_label(output_dir, device_id, payload)
    print(f"Registered {device_id} ({payload['name']}). Label saved to {output}", flush=True)


def available_ports():
    return list(list_ports.comports())


def choose_port(requested):
    if requested:
        return requested
    all_ports = available_ports()
    usb_ports = [port for port in all_ports if port.vid is not None]
    candidates = usb_ports or all_ports
    if len(candidates) == 1:
        return candidates[0].device
    names = ", ".join(port.device for port in candidates)
    raise LabelError(f"Select the correct COM port with --port. Detected: {names or 'none'}.")


def watch_ports(port, output_dir, timeout):
    print("Waiting for a relay. Unplug it after labeling, then connect the next board.", flush=True)
    seen = set()
    while True:
        ports = {
            item.device for item in available_ports()
            if (item.device.upper() == port.upper() if port else item.vid is not None)
        }
        seen.intersection_update(ports)
        if len(ports) == 1 and ports - seen:
            name = next(iter(ports))
            seen.add(name)
            try:
                label_port(name, output_dir, timeout)
            except (LabelError, OSError, sqlite3.Error, ValueError) as error:
                print(f"Label blocked for {name}: {error}. Reconnect the board to retry.", flush=True)
        time.sleep(0.4)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", help="Windows COM port, for example COM14")
    parser.add_argument("--watch", action="store_true", help="process each newly plugged-in board")
    parser.add_argument("--output-dir", type=Path, default=Path("setup-cards/factory"))
    parser.add_argument("--timeout", type=float, default=12, help="seconds to wait for a board")
    args = parser.parse_args()
    if not 0 < args.timeout <= 120:
        parser.error("--timeout must be greater than zero and at most 120 seconds.")
    try:
        if args.watch:
            watch_ports(args.port, args.output_dir, args.timeout)
        else:
            label_port(choose_port(args.port), args.output_dir, args.timeout)
    except KeyboardInterrupt:
        print("Factory station stopped.")
    except (LabelError, OSError, sqlite3.Error, ValueError) as error:
        parser.exit(1, f"Label blocked: {error}\n")


if __name__ == "__main__":
    main()
