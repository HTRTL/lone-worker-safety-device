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
        call("/portal/logout",{},**session)
        call("/portal/snapshot",expected=401,**session)
        for _ in range(9):call("/portal/login",{"username":"owner","password":"wrong"},expected=401,Origin="https://"+host)
        call("/portal/login",login,expected=429,Origin="https://"+host)
        print("PASS: hosted proxy checks, host/origin, secure cookies, CSRF, bearer auth, evidence isolation, idempotency, audio disabled, login limit")
    finally:
        proc.terminate();print(proc.communicate(timeout=5)[0].decode().strip())
