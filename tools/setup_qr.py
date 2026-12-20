"""Generate private SmartHome setup cards locally."""

import argparse
from getpass import getpass
import json
import os
from pathlib import Path
import re
import sys
from urllib.parse import urlsplit

import qrcode
from qrcode.exceptions import DataOverflowError


def relay_payload(from_serial):
    if from_serial:
        marker = "Setup QR payload:"
        payloads = {
            line.split(marker, 1)[1].strip()
            for line in sys.stdin
            if marker in line
        }
        if len(payloads) != 1:
            raise ValueError("Copy one complete Setup QR payload line from Serial Monitor.")
        payload = json.loads(payloads.pop())
        if not isinstance(payload, dict) or payload.get("ver") != "v1" or payload.get("transport") != "ble":
            raise ValueError("The Serial Monitor line is not a relay setup payload.")
        name = payload.get("name")
        pop = payload.get("pop")
    else:
        name = input("BLE device name: ").strip()
        pop = getpass("Bench setup code: ").strip()
    return make_relay_payload(name, pop)


def make_relay_payload(name, pop):
    if not isinstance(name, str) or not re.fullmatch(r"PROV_R4_[A-F0-9]{6}", name):
        raise ValueError("Enter the PROV_R4_ name shown in Serial Monitor.")
    if not isinstance(pop, str) or not re.fullmatch(r"[a-f0-9]{32}", pop):
        raise ValueError("Enter the 32-character bench setup code.")
    return {"ver": "v1", "name": name, "pop": pop, "transport": "ble"}


def make_qr_image(payload):
    qr = qrcode.QRCode(error_correction=qrcode.constants.ERROR_CORRECT_L)
    qr.add_data(json.dumps(payload, separators=(",", ":")))
    return qr.make_image()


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
    parser.add_argument("--from-serial", action="store_true",
                        help="read the relay's Setup QR payload line from standard input")
    args = parser.parse_args()
    if args.kind != "hub" and args.bench_plaintext:
        parser.error("--bench-plaintext applies only to hub cards.")
    if args.kind != "relay" and args.from_serial:
        parser.error("--from-serial applies only to relay cards.")
    try:
        payload = relay_payload(args.from_serial) if args.kind == "relay" else hub_payload(args.bench_plaintext)
        image = make_qr_image(payload)
        flags = os.O_WRONLY | os.O_CREAT | os.O_EXCL | getattr(os, "O_BINARY", 0)
        with os.fdopen(os.open(args.output, flags, 0o600), "wb") as output:
            image.save(output, format="PNG")
    except (ValueError, OSError, DataOverflowError) as error:
        parser.exit(1, f"Could not create setup card: {error}\n")
    print(f"Created {args.output}. Keep this setup card private.")


if __name__ == "__main__":
    main()
