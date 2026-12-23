#!/usr/bin/env python3
"""Start local app on host ports 8080/8443; tests real HTTPS and HTTP."""
import contextlib,http.cookiejar,json,os,pathlib,shutil,ssl,subprocess,sys,tempfile,time,urllib.request,urllib.error
root=pathlib.Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory() as tmp:
    t=pathlib.Path(tmp)
    shutil.copy(root/"setup.py",t);(t/"firmware/LoneWorkerWifi").mkdir(parents=True)
    subprocess.run([sys.executable,str(t/"setup.py"),"192.168.1.123","--no-wifi-prompt"],check=True,stdout=subprocess.DEVNULL)
    env=dict(os.environ,**dict(line.split("=",1) for line in (t/".env").read_text().splitlines()),DB_PATH=str(t/"db.sqlite"),TLS_CERT=str(t/"tls/server.pem"),TLS_KEY=str(t/"tls/server.key"))
    proc=subprocess.Popen([sys.executable,str(root/"app/server.py")],env=env,stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
    try:
        sslctx=ssl.create_default_context(cafile=str(t/"tls/ca.pem"))
        opener=urllib.request.build_opener(urllib.request.HTTPCookieProcessor(http.cookiejar.CookieJar()),urllib.request.HTTPSHandler(context=sslctx))
        csrf=""
        def call(path,data=None,device=False,auth=True,expect=200):
            h={"Host":"127.0.0.1:8081" if not device else "127.0.0.1:8443","Content-Type":"application/json","X-CSRF-Token":csrf}
            if device and auth:h["Authorization"]="Bearer "+env["DEVICE_TOKEN"]
            url=("https://127.0.0.1:8443" if device else "http://127.0.0.1:8080")+path
            req=urllib.request.Request(url,data=None if data is None else json.dumps(data).encode(),headers=h)
            try:
                with opener.open(req,timeout=4) as r: code=r.status;body=r.read()
            except urllib.error.HTTPError as e:code=e.code;body=e.read()
            assert code==expect,(path,code,body,expect)
            return json.loads(body)
        for _ in range(60):
            try:call("/health");break
            except OSError:time.sleep(.1)
        else:raise RuntimeError("server failed to start")
        call("/portal/snapshot",expect=401)
        call("/api/v1/device/config",device=True,auth=False,expect=401)
        csrf=call("/portal/login",{"username":"owner","password":env["OWNER_PASSWORD"]})["csrf"]
        assert len(call("/portal/snapshot")["devices"])==4
        def ev(i,k,v=0,inc=0):return {"test":True,"id":i,"type":k,"visit":v,"incident":inc,"privacy":False,"uptime_ms":123}
        def send(p,expect=202):return call("/api/v1/device/events",p,device=True,expect=expect)
        def status(i):return call(f"/api/v1/device/events/{i}/status",device=True)
        assert send(ev(1,"visit.started",1))["duplicate"] is False
        assert send(ev(1,"visit.started",1))["duplicate"] is True
        send({**ev(1,"visit.started",1),"privacy":True},409)
        send({**ev(2,"alert.concern",1,2),"test":False},422)
        send({**ev(2,"alert.concern",1,2),"audio":"no"},422)
        send(ev(2,"alert.concern",1,2));send(ev(3,"alert.sos_test",1,2))
        x=call("/portal/snapshot");assert len(x["visits"])==1 and x["incidents"][0]["severity"]=="sos"
        call("/portal/resolve",{"serial":"LW-001","id":2},expect=409)
        for i in (2,3):call("/portal/ack",{"serial":"LW-001","id":i});assert status(i)["acknowledged"]
        call("/portal/resolve",{"serial":"LW-001","id":2});assert status(2)["incident_resolved"]
        send(ev(4,"visit.ended",1));assert not call("/portal/snapshot")["visits"]
        call("/portal/config",{"serial":"LW-001","visit_seconds":300})
        cfg=call("/api/v1/device/config",device=True);assert cfg["visit_seconds"]==300
        call("/api/v1/device/config-ack",{"test":True,"version":cfg["version"]},device=True)
        call("/api/v1/device/heartbeat",{"test":True,"battery":71,"volts":3.9,"privacy":True,"firmware":"test","storage":"ready","queue_count":0,"recording":False,"applied_version":cfg["version"]},device=True)
        assert next(d for d in call("/portal/snapshot")["devices"] if d["serial"]=="LW-001")["battery"]==71
        call("/portal/simulate",{"serial":"LW-001","action":"red"},expect=403)
        call("/portal/simulate",{"serial":"SIM-001","action":"green"},expect=202)
        call("/portal/simulate",{"serial":"SIM-001","action":"red"},expect=202)
        snap=call("/portal/snapshot");assert snap["visits"][0]["serial"]=="SIM-001" and snap["incidents"][0]["serial"]=="SIM-001"
        call("/portal/logout",{});call("/portal/snapshot",expect=401)
        # TLS listener requires our CA.
        try:urllib.request.urlopen("https://127.0.0.1:8443/api/v1/device/config",timeout=4)
        except urllib.error.URLError as e:assert isinstance(e.reason,ssl.SSLCertVerificationError)
        else:raise AssertionError("Unexpected trust of private CA")
        print("PASS: TLS trust, owner session, bearer auth, strict test schema, idempotency, incident escalation/ack/resolve, visits, config, heartbeat, simulator isolation")
    finally:
        proc.terminate();out,_=proc.communicate(timeout=5)
        print(out.decode().strip())
