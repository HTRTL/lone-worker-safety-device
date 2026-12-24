# Prototype field testing (0.4.6-clock-test)

This build is test-only. It is not a lone-worker monitoring service. Keep normal safety arrangements in place.

## Deploy

Apply this patch to the existing hosted source tree. Rebuild the Coolify application and flash the existing PlatformIO environment `lone-worker-wifi`. Keep your existing private DeviceSecrets.h and server environment; neither belongs in Git. Location tests appear in the owner dashboard navigation after deployment. No database migration is needed.

## Location comparison

With the device idle (no check-in or open incident), privacy off, SIM registered and antenna connected:

1. Open the serial monitor at 115200 baud. Send `M`, wait a second, then send `LOC`.
2. Stay in one known location until the run completes. One explicit vendor cellular lookup is attempted, followed by up to 90 seconds of GNSS observation. This invokes SIMCom's external location service. It does not record audio or create a visit/alert.
3. Open **Location tests** in the dashboard. The report is sent using the existing authenticated Wi-Fi connection; if away from Wi-Fi, the single pending sample is held in RAM until Wi-Fi returns (lost at reboot). Use `DROPLOC` to discard an unsent sample. Turning privacy on discards pending data; it cannot recall an already transmitted report.
4. Enter reference latitude and longitude from a known position, or press Use phone location in the HTTPS dashboard; Safari asks permission and fills the coordinates and reported phone accuracy. Press Save reference only when satisfied; no location is sent merely by granting permission. Phone location is an estimate, not ground truth. Add a label such as outdoors, office, handbag or briefcase. Compare both distances from the reference and acquisition times. A local map preview shows the radius even without a reference. Use Load street map for an optional OpenStreetMap backdrop; this requests tiles for the viewed area (including your IP) directly from the provider. Use synthetic test data only. Zoom/Fit controls work without tiles. Cellular radius is vendor-reported, not a guarantee. GNSS satellite count/HDOP are shown only if supplied in the response; a short-format receiver may not supply them. A GNSS fix must pass the existing clock/freshness check.
5. Try a few separate runs in each environment. Export JSON if you want to retain the comparison locally; handle exports as sensitive location data. Clear results when finished. The server holds at most 100 samples in memory, with a 24-hour visibility limit and expiration on subsequent access; restarting the app clears all samples. The timestamp shown is server receipt time, not the fix time.

## Cellular TLS capability test

With the SIM already registered and attached, use `M` then `TLS` while idle. This uses an isolated modem TLS context (3), the same public trust anchor configured for Wi-Fi, verifies that the modem reports LTE online, the modem clock check (synchronizes and verifies the modem UTC against the ESP32 clock, so connect to Wi-Fi for this bench test), SNI and a GET to the hosted public /health endpoint. It replaces the modem file lw-bench-ca.pem. No bearer token or user data is sent.

Once it completes, send `TLSBAD`. This attempts a GET to Let's Encrypt's expired test-certificate endpoint. Reaching any HTTP response is a failure of this negative test. Failure to reach HTTP is not by itself proof of proper certificate or hostname validation. Send both diagnostic transcripts (with private identifiers removed). A rejected or timed-out modem command may require a full modem power cycle rather than just restarting serial monitor.

Authenticated 4G transport, automatic failover, SMS, and cellular evidence uploading are NOT enabled. Wi-Fi remains the existing authenticated transport. A successful positive probe and failed negative probe alone do not establish hostname verification; we must independently establish that before sending credentials, or use a verified ESP32 TLS client over modem PPP. No insecure fallback is permitted.
