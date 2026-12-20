import 'dart:convert';
import 'dart:typed_data';

import 'package:esp_prov/esp_prov.dart';
import 'package:flutter/material.dart';
import 'package:mobile_scanner/mobile_scanner.dart';
import 'package:universal_ble/universal_ble.dart' show UniversalBle;

typedef Enrollment = ({String address, String code, String fingerprint, bool hub});

class AddDevice extends StatefulWidget {
  const AddDevice({super.key});

  @override
  State<AddDevice> createState() => _AddDeviceState();
}

class _AddDeviceState extends State<AddDevice> {
  final _ssid = TextEditingController();
  final _password = TextEditingController();
  String? _name;
  String? _pop;
  String? _hubProfile;
  bool _busy = false;
  String? _status;
  String? _error;

  Future<void> _scan({required bool hub}) async {
    final text = await Navigator.of(context).push<String>(MaterialPageRoute(
      builder: (_) => _QrScanner(title: hub ? 'Scan home hub card' : 'Scan relay label'),
    ));
    if (!mounted || text == null) return;
    try {
      final qr = jsonDecode(text);
      if (qr is! Map<String, dynamic>) throw const FormatException();
      if (hub) {
        final profile = qr['mqtt'];
        if (qr['type'] != 'smarthome-hub' || qr['version'] != 1 ||
            profile is! Map<String, dynamic> || profile['uri'] is! String ||
            profile['username'] is! String || profile['password'] is! String) {
          throw const FormatException();
        }
        final uri = Uri.tryParse(profile['uri'] as String);
        if (uri == null || uri.host.isEmpty || uri.userInfo.isNotEmpty ||
            !(uri.scheme == 'mqtts' ||
                (uri.scheme == 'mqtt' && profile['bench_plaintext'] == true))) {
          throw const FormatException();
        }
        final encoded = jsonEncode(profile);
        if (utf8.encode(encoded).length > 3000) throw const FormatException();
        setState(() {
          _hubProfile = encoded;
          _error = null;
        });
      } else {
        final name = qr['name'];
        final secret = qr['pop'];
        if (qr['ver'] != 'v1' || qr['transport'] != 'ble' ||
            name is! String || !RegExp(r'^PROV_R4_[A-F0-9]{6}$').hasMatch(name) ||
            secret is! String || !RegExp(r'^[a-f0-9]{32}$').hasMatch(secret)) {
          throw const FormatException();
        }
        setState(() {
          _name = name;
          _pop = secret;
          _error = null;
        });
      }
    } on FormatException {
      setState(() => _error = hub ? 'Invalid home hub card.' : 'Invalid relay setup label.');
    }
  }

