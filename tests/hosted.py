#!/usr/bin/env python3
"""Exercise hosted listener with emulated trusted proxy headers, no external TLS."""
import http.client,json,os,pathlib,secrets,subprocess,sys,tempfile,time
root=pathlib.Path(__file__).resolve().parents[1]
host="worker.example.test"
with tempfile.TemporaryDirectory() as tmp:
    env=dict(os.environ,DEPLOYMENT_MODE="hosted",PUBLIC_HOST=host,OWNER_PASSWORD=secrets.token_urlsafe(32),DEVICE_TOKEN=secrets.token_urlsafe(48),DB_PATH=tmp+"/db.sqlite",ALLOW_HOSTED_TEST_AUDIO="0")
    proc=subprocess.Popen([sys.executable,str(root/"app/server.py")],env=env,stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
    def call(path, data=None, expected=200, **headers):
        h={"Host":host,"X-Forwarded-Proto":"https","Content-Type":"application/json",**headers}
        conn=http.client.HTTPConnection("127.0.0.1",8080,timeout=4)
        try:
            conn.request("GET" if data is None else "POST",path,body=None if data is None else json.dumps(data),headers=h)
            r=conn.getresponse();body=r.read()
            assert r.status==expected,(path,r.status,body,expected)
            return json.loads(body),dict(r.getheaders())
        finally:conn.close()
    try:
        for _ in range(60):
            try:call("/health",Host="127.0.0.1:8080");break
            except OSError:time.sleep(.1)
        else:raise RuntimeError("server not ready")
        call("/health",expected=403,Host="bad.example.test")
        call("/health",expected=403,**{"X-Forwarded-Proto":"http"})
        # The portal permits only opt-in OSM images, not remote scripts.
        conn=http.client.HTTPConnection("127.0.0.1",8080,timeout=4)
        conn.request("GET","/",headers={"Host":host,"X-Forwarded-Proto":"https"})
        doc=conn.getresponse();html=doc.read()
        assert doc.status==200 and b"/location-map.js" in html
        assert "img-src 'self' https://tile.openstreetmap.org" in doc.getheader("Content-Security-Policy")
        assert "script-src 'self';" in doc.getheader("Content-Security-Policy")
        assert doc.getheader("Referrer-Policy")=="origin"
        conn.request("GET","/location-map.js",headers={"Host":host,"X-Forwarded-Proto":"https"})
        js=conn.getresponse();assert js.status==200 and b"fieldMap" in js.read()
        assert js.getheader("Referrer-Policy")=="no-referrer"
        conn.close()
        call("/portal/snapshot",expected=401)
        call("/portal/evidence",expected=401)
        call("/portal/evidence/packet/1.zip",expected=401)
        call("/api/v1/device/config",expected=401)
        a={"Authorization":"Bearer "+env["DEVICE_TOKEN"]}
        call("/portal/evidence",expected=401,**a)
        call("/api/v1/device/config",**a)
        login={"username":"owner","password":env["OWNER_PASSWORD"]}
        call("/portal/login",login,expected=403)
        call("/portal/login",login,expected=403,Origin="https://bad.example.test")
        body,headers=call("/portal/login",login,Origin="https://"+host)
        cookie=headers["Set-Cookie"]
        assert all(x in cookie for x in ("Secure","HttpOnly","SameSite=Strict"))
        assert "Strict-Transport-Security" in headers
        session={"Cookie":cookie.split(";")[0],"Origin":"https://"+host,"X-CSRF-Token":body["csrf"]}
        call("/portal/snapshot",**session)
        call("/api/v1/device/config",expected=401,**session)
        ev={"test":True,"id":1,"type":"alert.concern","visit":0,"incident":1,"privacy":False,"uptime_ms":123}
        body,_=call("/api/v1/device/events",ev,expected=202,**a);assert not body["duplicate"]
        body,_=call("/api/v1/device/events",ev,expected=202,**a);assert body["duplicate"]
        call("/portal/ack",{"serial":"LW-001","id":1},expected=403,**{**session,"X-CSRF-Token":"wrong"})
        call("/portal/ack",{"serial":"LW-001","id":1},**session)
        call("/api/v1/device/events/1/location",{"test":True,"lat":1.0,"lon":2.0,"fix_utc":int(time.time()),"delay_seconds":1},**a)
        packets,_=call("/portal/evidence",**session);assert packets["packets"][0]["location"]["lat"]==1.0
        call("/api/v1/device/test-audio",{},expected=403,**a)
        # Opt-in diagnostics remain separate from event evidence.
        def fix(status="fix",lat=1.0,lon=2.0,accuracy=None):
            return dict(status=status,elapsed_ms=1200,lat=lat,lon=lon,accuracy_m=accuracy,satellites=None,hdop=None)
        sample={"test":True,"run_id":9,"gnss":fix(),"lbs":fix(lat=1.001,accuracy=550)}
        call("/api/v1/device/location-tests",sample,expected=401)
        call("/portal/location-tests",expected=401)
        call("/api/v1/device/location-tests",sample,**a)
        call("/api/v1/device/location-tests",sample,**a)
        call("/api/v1/device/location-tests",{**sample,"lbs":fix(lat=1.1,accuracy=550)},expected=409,**a)
        call("/api/v1/device/location-tests",{**sample,"run_id":10,"gnss":fix(lat=91)},expected=422,**a)
        rows,_=call("/portal/location-tests",**session);assert len(rows["runs"])==1 and rows["runs"][0]["reference"] is None
        call("/portal/location-tests/reference",{"run_id":9,"lat":1.0,"lon":2.0,"label":"Office bench"},**session)
        rows,_=call("/portal/location-tests",**session);assert rows["runs"][0]["reference"]["lat"]==1.0
        phone={"run_id":9,"lat":1.0001,"lon":2.0001,"label":"Phone","source":"browser","accuracy_m":9.5,"captured_at":int(time.time())}
        call("/portal/location-tests/reference",phone,**session)
        rows,_=call("/portal/location-tests",**session)
        assert rows["runs"][0]["reference"]["source"]=="browser" and rows["runs"][0]["reference"]["accuracy_m"]==9.5
        call("/portal/location-tests/reference",{**phone,"accuracy_m":-1},expected=422,**session)
        call("/portal/location-tests/reference",{**phone,"captured_at":12},expected=422,**session)
        call("/portal/location-tests/reference",{"run_id":9,"lat":1.0,"lon":2.0,"label":"Manual"},**session)
        rows,_=call("/portal/location-tests",**session);assert rows["runs"][0]["reference"]["source"]=="manual" and "accuracy_m" not in rows["runs"][0]["reference"]
        call("/portal/location-tests/clear",{},**session)
        rows,_=call("/portal/location-tests",**session);assert not rows["runs"]
        call("/portal/prototype",{"action":"once"},expected=401,Origin="https://"+host)
        call("/portal/prototype",{"action":"once"},expected=403,**{**session,"X-CSRF-Token":"wrong"})
        call("/portal/prototype",{"action":"once"},**session)
        cfg,_=call("/api/v1/device/config",**a);job=cfg["prototype"]["location_id"];assert job
        call("/portal/prototype",{"action":"once"},expected=409,**session)
        remote={**sample,"run_id":job,"remote":True}
        call("/api/v1/device/location-tests",remote,**a)
        call("/api/v1/device/location-tests",remote,**a)
        rows,_=call("/portal/location-tests",**session);assert len(rows["runs"])==1 and rows["controls"]["request_status"]=="completed"
        # Restart with the same SQLite volume; session and results survive.
        proc.terminate();proc.communicate(timeout=5)
        proc=subprocess.Popen([sys.executable,str(root/"app/server.py")],env=env,stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
        for _ in range(60):
            try:call("/health",Host="127.0.0.1:8080");break
            except OSError:time.sleep(.1)
        rows,_=call("/portal/location-tests",**session);assert rows["runs"][0]["run_id"]==job
        call("/portal/prototype",{"action":"start","interval":60},**session)
        cfg,_=call("/api/v1/device/config",**a);job=cfg["prototype"]["location_id"];assert job
        call("/portal/prototype",{"action":"stop"},**session)
        cfg,_=call("/api/v1/device/config",**a);assert cfg["prototype"]["location_id"]==0
        call("/api/v1/device/location-tests",{**sample,"run_id":job,"remote":True},expected=409,**a)
        call("/portal/prototype",{"action":"arm","duration":60,"upload":True},expected=403,**session)
        call("/portal/prototype",{"action":"arm","duration":60,"upload":False},**session)
        cfg,_=call("/api/v1/device/config",**a);assert cfg["prototype"]["record_id"] and cfg["prototype"]["record_duration"]==60 and not cfg["prototype"]["upload"]
        call("/portal/prototype",{"action":"disarm"},**session)
        cfg,_=call("/api/v1/device/config",**a);assert not cfg["prototype"]["record_id"]
        # Reporting transport is backward compatible and does not hide evidence.
        hb=dict(test=True,battery=80,volts=3.9,privacy=True,firmware="test",storage="ready",queue_count=0,recording=False,applied_version=1,transport="cellular")
        call("/api/v1/device/heartbeat",hb,**a)
        call("/api/v1/device/location-tests",sample,expected=409,**a)
        packets,_=call("/portal/evidence",**session);assert len(packets["packets"])==1
        call("/portal/logout",{},**session)
        call("/portal/snapshot",expected=401,**session)
        call("/portal/login",login,Origin="https://"+host)
        for _ in range(9):call("/portal/login",{"username":"owner","password":"wrong"},expected=401,Origin="https://"+host)
        call("/portal/login",login,expected=429,Origin="https://"+host)
        print("PASS: hosted proxy checks, host/origin, secure cookies, CSRF, bearer auth, evidence isolation, idempotency, audio disabled, login limit")
    finally:
        proc.terminate();print(proc.communicate(timeout=5)[0].decode().strip())
