"""Generate private SmartHome setup cards locally."""

import argparse
from getpass import getpass
import json
import os
from pathlib import Path
import re
from urllib.parse import urlsplit

import qrcode
from qrcode.exceptions import DataOverflowError


def relay_payload():
    name = input("BLE device name: ").strip()
    pop = getpass("Bench setup code: ").strip()
    if not re.fullmatch(r"PROV_R4_[A-F0-9]{6}", name):
        raise ValueError("Enter the PROV_R4_ name shown in Serial Monitor.")
    if not re.fullmatch(r"[a-f0-9]{32}", pop):
        raise ValueError("Enter the 32-character bench setup code.")
    return {"ver": "v1", "name": name, "pop": pop, "transport": "ble"}


def hub_payload(bench):
    uri = input("Mosquitto URI: ").strip()
    broker = urlsplit(uri)
    expected_scheme = "mqtt" if bench else "mqtts"
    if broker.scheme != expected_scheme or not broker.hostname or broker.username is not None:
        raise ValueError(f"Enter an {expected_scheme}:// URI without credentials.")
    username = input("Dedicated relay broker username: ").strip()
    password = getpass("Broker password: ")
    if not 1 <= len(username.encode()) <= 128 or not 1 <= len(password.encode()) <= 256:
        raise ValueError("Enter a valid broker username and password.")
    profile = {"uri": uri, "username": username, "password": password}
    if bench:
        profile["bench_plaintext"] = True
    else:
        ca = Path(input("Public broker CA certificate (PEM file): ").strip())
        profile["ca"] = ca.read_text(encoding="ascii").strip() + "\n"
        profile["time_server"] = input("LAN NTP server: ").strip()
        if not profile["ca"].startswith("-----BEGIN CERTIFICATE-----") or not profile["time_server"]:
            raise ValueError("A PEM CA certificate and LAN time server are required.")
    return {"type": "smarthome-hub", "version": 1, "mqtt": profile}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kind", choices=("relay", "hub"))
    parser.add_argument("output", type=Path)
    parser.add_argument("--bench-plaintext", action="store_true")
    args = parser.parse_args()
    if args.kind != "hub" and args.bench_plaintext:
        parser.error("--bench-plaintext applies only to hub cards.")
    try:
        payload = relay_payload() if args.kind == "relay" else hub_payload(args.bench_plaintext)
        qr = qrcode.QRCode(error_correction=qrcode.constants.ERROR_CORRECT_L)
        qr.add_data(json.dumps(payload, separators=(",", ":")))
        image = qr.make_image()
        flags = os.O_WRONLY | os.O_CREAT | os.O_EXCL | getattr(os, "O_BINARY", 0)
        with os.fdopen(os.open(args.output, flags, 0o600), "wb") as output:
            image.save(output, format="PNG")
    except (ValueError, OSError, DataOverflowError) as error:
        parser.exit(1, f"Could not create setup card: {error}\n")
    print(f"Created {args.output}. Keep this setup card private.")


if __name__ == "__main__":
    main()