  Future<void> _enroll() async {
    final name = _name;
    final secret = _pop;
    final ssid = _ssid.text;
    final passphrase = _password.text;
    final hub = _hubProfile;
    if (name == null || secret == null || ssid.isEmpty ||
        utf8.encode(ssid).length > 32 || utf8.encode(passphrase).length > 64) {
      setState(() => _error = 'Scan the relay and enter valid 2.4 GHz Wi-Fi details.');
      return;
    }
    setState(() {
      _busy = true;
      _status = 'Finding the relay over Bluetooth…';
      _error = null;
    });
    try {
      await UniversalBle.requestPermissions();
      final device = await EspProvisioning().findDevice(name);
      final session = await device.connect(credentials: ProvCredentials.pop(secret));
      Enrollment? completed;
      try {
        final endpoint = session.custom('smarthome');
        Future<String> send(List<int> bytes) async =>
            ascii.decode(await endpoint.send(Uint8List.fromList(bytes)));
        Future<void> requireAck(List<int> bytes) async {
          if (await send(bytes) != 'ok') {
            throw const FormatException('The relay rejected the hub profile.');
          }
        }
        final identity = await send('I'.codeUnits);
        if (!RegExp(r'^[a-f0-9]{96}$').hasMatch(identity)) {
          throw const FormatException('The relay could not provide local setup details.');
        }
        if (hub == null) {
          await requireAck('S'.codeUnits);
        } else {
          await requireAck('B'.codeUnits);
          final bytes = utf8.encode(hub);
          for (var start = 0; start < bytes.length; start += 120) {
            final end = start + 120 < bytes.length ? start + 120 : bytes.length;
            await requireAck([68, ...bytes.sublist(start, end)]);
          }
          await requireAck('C'.codeUnits);
        }

        if (mounted) setState(() => _status = 'Connecting the relay to Wi-Fi…');
        await for (final state in session.wifi.provision(ssid: ssid, passphrase: passphrase)) {
          switch (state) {
            case WifiConnected(:final ip4):
              final address = '$ip4';
              if (!RegExp(r'^\d{1,3}(\.\d{1,3}){3}$').hasMatch(address) ||
                  address == '0.0.0.0') {
                throw const FormatException('The relay did not report its Wi-Fi IP address.');
              }
              completed = (
                address: address,
                code: identity.substring(0, 32),
                fingerprint: identity.substring(32),
                hub: hub != null,
              );
            case WifiFailed(:final reason):
              throw FormatException('Wi-Fi setup failed (${reason.name}). Check the network and password.');
            default:
              break;
          }
          if (completed != null) break;
        }
        if (completed == null) throw const FormatException('Wi-Fi setup did not finish.');
      } finally {
        await session.close();
      }
      if (mounted) Navigator.of(context).pop(completed);
    } on FormatException catch (error) {
      if (mounted) setState(() => _error = error.message);
    } catch (_) {
      if (mounted) {
        setState(() => _error =
            'Setup failed. Check Bluetooth permission and make sure the relay is in pairing mode.');
      }
    } finally {
      if (mounted) setState(() { _busy = false; _status = null; });
    }
  }

  @override
  Widget build(BuildContext context) => PopScope(
    canPop: !_busy,
    child: Scaffold(
      appBar: AppBar(title: const Text('Add device')),
      body: ListView(
        padding: const EdgeInsets.all(20),
        children: [
          OutlinedButton(
            onPressed: _busy ? null : () => _scan(hub: false),
            child: Text(_name == null ? 'Scan relay label' : 'Relay: $_name'),
          ),
          if (_name != null) ...[
            TextField(
              controller: _ssid, enabled: !_busy, autocorrect: false,
              decoration: const InputDecoration(labelText: '2.4 GHz Wi-Fi name'),
            ),
            TextField(
              controller: _password, enabled: !_busy, obscureText: true,
              autocorrect: false, enableSuggestions: false,
              decoration: const InputDecoration(labelText: 'Wi-Fi password'),
            ),
            const SizedBox(height: 12),
            OutlinedButton(
              onPressed: _busy ? null : () => _scan(hub: true),
              child: Text(_hubProfile == null ? 'Scan home hub card (optional)' : 'Replace home hub card'),
            ),
            if (_hubProfile != null)
              TextButton(
                onPressed: _busy ? null : () => setState(() => _hubProfile = null),
                child: const Text('Set up without a hub'),
              ),
            FilledButton(
              onPressed: _busy ? null : _enroll,
              child: Text(_hubProfile == null ? 'Connect relay to Wi-Fi' : 'Connect relay and home hub'),
            ),
          ],
          if (_status != null) Text(_status!),
          if (_error != null)
            Text(_error!, style: TextStyle(color: Theme.of(context).colorScheme.error)),
        ],
      ),
    ),
  );

  @override
  void dispose() {
    _ssid.dispose();
    _password.dispose();
    super.dispose();
  }
}

class _QrScanner extends StatefulWidget {
  const _QrScanner({required this.title});
  final String title;

  @override
  State<_QrScanner> createState() => _QrScannerState();
}

class _QrScannerState extends State<_QrScanner> {
  bool _seen = false;

  @override
  Widget build(BuildContext context) => Scaffold(
    appBar: AppBar(title: Text(widget.title)),
    body: MobileScanner(onDetect: (capture) {
      if (_seen) return;
      for (final barcode in capture.barcodes) {
        final value = barcode.rawValue;
        if (value == null || barcode.format != BarcodeFormat.qrCode) continue;
        _seen = true;
        Navigator.of(context).pop(value);
        break;
      }
    }),
  );
}
