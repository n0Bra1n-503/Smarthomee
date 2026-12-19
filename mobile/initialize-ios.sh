#!/bin/sh
set -eu

cd "$(dirname "$0")"
flutter create --empty --platforms=ios --org com.smarthome --project-name smart_home .

plist=ios/Runner/Info.plist
key=NSLocalNetworkUsageDescription
description='SmartHome connects to your relay controller on your home Wi-Fi.'
if /usr/libexec/PlistBuddy -c "Print :$key" "$plist" >/dev/null 2>&1; then
    /usr/libexec/PlistBuddy -c "Set :$key $description" "$plist"
else
    /usr/libexec/PlistBuddy -c "Add :$key string $description" "$plist"
fi
plutil -lint "$plist"
