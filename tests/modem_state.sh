#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
# Compile a copy of the headers to make local DeviceSecrets.h inaccessible.
cp firmware/LoneWorkerWifi/LocationTest.h firmware/LoneWorkerWifi/TlsBench.h firmware/LoneWorkerWifi/GnssParse.h "$tmp/"
cp tests/modem-stubs/TestSecrets.fixture "$tmp/DeviceSecrets.h"
c++ -std=c++17 -Itests/modem-stubs -I"$tmp" tests/modem_state.cpp -o "$tmp/test"
"$tmp/test"
