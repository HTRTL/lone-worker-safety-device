# Local v0.2 test API contract
Base: HTTPS port 8443, CA supplied by setup.py. Header Authorization:
Bearer generated DEVICE_TOKEN. Device identity bound to token (LW-001).
No coordinates, transcripts, filenames, audio bytes, real SOS, or phone numbers
accepted. Response TEST only. Use Content-Type application/json on writes.
All identifiers are per-device integers in this bench build.

POST /api/v1/device/events
```json
{"test":true,"id":1,"type":"alert.concern","visit":0,"incident":1,"privacy":false,"uptime_ms":12000}
```
Types: visit.started (visit=id), visit.ended, visit.overdue_local (visit
requires previous start), alert.concern, alert.sos_test (incident positive;
first alert uses id, subsequent escalation reuses incident). Incidents never
downgrade SOS while open. Visit events require incident=0. Alert visit=0 means
not checked in. Event uptime is a local number, not timestamp.
202 receipt:
```json
{"id":1,"state":"accepted","acknowledged":false,"incident_resolved":false,"test":true,"duplicate":false}
```
Identical repeat returns same receipt with duplicate:true; conflicting content
returns 409. GET /api/v1/device/events/1/status returns same status without
duplicate. Receipts do not indicate external delivery or emergency response.

GET /api/v1/device/config
```json
{"test":true,"version":1,"visit_seconds":120,"record_seconds":30,"heartbeat_seconds":15,"location_mode":"disabled_bench","privacy_switch":true}
```
POST /api/v1/device/config-ack
```json
{"test":true,"version":1}
```
200 {"test":true,"applied":true}; stale version rejected.
POST /api/v1/device/heartbeat
```json
{"test":true,"battery":80,"volts":4.0,"privacy":false,"firmware":"0.2.0-wifi-test","storage":"ready","queue_count":0,"recording":false,"applied_version":1}
```
Battery/volts may be null when invalid; storage ready/fault/unknown.
200 {"test":true,"config_version":1,"server_time":1797940000}
This service does not act as an emergency intermediary. Device firmware only
contacts the local endpoint and NTP time services. Dashboard uses separate
localhost session + CSRF token. Source is the full working contract for portal
endpoints; real-tenant, external connector, evidence and GNSS endpoints deferred.
