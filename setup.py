#!/usr/bin/env python3
"""Run locally, not in container. Creates a private CA and bench credentials."""
import argparse, getpass, ipaddress, json, os, pathlib, secrets, subprocess
ROOT=pathlib.Path(__file__).resolve().parent
os.chdir(ROOT)
os.umask(0o077)
p=argparse.ArgumentParser()
p.add_argument("lan_ip",help="Mac's Wi-Fi IPv4 address, not the ESP32's address")
p.add_argument("--no-wifi-prompt",action="store_true",help="generate header with empty Wi-Fi values")
a=p.parse_args()
ip=ipaddress.IPv4Address(a.lan_ip)
if not ip.is_private or ip.is_loopback or ip.is_link_local or ip.is_unspecified:
    p.error("Use a private LAN IPv4 address.")
envfile=ROOT/".env"; tls=ROOT/"tls"; tls.mkdir(exist_ok=True)
existing={}
if envfile.exists():
    existing=dict(line.split("=",1) for line in envfile.read_text().splitlines() if "=" in line and not line.startswith("#"))
    if existing.get("LAN_IP")!=str(ip):
        print("LAN address changed: reissuing server certificate; retaining credentials and CA.")
owner=existing.get("OWNER_PASSWORD") or secrets.token_urlsafe(18)
token=existing.get("DEVICE_TOKEN") or secrets.token_urlsafe(32)
def run(*args): subprocess.run(["openssl",*args],check=True,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
if not (tls/"ca.pem").exists() and not (tls/"ca.key").exists():
    (tls/"ca.cnf").write_text("[req]\ndistinguished_name=dn\nx509_extensions=ca\nprompt=no\n[dn]\nCN=Lone Worker Local Bench CA\n[ca]\nbasicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign,cRLSign\nsubjectKeyIdentifier=hash\n")
    run("req","-new","-x509","-newkey","rsa:2048","-nodes","-days","3650","-config","tls/ca.cnf","-keyout","tls/ca.key","-out","tls/ca.pem")
if not all((tls/n).is_file() for n in ("ca.pem","ca.key")): raise SystemExit("Incomplete CA; restore it or move tls directory aside before retrying.")
(tls/"server.cnf").write_text(f"[req]\ndistinguished_name=dn\nprompt=no\n[dn]\nCN={ip}\n[leaf]\nbasicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature,keyEncipherment\nextendedKeyUsage=serverAuth\nsubjectAltName=IP:{ip},DNS:{ip},IP:127.0.0.1,DNS:localhost\n")
run("req","-new","-newkey","rsa:2048","-nodes","-config","tls/server.cnf","-keyout","tls/server.key","-out","tls/server.csr")
run("x509","-req","-in","tls/server.csr","-CA","tls/ca.pem","-CAkey","tls/ca.key","-CAcreateserial","-days","365","-extfile","tls/server.cnf","-extensions","leaf","-out","tls/server.pem")
envfile.write_text(f"LAN_IP={ip}\nOWNER_PASSWORD={owner}\nDEVICE_TOKEN={token}\n")
ssid="" if a.no_wifi_prompt else input("2.4 GHz Wi-Fi SSID: ")
password="" if a.no_wifi_prompt else getpass.getpass("Wi-Fi password: ")
def cstring(s): return json.dumps(s,ensure_ascii=False)
header=ROOT/"firmware/LoneWorkerWifi/DeviceSecrets.h"
header.write_text("#pragma once\n// Generated locally. Never commit/share this file.\n"+f"constexpr char WIFI_SSID[]={cstring(ssid)};\nconstexpr char WIFI_PASSWORD[]={cstring(password)};\nconstexpr char API_BASE[]={cstring('https://'+str(ip)+':8443')};\nconstexpr char DEVICE_TOKEN[]={cstring(token)};\nconstexpr char CA_CERT[]=R\"CERT({(tls/'ca.pem').read_text()})CERT\";\n")
print("Local credentials and TLS material created. Dashboard: http://localhost:8081")
print("Owner login: owner / "+owner)
print("Generated firmware/LoneWorkerWifi/DeviceSecrets.h. Keep .env and tls/ca.key private.")
