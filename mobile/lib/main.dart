import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:crypto/crypto.dart';
import 'package:flutter/material.dart';
import 'add_device.dart';

void main() => runApp(const MaterialApp(
      debugShowCheckedModeBanner: false,
      home: RelayScreen(),
    ));

class RelayConnection {
  RelayConnection(this.address, this.code, String fingerprint)
      : _http = HttpClient(context: SecurityContext(withTrustedRoots: false)) {
    _http.findProxy = (_) => 'DIRECT';
    _http.connectionTimeout = const Duration(seconds: 6);
    _http.badCertificateCallback = (certificate, host, port) =>
        host == address &&
        port == 443 &&
        sha256.convert(certificate.der).toString() == fingerprint;
  }

  final String address;
  final String code;
  final HttpClient _http;

  Future<List<bool>> update({int? channel, bool? on}) async {
    final uri = Uri(
      scheme: 'https',
      host: address,
      path: channel == null ? '/api/relays' : '/api/relays/$channel',
    );
    final request = await _http
        .openUrl(channel == null ? 'GET' : 'PUT', uri)
        .timeout(const Duration(seconds: 8));
    request.followRedirects = false;
    request.headers.set(HttpHeaders.authorizationHeader, 'Bearer $code');
    if (channel != null) {
      request.contentLength = 1;
      request.write(on == true ? '1' : '0');
    }
    final response = await request.close().timeout(const Duration(seconds: 8));
    final body = await utf8.decoder.bind(response).join()
        .timeout(const Duration(seconds: 8));
    if (response.statusCode == HttpStatus.unauthorized) {
      throw const FormatException('Check the local control code.');
    }
    if (response.statusCode != HttpStatus.ok) {
      throw HttpException('Device returned HTTP ${response.statusCode}.');
    }
    final values = jsonDecode(body);
    if (values is! List || values.length != 4 || values.any((v) => v is! bool)) {
      throw const FormatException('The device returned invalid relay states.');
    }
    return values.cast<bool>();
  }

  void close() => _http.close(force: true);
}

class RelayScreen extends StatefulWidget {
  const RelayScreen({super.key});

  @override
  State<RelayScreen> createState() => _RelayScreenState();
}

class _RelayScreenState extends State<RelayScreen> {
  final _address = TextEditingController();
  final _fingerprint = TextEditingController();
  final _code = TextEditingController();
  RelayConnection? _device;
  Timer? _timer;
  List<bool>? _states;
  bool _busy = false;
  String? _error;

  void _connect() {
    final address = InternetAddress.tryParse(_address.text.trim());
    final fingerprint = _fingerprint.text.trim().toLowerCase()
        .replaceFirst(RegExp(r'^sha256 fingerprint='), '')
        .replaceAll(':', '');
    final code = _code.text.trim();
    if (address == null || address.type != InternetAddressType.IPv4 ||
        !RegExp(r'^[a-f0-9]{64}$').hasMatch(fingerprint) ||
        !RegExp(r'^[a-f0-9]{32}$').hasMatch(code)) {
      setState(() => _error = 'Enter the device IP, SHA-256 fingerprint, and local control code.');
      return;
    }
    _openConnection(address.address, code, fingerprint);
  }

  Future<void> _addDevice() async {
    final result = await Navigator.of(context).push<Enrollment>(
      MaterialPageRoute(builder: (_) => const AddDevice()),
    );
    if (!mounted || result == null) return;
    _address.text = result.address;
    _fingerprint.text = result.fingerprint;
    _openConnection(result.address, result.code, result.fingerprint);
    if (result.hub) {
      ScaffoldMessenger.of(context).showSnackBar(const SnackBar(
        content: Text('Wi-Fi connected. Check the MQTT devices in Home Assistant.'),
      ));
    }
  }

  void _openConnection(String address, String code, String fingerprint) {
    _disconnect();
    _device = RelayConnection(address, code, fingerprint);
    _code.clear();
    unawaited(_refresh());
    _timer = Timer.periodic(const Duration(seconds: 1), (_) {
      unawaited(_refresh());
    });
  }

  void _disconnect() {
    _timer?.cancel();
    _device?.close();
    setState(() {
      _device = null;
      _states = null;
      _busy = false;
      _error = null;
    });
  }

  Future<void> _refresh({int? channel, bool? on}) async {
    final device = _device;
    if (device == null || _busy) return;
    setState(() => _busy = true);
    try {
      final states = await device.update(channel: channel, on: on);
      if (!mounted || _device != device) return;
      setState(() {
        _states = states;
        _error = null;
      });
    } catch (error) {
      if (!mounted || _device != device) return;
      setState(() {
        _states = null;
        _error = switch (error) {
          HandshakeException() => 'TLS check failed. Verify the device fingerprint.',
          FormatException(:final message) => message,
          _ => 'Unable to reach the relay. Check its IP address and Wi-Fi.',
        };
      });
    } finally {
      if (mounted && _device == device) setState(() => _busy = false);
    }
  }

  @override
  Widget build(BuildContext context) {
    final states = _states;
    return Scaffold(
      appBar: AppBar(title: const Text('SmartHome')),
      body: ListView(
        padding: const EdgeInsets.all(20),
        children: [
          if (_device == null) ...[
            FilledButton(onPressed: _addDevice, child: const Text('Add device')),
            TextField(
              controller: _address,
              keyboardType: const TextInputType.numberWithOptions(decimal: true),
              decoration: const InputDecoration(labelText: 'Device IP address'),
            ),
            TextField(
              controller: _fingerprint,
              autocorrect: false,
              decoration: const InputDecoration(labelText: 'SHA-256 fingerprint'),
            ),
            TextField(
              controller: _code,
              obscureText: true,
              autocorrect: false,
              enableSuggestions: false,
              decoration: const InputDecoration(labelText: 'Local control code'),
            ),
            const SizedBox(height: 16),
            FilledButton(onPressed: _connect, child: const Text('Connect')),
          ] else ...[
            ListTile(
              title: Text(_device!.address),
              subtitle: Text(states != null ? 'Connected locally' : 'Waiting for device'),
              trailing: TextButton(onPressed: _disconnect, child: const Text('Disconnect')),
            ),
            if (states != null)
              for (var i = 0; i < states.length; i++)
                SwitchListTile(
                  title: Text('Channel ${i + 1}'),
                  value: states[i],
                  onChanged: _busy
                      ? null
                      : (on) => unawaited(_refresh(channel: i + 1, on: on)),
                ),
          ],
          if (_error != null)
            Padding(
              padding: const EdgeInsets.only(top: 12),
              child: Text(_error!, style: TextStyle(color: Theme.of(context).colorScheme.error)),
            ),
        ],
      ),
    );
  }

  @override
  void dispose() {
    _timer?.cancel();
    _device?.close();
    _address.dispose();
    _fingerprint.dispose();
    _code.dispose();
    super.dispose();
  }
}
