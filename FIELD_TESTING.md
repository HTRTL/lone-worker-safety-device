# Prototype field testing (0.4.8-field-controls)

This build is test-only. It is not a lone-worker monitoring service. Keep normal safety arrangements in place.

## Deploy

Apply this patch to the existing hosted source tree. Rebuild the Coolify application and flash the existing PlatformIO environment `lone-worker-wifi`. Keep your existing private DeviceSecrets.h and server environment; neither belongs in Git. Location tests appear in the owner dashboard navigation after deployment. New SQLite tables are created automatically; keep your existing persistent database volume.

## Location comparison

With the device idle (no check-in or open incident), privacy off, SIM registered and antenna connected:

1. Open the serial monitor at 115200 baud. Send `M`, wait a second, then send `LOC`.
2. Stay in one known location until the run completes. One explicit vendor cellular lookup is attempted, followed by up to 90 seconds of GNSS observation. This invokes SIMCom's external location service. It does not record audio or create a visit/alert.
3. Open **Location tests** in the dashboard. The report is sent using the existing authenticated Wi-Fi connection; if away from Wi-Fi, the single pending sample is held in RAM until Wi-Fi returns (lost at reboot). Use `DROPLOC` to discard an unsent sample. Turning privacy on discards pending data; it cannot recall an already transmitted report.
4. Enter reference latitude and longitude from a known position, or press Use phone location in the HTTPS dashboard; Safari asks permission and fills the coordinates and reported phone accuracy. Press Save reference only when satisfied; no location is sent merely by granting permission. Phone location is an estimate, not ground truth. Add a label such as outdoors, office, handbag or briefcase. Compare both distances from the reference and acquisition times. A local map preview shows the radius even without a reference. Use Load street map for an optional OpenStreetMap backdrop; this requests tiles for the viewed area (including your IP) directly from the provider. Use synthetic test data only. Zoom/Fit controls work without tiles. Cellular radius is vendor-reported, not a guarantee. GNSS satellite count/HDOP are shown only if supplied in the response; a short-format receiver may not supply them. A GNSS fix must pass the existing clock/freshness check.
5. Try a few separate runs in each environment. Export JSON if you want to retain the comparison locally; handle exports as sensitive location data. Clear results when finished. The server now retains up to 1,000 samples across restarts in SQLite, until explicitly cleared. Old volatile samples cannot be recovered. The timestamp shown is server receipt time, not the fix time.

## Cellular TLS capability test

With the SIM already registered and attached, use `M` then `TLS` while idle. This uses an isolated modem TLS context (3), the same public trust anchor configured for Wi-Fi, verifies that the modem reports LTE online, the modem clock check (synchronizes and verifies the modem UTC against the ESP32 clock, so connect to Wi-Fi for this bench test), SNI and a GET to the hosted public /health endpoint. It replaces the modem file lw-bench-ca.pem. No bearer token or user data is sent.

Once it completes, send `TLSBAD`. This attempts a GET to Let's Encrypt's expired test-certificate endpoint. Reaching any HTTP response is a failure of this negative test. Failure to reach HTTP is not by itself proof of proper certificate or hostname validation. Send both diagnostic transcripts (with private identifiers removed). A rejected or timed-out modem command may require a full modem power cycle rather than just restarting serial monitor.

Authenticated 4G transport, automatic failover, SMS, and cellular evidence uploading are NOT enabled. Wi-Fi remains the existing authenticated transport. A successful positive probe and failed negative probe alone do not establish hostname verification; we must independently establish that before sending credentials, or use a verified ESP32 TLS client over modem PPP. No insecure fallback is permitted.

## ESP32 PPP proof (0.4.7-ppp-bench)

Normal firmware still uses Wi-Fi. No change is needed to the server. With a closed visit/incident, no queued events or pending location capture, and recording disarmed (X), enter M, wait at least one second, then send PPPTEST. This deliberately restarts into an isolated, one-shot bench mode. Use independent safety arrangements: normal device functions and alerts are disabled in this mode. The modem's previously established UART1 pins and SMARTY APN are reused. The SIM7600-compatible driver is an experiment with A7670E, not confirmed hardware support.

The benchmark disables Wi-Fi before attempting PPP, checks LTE status, waits for an IP address, starts NTP, and uses ESP32 NetworkClientSecure with existing trust anchor and hostname validation to request the public /health endpoint. Only after a valid health response does it attempt authenticated read-only GET /api/v1/device/config. There is no heartbeat, alert delivery, audio/coordinate upload, or token logged. No insecure TLS fallback or redirect handling.

If successful, fully power cycle to restore normal firmware, then enter M and send PPPCMUX. This repeats the test in command/data multiplexed mode and tries a short GNSS power-state query while connected, followed by another health request. This checks whether shared UART can support simultaneous data and AT command access, but does not yet prove full GNSS or LBS parsing. Full power cycle again when done. If PPP setup fails, retain Wi-Fi firmware and share redacted serial results. Do not rely on this bench mode for lone worker safety.

## Dashboard field controls (0.4.8)

Rebuild/redeploy the server and upload the matching firmware. In **Location tests**, select Run location test or Start 30-minute session (30/60/120/300-second interval between completed or expired jobs). The device polls over authenticated Wi-Fi; a remote request expires after four minutes, and actual tests are serialised. Stop testing cancels pending requests on the next poll. Privacy, incident activity and existing event GNSS take precedence. If a test is interrupted, the request can expire rather than produce a result. A new request is needed after cancellation. Results are separate from alert evidence and persist until deleted; export first. No live location tracking outside a deliberate field-test session. Do not use real client locations.

Arm test recording from the same page, optionally requesting a dashboard copy, for a 30-minute session with 15/30/60/120-second recording duration. Only consenting test speech; never background recording. Physical privacy and local X block the current remote arm; a new dashboard arm is needed. Once armed, an amber/red alert triggers recording rather than a serial command. No remote microphone start. Wi-Fi outage may delay disarm until reconnection or the local lease expiry. Hosted WAV copies require ALLOW_HOSTED_TEST_AUDIO=1; otherwise retain SD originals. WAV copies already sent cannot be recalled. Recording and location controls are prototype features, not safety guarantees.

PPPTEST and PPPCMUX remain independent diagnostics. Normal transport remains Wi-Fi only; no automatic 4G delivery yet. For testing away from home use a configured phone hotspot until cellular transport is proven.
