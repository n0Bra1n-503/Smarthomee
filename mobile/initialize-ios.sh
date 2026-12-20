#!/bin/sh
set -eu

cd "$(dirname "$0")"
flutter create --empty --platforms=ios --org com.smarthome --project-name smart_home .

plist=ios/Runner/Info.plist
set_usage_description() {
    key=$1
    description=$2
    if /usr/libexec/PlistBuddy -c "Print :$key" "$plist" >/dev/null 2>&1; then
        /usr/libexec/PlistBuddy -c "Set :$key $description" "$plist"
    else
        /usr/libexec/PlistBuddy -c "Add :$key string $description" "$plist"
    fi
}
set_usage_description NSLocalNetworkUsageDescription 'SmartHome connects to your relay controller on your home Wi-Fi.'
set_usage_description NSCameraUsageDescription 'SmartHome scans the setup QR codes for your relay and home hub.'
set_usage_description NSBluetoothAlwaysUsageDescription 'SmartHome connects to your relay over Bluetooth during setup.'
plutil -lint "$plist"
