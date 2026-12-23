# Lone worker local operations — v0.2.0 TEST

One Docker Compose service, one SQLite database on a persistent named volume,
a localhost-only owner dashboard and a certificate-verified HTTPS API for the
physical ESP32 on your LAN. Three virtual devices included. No emergency
response, no outside notification providers, no GPS collection or uploaded
audio. Do not expose this publicly or use for real worker safety.

## 1. Start on macOS

Requires Docker Desktop (Apple Silicon or Intel), Python 3 and OpenSSL on your Mac.
Open Terminal in the extracted folder. Find your Mac's actual Wi-Fi IPv4 address
(System Settings > Wi-Fi > Details > TCP/IP). On many Macs this also works:
```sh
ipconfig getifaddr en0
```
Then substitute your own IP address:
```sh
python3 setup.py 192.168.1.123
docker compose up -d --build
docker compose logs -f
```
The setup script prompts for the 2.4 GHz SSID and Wi-Fi password locally. If
you want to try only the browser demo, use the same command with
`--no-wifi-prompt`. You can fill the generated DeviceSecrets.h later, locally.
It generates a random owner password (printed in Terminal, also in .env), a
device bearer token, local CA and TLS certificate, plus a firmware secrets
header. It never uploads these. Rerun with new IP if the Mac's address changes;
same credentials and CA are preserved, server leaf certificate regenerated.
Restart the container after certificate changes (`docker compose up -d --force-recreate`)
and reflash changed API endpoint. Do not share .env, tls/ca.key, tls/server.key
or DeviceSecrets.h. No need to trust this CA in macOS system keychain.

Open http://localhost:8081 and sign in as **owner**, using the generated password.
API is available at https://YOUR_MAC_IP:8443, with only device endpoints exposed.
Docker host port 8081 is bound to loopback; 8443 is bound to the chosen LAN address.
If macOS firewall prompts, allow Docker Desktop's incoming connections on your
trusted LAN only. Never port-forward either port. Keep on private home network.
Stop: `docker compose down` (data retained). Do not use `down -v` while testing
the same physical firmware identity; that erases the event ledger.

## 2. Try the simulator

Select a virtual device on Overview, press green for check-in, amber for a
welfare concern, red for a TEST SOS. Acknowledge each event; resolve incident.
These are functional local API events using the same transaction/event handler as
the device. Virtual battery and online/offline controls are status simulations,
not a full network-loss/outbox simulator. Simulated button clicks send immediately.
Use Activity to inspect event receipts and Devices to view battery/last seen.
Settings edits the visit duration (60–10800 seconds) for new visits. Configuration
version and applied version are visible. No actual user account provisioning/
assignment edits or fine-grained role permissions in this first local stack;
one owner login and preseeded dummy workers only.

## 3. Flash the physical board (v0.2.0 Wi-Fi TEST)

The existing v0.1.0 offline sketch stays unchanged in the parent project. This
archive includes a new sketch in firmware/LoneWorkerWifi/. Run setup first so
DeviceSecrets.h is generated alongside the .ino. Open **LoneWorkerWifi.ino** in
Arduino IDE. Use the earlier working ESP32S3 Dev Module profile:
16 MB flash, 16M Flash (3MB APP/9.9MB FATFS), OPI PSRAM, USB CDC on boot disabled,
Hardware CDC and JTAG, 115200 Serial Monitor; keep flash erase disabled.
Libraries: Adafruit DRV2605 + BusIO as before, plus **ArduinoJson 7.x** via
Library Manager. ESP32 Arduino core 3.3.12.

Use USB power with cell removed for this initial flash; charging verification
is still outstanding. Do not charge the cell until voltage and termination
have been verified independently. Turn off battery power and disconnect USB
before inserting/removing cell. Same wiring as v0.1.0; no SIM needed.
Network operations run in a separate FreeRTOS worker, retaining certificate
validation, with no insecure fallback. ESP32 uses the local CA and NTP for
certificate validity (pool.ntp.org/time.google.com; requires reachable time
service; no worker data sent to NTP). Make sure Mac and ESP32 can talk on the
same LAN (avoid guest isolation; board requires 2.4 GHz Wi-Fi).

Serial commands:
- S status
- B battery and LED preview
- R arm test audio recording, local only; consenting synthetic speech only
- X stop/disarm test audio
Mock serial acknowledgement commands removed: use the dashboard.

