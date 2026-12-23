# Hosted prototype (Coolify)

The checked-in `compose.yaml` is still the Mac bench setup. For a new,
separate hosted test deployment use `compose.hosted.yaml` **by itself**.
Do not combine the two Compose definitions.

## 1. Create the app in Coolify

- Create a new resource from the private GitHub repository (using your
  GitHub App or a read-only deploy key).
- Select the Docker Compose build pack, repository root, and
  `/compose.hosted.yaml` as the Compose file.
- Configure a DNS record for a dedicated hostname pointing at the Coolify
  proxy; configure the operations service domain as
  `https://worker.example.com:8080` (replace the example hostname). The
  suffix selects the **internal** port, while the public URL uses HTTPS 443.
- Set these runtime environment variables (not build arguments):

  | Variable | Value |
  |---|---|
  | PUBLIC_HOST | worker.example.com (hostname only) |
  | OWNER_PASSWORD | unique random password, 24+ characters |
  | DEVICE_TOKEN | unique random bearer token, 43+ characters |
  | ALLOW_HOSTED_TEST_AUDIO | 0 (default; 1 only for synthetic recordings) |

  Generate each secret separately with `openssl rand -hex 32`. Keep both
  in your password manager; never commit them. Use new hosted credentials,
  not local credentials. No server certificate or local `.env` is required.
- Enable HTTPS and HTTP-to-HTTPS redirection in the proxy; leave the
  container port unpublished. Only the trusted proxy and trusted Docker
  network peers should be able to reach container port 8080.
- Deploy. Check logs for the hosted-mode startup message and the service's
  named volume mounted at /data. This contains a new SQLite database,
  separate from the local one. Do not scale replicas with this SQLite design.

The application expects the proxy to preserve the Host header and set
`X-Forwarded-Proto: https`. The forwarding header is only trustworthy on
a private backend reached through a trusted proxy. Never publish port 8080
directly or allow untrusted workloads onto this backend network.
The app requires the configured hostname, HTTPS forwarding, secure
session cookies, exact browser origin on POST, session CSRF, and separate
device bearer authentication. Login attempts are globally limited to ten
per minute (a deliberate trade-off for this single-owner bench app).

## 2. Verify the deployment before plugging in a device

From the Mac (replace hostname):

```sh
BASE=https://worker.example.com
curl -fsS "$BASE/health"
curl -i "$BASE/portal/snapshot"
curl -i "$BASE/api/v1/device/config"
```

The first returns HTTP 200 with `{"ok": true, "test": true}`; both other
requests must return 401. A browser should show a valid HTTPS certificate
and the owner login. Use the generated hosted password with username
`owner`. Do not bypass a certificate warning. Check HTTP redirection:
`curl -I http://worker.example.com/` should redirect to HTTPS.

Next test the authenticated device endpoint from your Mac, without
putting the token in shell history:

```sh
# zsh (Mac)
read -rs 'LW_TOKEN?Hosted device token: '; echo
curl -fsS -H "Authorization: Bearer $LW_TOKEN" "$BASE/api/v1/device/config"
unset LW_TOKEN
```

Expect the TEST configuration JSON. Do not paste credentials or this
authorization header into chat.

## 3. Firmware next

After the hosted URL and certificate have been verified, configure
`DeviceSecrets.h` locally with the HTTPS base URL (no trailing slash),
the new hosted token, and a verified trust anchor for the public server
certificate chain. Keep the existing Wi-Fi details. Don't use the old
local CA, a random downloaded certificate, or setInsecure(). Keep the
local secrets file backed up privately if you need to switch back.

Check the hosted path first over Wi-Fi; this deployment does not implement
cellular delivery. The next firmware increment will test authenticated,
certificate-verified modem HTTPS before enabling any 4G fallback.

## Scope and limitations

This is a private engineering test deployment, **not a production service
or emergency response system**. Use synthetic incidents and only your
own deliberately supplied test locations. No real worker/client data.
Test audio upload is disabled in hosted mode unless manually enabled.
Routine visit locations remain volatile; test alert evidence is saved in
the DB and has no automated retention policy yet. The hosted DB is not
application-layer encrypted and has no production access controls or
backup policy. Delete test data after the trial. Do not import existing
local recordings or databases. Restrict dashboard access further at your
proxy if feasible while leaving device API bearer authentication working.

The Python server is suitable for a limited single-owner trial, not
arbitrary public load. It is not a hardened Internet service. Keep the
host/patched proxy up to date, restrict network access to the container,
and stop the deployment when not testing.

## Regression tests

```sh
python3 tests/integration.py
python3 tests/hosted.py
```

The first starts local TLS; the second exercises hosted routing with
emulated trusted proxy headers (does not verify a real Coolify certificate).
Both need host port 8080 free, and local tests also need 8443.