First Wi-Fi build uses a new NVS namespace lwwifi01 so old mock receipts are
not sent to the real local API. It does not erase old bench state or WAVs.
New queue persists across normal reflashes and reboots. The wire IDs are
per-device local integers, not production UUIDs; do not erase NVS or reset
database independently while reusing that identity. Conflicting IDs are
rejected, not silently overwritten. New data arrives as received time only
(offline event time is unknown; uptime is not UTC). Server visit deadlines
are calculated from receipt; device local deadline uses monotonic time with
applied configuration for the next visit. Rebooted visit's local deadline
remains unknown as in v0.1.0. Recording remains disarmed after reboot and
plaintext on SD. No evidence upload/retrieval endpoint exists.

## 4. Acceptance run

1. Boot the board, wait for Wi-Fi/NTP/TLS. Check LW-001 in Devices for online,
   battery, voltage and firmware version. A heartbeat is sent every ~15s.
2. Hold green 600ms. Dashboard should show one visit (polls every 2.5s).
3. Send R, hold amber 600ms. Local vibration is separate from later API receipt.
   Confirm an incident and a local recording. Hold red 1500ms to escalate.
4. Acknowledge every individual alert in the dashboard. Physical device should
   poll receipts and play short-long-short. Resolve incident; recording and
   visit are independent. If more than one event, acknowledgements are
   separately polled. Checkout with green.
5. Disconnect Wi-Fi or stop the container. Trigger an alert. Device should
   queue locally and warn unconfirmed; no false network acceptance. Restore
   service; delivery retries back off up to 30s and uses the same local ID.
6. Check saved WAV only after power off, SD removed. No audio or transcript
   arrives on backend. Low battery/voltage is diagnostic, not actual charging
   status. Only test data in the dashboard.
7. Change visit duration in Settings, observe config applied version then
   start a new visit. If server config changes while offline, server and local
   deadlines can differ until next fresh visit.

Troubleshooting: code -100 = Wi-Fi not associated; -101 = TLS clock not ready;
-102 = invalid client setup; other negative values = HTTPClient or transport
failure; 401 = token invalid; 409 = sequence/link conflict; 422 = schema/config
rejected. Do not turn off TLS verification. Check IP, CA, local firewall, NTP,
and serial logs. If Docker Desktop reports LAN port bind errors, confirm IP
still belongs to Mac and 8443 is unused. Dashboard cannot contact device
directly; device initiates all communication.

## 5. API / repository

```
GET  /api/v1/device/config
POST /api/v1/device/config-ack
POST /api/v1/device/heartbeat
POST /api/v1/device/events
GET  /api/v1/device/events/{id}/status
```
Bearer token from generated DeviceSecrets.h. All requests over TLS; no HTTP
fallback. JSON requires test:true; no coordinate/audio/text fields accepted.
See API.md and tests/integration.py for exact contract. Server marks API
receipt when SQLite commits. Manager acknowledgement separate from API
acceptance and incident resolution. No external delivery or escalation yet.

Architecture: Python 3.12 stdlib HTTP/SQLite server, static JS/CSS dashboard,
no runtime framework dependencies, no Redis; single native multiarch Python
base container. Chosen to validate local workflow in the current environment
(no PHP/Composer or Docker available here); eventual Laravel migration can
use the same endpoint contracts. Not a hardened HTTP server, no multi-tenant
isolation/production session controls/retention automation, no real integration
credentials. The local DB retains synthetic event/visit/incident/audit metadata
until explicitly managed. Production must add appropriate data minimisation,
retention, identity and authorisation, signed evidence and transport validation.

## 6. Verification

```sh
python3 tests/integration.py
node --check app/static/app.js
```
These passed in the development environment; integration test launches the
server with temporary credentials and database, validates real HTTPS with the
local CA, checks owner session/device auth, duplicate/conflict handling, TEST-only
payload validation, visits, alert escalation, acknowledgement and resolution,
configuration, heartbeat and simulator separation. Run with ports 8080 and 8443
free. Browser rendering couldn't be verified here (Chromium executable absent).
No Docker build or ESP32 compile/upload was possible in this environment;
these are the next acceptance gates on your Mac. Only v0.1.0 was previously
compiled/flashed by you. This is not production security or safety validation.

## Hosted test deployment

See [HOSTING.md](HOSTING.md) for the separate Coolify Compose configuration.
The local default is unchanged. Hosted mode requires a trusted HTTPS reverse
proxy and new credentials; 4G delivery is not enabled by this server change.
