"""Local or hosted TEST operations prototype. No emergency service or external connector."""
import hashlib,hmac,json,os,re,secrets,sqlite3,ssl,threading,time
from contextlib import contextmanager
from http.server import BaseHTTPRequestHandler,ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlsplit
import struct,io,zipfile
from http.cookies import SimpleCookie

DB=os.environ.get("DB_PATH","operations.sqlite3")
OWNER=os.environ.get("OWNER_PASSWORD","")
TOKEN=os.environ.get("DEVICE_TOKEN","")
MODE=os.environ.get("DEPLOYMENT_MODE","local")
HOSTED=MODE=="hosted"
PUBLIC_HOST=os.environ.get("PUBLIC_HOST","").lower()
HOSTED_AUDIO=os.environ.get("ALLOW_HOSTED_TEST_AUDIO","0")=="1"
LOCAL_HOSTS=("localhost:8081","127.0.0.1:8081")
LOGIN_LOCK=threading.Lock()
LOGIN_ATTEMPTS=[]
COOKIE_SUFFIX="; Secure" if HOSTED else ""
def login_limit():
    if not HOSTED:return
    now=time.monotonic()
    with LOGIN_LOCK:
        LOGIN_ATTEMPTS[:]=[t for t in LOGIN_ATTEMPTS if now-t<60]
        require(len(LOGIN_ATTEMPTS)<10,"Too many login attempts; retry in a minute",429)
        LOGIN_ATTEMPTS.append(now)

STATIC=Path(__file__).parent/"static"
KINDS={"visit.started","visit.ended","visit.overdue_local","alert.concern","alert.sos_test"}
ALERTS={"alert.concern","alert.sos_test"}
SERIAL="LW-001"
# Routine visit locations are volatile; alert evidence is retained in SQLite.
LOCATIONS={}
LOCATION_LOCK=threading.Lock()
LOCATION_TTL=600
# Explicit field-test history and controls, separate from incident evidence.
TEST_LIMIT=1000
SESSION_SECONDS=1800
JOB_SECONDS=240
def controls(c):
    return dict(c.execute("SELECT * FROM prototype_controls WHERE serial=?",(SERIAL,)).fetchone())
def update_controls(c,**kw):
    c.execute("UPDATE prototype_controls SET "+",".join(k+"=?" for k in kw)+" WHERE serial=?",(*kw.values(),SERIAL))
def new_job(c,now):
    while True:
        i=secrets.randbelow(4294967295)+1
        if i!=controls(c)["request_id"] and not c.execute("SELECT 1 FROM location_test_results WHERE serial=? AND run_id=?",(SERIAL,i)).fetchone():break
    q=controls(c)
    end=min(now+JOB_SECONDS,q["session_until"]) if q["interval_seconds"] and q["session_until"]>now else now+JOB_SECONDS
    update_controls(c,request_id=i,request_status="queued",request_expires=end)
def advance_controls(c,d):
    now=time.time();q=controls(c)
    if q["request_status"] in ("queued","offered") and now>=q["request_expires"]:
        update_controls(c,request_status="expired",next_due=now+q["interval_seconds"])
    q=controls(c)
    if q["session_until"]<=now and q["interval_seconds"]:
        update_controls(c,interval_seconds=0,session_until=0)
    q=controls(c)
    if q["interval_seconds"] and q["next_due"]<=now and q["request_status"] not in ("queued","offered") and not d["privacy"]:
        if c.execute("SELECT COUNT(*) FROM location_test_results").fetchone()[0]<TEST_LIMIT:new_job(c,now)
        else:update_controls(c,interval_seconds=0,session_until=0)
    return controls(c)
def prototype_config(c,d):
    q=advance_controls(c,d);now=time.time()
    job=q["request_id"] if q["request_status"] in ("queued","offered") and not d["privacy"] else 0
    if job:update_controls(c,request_status="offered")
    lease=max(0,int(q["record_until"]-now))
    return {"location_id":job,"location_ttl":max(0,int(q["request_expires"]-now)) if job else 0,
            "record_id":q["record_id"] if lease else 0,"record_ttl":lease,"record_duration":q["record_duration"],
            "upload":bool(q["upload"] and (not HOSTED or HOSTED_AUDIO))}
def prototype_action(c,p):
    now=time.time();q=controls(c);action=p.get("action")
    if action in ("once","start","stop"):
        require(set(p)==({"action","interval"} if action=="start" else {"action"}))
        if action=="stop":
            update_controls(c,interval_seconds=0,session_until=0,request_status="cancelled");return {"ok":True}
        require(q["request_status"] not in ("queued","offered") or now>=q["request_expires"],"A test is already pending",409)
        require(c.execute("SELECT COUNT(*) FROM location_test_results").fetchone()[0]<TEST_LIMIT,"History full; export and clear first",409)
        if action=="start":
            require(type(p["interval"]) is int and p["interval"] in (30,60,120,300))
            update_controls(c,interval_seconds=p["interval"],session_until=now+SESSION_SECONDS)
        new_job(c,now)
    elif action=="arm":
        require(set(p)=={"action","duration","upload"} and type(p["duration"]) is int and p["duration"] in (15,30,60,120) and type(p["upload"]) is bool)
        require(not p["upload"] or not HOSTED or HOSTED_AUDIO,"Hosted test audio uploads disabled",403)
        update_controls(c,record_id=secrets.randbelow(4294967295)+1,record_until=now+SESSION_SECONDS,record_duration=p["duration"],upload=int(p["upload"]))
    elif action=="disarm":
        require(set(p)=={"action"});update_controls(c,record_until=0)
    else:raise ApiError(422,"Unknown prototype action")
    return {"ok":True}
def validate_test_fix(f,source):
    require(isinstance(f,dict) and set(f)=={"status","elapsed_ms","lat","lon","accuracy_m","satellites","hdop"})
    require(f["status"] in ("fix","timeout","error","unavailable") and uint(f["elapsed_ms"]) and f["elapsed_ms"]<=360000)
    for field,limit in (("lat",90),("lon",180)):
        v=f[field]
        require((type(v) in (float,int) and -limit<=v<=limit) if f["status"]=="fix" else v is None)
    for field,limit in (("accuracy_m",1000000),("satellites",300),("hdop",100)):
        v=f[field];require(v is None or (type(v) in (int,float) and 0<=v<=limit))
    require(f["accuracy_m"] is None if source=="gnss" else f["satellites"] is None and f["hdop"] is None)
def store_location_test(c,d,p):
    base={"test","run_id","gnss","lbs"}
    require(set(p) in (base,base|{"remote"}) and p["test"] is True and uint(p["run_id"],False))
    require("remote" not in p or p["remote"] is True)
    require(not d["privacy"],"Privacy mode enabled",409)
    for source in ("gnss","lbs"):validate_test_fix(p[source],source)
    key=(d["serial"],p["run_id"])
    old=c.execute("SELECT * FROM location_test_results WHERE serial=? AND run_id=?",key).fetchone()
    if old:
        require(json.loads(old["gnss"])==p["gnss"] and json.loads(old["lbs"])==p["lbs"],"Conflicting test ID",409)
    else:
        q=controls(c)
        if p.get("remote"):
            require(q["request_id"]==p["run_id"] and q["request_status"] in ("queued","offered") and time.time()<q["request_expires"],"Test cancelled or expired",409)
        require(c.execute("SELECT COUNT(*) FROM location_test_results").fetchone()[0]<TEST_LIMIT,"History full",409)
        c.execute("INSERT INTO location_test_results(serial,run_id,received,gnss,lbs) VALUES(?,?,?,?,?)",(*key,time.time(),json.dumps(p["gnss"]),json.dumps(p["lbs"])))
        if p.get("remote"):update_controls(c,request_status="completed",next_due=time.time()+q["interval_seconds"])
    return {"test":True,"stored":True,"run_id":p["run_id"]}
def test_snapshot(c):
    q=controls(c);q["hosted_audio_allowed"]=not HOSTED or HOSTED_AUDIO
    now=time.time()
    if q["request_status"] in ("queued","offered") and q["request_expires"]<=now:q["request_status"]="expired"
    if q["session_until"]<=now:q["interval_seconds"]=0;q["session_until"]=0
    if q["record_until"]<=now:q["record_until"]=0
    rows=[]
    for row in c.execute("SELECT * FROM location_test_results ORDER BY received DESC"):
        d=dict(row)
        for field in ("gnss","lbs","reference"):d[field]=json.loads(d[field]) if d[field] else None
        rows.append(d)
    return {"test":True,"runs":rows,"controls":q}
def test_reference(c,p):
    base={"run_id","lat","lon","label"}
    browser=base|{"source","accuracy_m","captured_at"}
    require(set(p) in (base,browser) and uint(p["run_id"],False))
    require(type(p["lat"]) in (float,int) and -90<=p["lat"]<=90 and type(p["lon"]) in (float,int) and -180<=p["lon"]<=180)
    require(isinstance(p["label"],str) and len(p["label"])<=100)
    ref={"lat":p["lat"],"lon":p["lon"],"source":"manual"}
    if set(p)==browser:
        require(p["source"]=="browser" and type(p["accuracy_m"]) in (float,int) and 0<=p["accuracy_m"]<=1000000)
        require(uint(p["captured_at"],False) and 1700000000<=p["captured_at"]<=time.time()+300)
        ref.update(source="browser",accuracy_m=p["accuracy_m"],captured_at=p["captured_at"])
    result=c.execute("UPDATE location_test_results SET reference=?,label=? WHERE serial=? AND run_id=?",(json.dumps(ref),p["label"],SERIAL,p["run_id"]))
    require(result.rowcount==1,"Unknown test",404)
    return {"ok":True}
def purge_locations():
    now=time.time()
    with LOCATION_LOCK:
        for key,value in list(LOCATIONS.items()):
            if value["expires"]<=now:LOCATIONS.pop(key,None)
def clear_locations(serial,scope=None,ref=None):
    with LOCATION_LOCK:
        for key,value in list(LOCATIONS.items()):
            if key[0]==serial and (scope is None or value["scope"]==scope) and (ref is None or value["ref"]==ref):
                LOCATIONS.pop(key,None)
def event_location(c,d,i,p):
    require(set(p)=={"test","lat","lon","fix_utc","delay_seconds"} and p["test"] is True)
    for key,limit in (("lat",90),("lon",180)):
        require(type(p[key]) in (int,float) and -limit<=p[key]<=limit)
    now=time.time()
    require(uint(p["fix_utc"],False) and now-120<=p["fix_utc"]<=now+5,"Fix expired or clock invalid")
    require(uint(p["delay_seconds"]) and p["delay_seconds"]<=90,"Fix outside event window")
    serial=d["serial"]
    row=c.execute("SELECT * FROM events WHERE serial=? AND id=?",(serial,i)).fetchone()
    require(row is not None,"Unknown event",404)
    if row["kind"]=="visit.started":
        require(not row["privacy"] and not d["privacy"],"Routine location suppressed",409)
        require(c.execute("SELECT 1 FROM visits WHERE serial=? AND id=? AND ended IS NULL",(serial,row["visit"])).fetchone(),"Visit closed",409)
        scope,ref="visit",row["visit"]
    else:
        require(row["kind"] in ALERTS,"Not an eligible event",422)
        scope,ref="incident",row["incident"]
    require(now-row["received"]<=120 and p["fix_utc"]>=row["received"]-120,"Stale event",409)
    if scope=="incident":
        # Retain one snapshot per alert, even if it is no longer the current incident view.
        c.execute("INSERT OR IGNORE INTO evidence_location VALUES(?,?,?,?,?,?,?)",
                  (serial,i,p["lat"],p["lon"],p["fix_utc"],p["delay_seconds"],now))
        active=c.execute("SELECT 1 FROM incidents WHERE serial=? AND id=? AND resolved IS NULL",(serial,ref)).fetchone()
        latest=c.execute("SELECT MAX(id) FROM events WHERE serial=? AND incident=?",(serial,ref)).fetchone()[0]
        if not active or latest!=i:return {"test":True,"stored":True,"id":i}
    purge_locations()
    with LOCATION_LOCK:
        key=(serial,i)
        if key not in LOCATIONS:
            LOCATIONS[key]={"lat":p["lat"],"lon":p["lon"],"fix_utc":p["fix_utc"],"delay_seconds":p["delay_seconds"],"expires":p["fix_utc"]+LOCATION_TTL,"scope":scope,"ref":ref}
    return {"test":True,"stored":True,"id":i}
def location_for(serial,i):
    with LOCATION_LOCK:
        value=LOCATIONS.get((serial,i))
        if value and value["expires"]>time.time():
            return {k:value[k] for k in ("lat","lon","fix_utc","delay_seconds")}
    return None

SIMS=[("SIM-001","Ash Morgan","North"),("SIM-002","Jules Reed","North"),("SIM-003","Sam Taylor","South")]
SCHEMA="""
CREATE TABLE IF NOT EXISTS devices(
 serial TEXT PRIMARY KEY, label TEXT NOT NULL, worker TEXT NOT NULL, team TEXT NOT NULL,
 transport TEXT NOT NULL, token_hash TEXT, last_seen REAL, battery REAL, volts REAL,
 privacy INTEGER, firmware TEXT, storage TEXT, queue_count INTEGER, recording INTEGER,
 config_version INTEGER NOT NULL DEFAULT 1, applied_version INTEGER, visit_seconds INTEGER NOT NULL DEFAULT 120,
 sim_next INTEGER NOT NULL DEFAULT 1, sim_visit INTEGER NOT NULL DEFAULT 0, sim_incident INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS events(
 serial TEXT NOT NULL REFERENCES devices(serial), id INTEGER NOT NULL, kind TEXT NOT NULL,
 visit INTEGER NOT NULL, incident INTEGER NOT NULL, privacy INTEGER NOT NULL, uptime INTEGER NOT NULL,
 received REAL NOT NULL, payload_hash TEXT NOT NULL, ack_at REAL, PRIMARY KEY(serial,id));
CREATE TABLE IF NOT EXISTS visits(
 serial TEXT NOT NULL REFERENCES devices(serial), id INTEGER NOT NULL, received REAL NOT NULL,
 due REAL NOT NULL, ended REAL, overdue INTEGER NOT NULL DEFAULT 0, PRIMARY KEY(serial,id));
CREATE TABLE IF NOT EXISTS incidents(
 serial TEXT NOT NULL REFERENCES devices(serial), id INTEGER NOT NULL, severity TEXT NOT NULL,
 opened REAL NOT NULL, resolved REAL, PRIMARY KEY(serial,id));
CREATE TABLE IF NOT EXISTS evidence_location(
 serial TEXT NOT NULL, event_id INTEGER NOT NULL, lat REAL NOT NULL, lon REAL NOT NULL,
 fix_utc INTEGER NOT NULL, delay_seconds INTEGER NOT NULL, received REAL NOT NULL,
 PRIMARY KEY(serial,event_id), FOREIGN KEY(serial,event_id) REFERENCES events(serial,id));
CREATE TABLE IF NOT EXISTS test_audio(
 serial TEXT NOT NULL, name TEXT NOT NULL, session INTEGER NOT NULL, received REAL NOT NULL,
 size INTEGER NOT NULL, sha256 TEXT NOT NULL, wav BLOB NOT NULL,
 PRIMARY KEY(serial,name));
CREATE TABLE IF NOT EXISTS evidence_audio(
 serial TEXT NOT NULL, event_id INTEGER NOT NULL, name TEXT NOT NULL,
 PRIMARY KEY(serial,event_id,name), FOREIGN KEY(serial,event_id) REFERENCES events(serial,id),
 FOREIGN KEY(serial,name) REFERENCES test_audio(serial,name));
CREATE TABLE IF NOT EXISTS location_test_results(
 serial TEXT NOT NULL, run_id INTEGER NOT NULL, received REAL NOT NULL, gnss TEXT NOT NULL, lbs TEXT NOT NULL,
 reference TEXT, label TEXT NOT NULL DEFAULT '', PRIMARY KEY(serial,run_id));
CREATE TABLE IF NOT EXISTS prototype_controls(
 serial TEXT PRIMARY KEY, request_id INTEGER NOT NULL DEFAULT 0, request_status TEXT NOT NULL DEFAULT 'idle',
 request_expires REAL NOT NULL DEFAULT 0, interval_seconds INTEGER NOT NULL DEFAULT 0, session_until REAL NOT NULL DEFAULT 0,
 next_due REAL NOT NULL DEFAULT 0, record_id INTEGER NOT NULL DEFAULT 0, record_until REAL NOT NULL DEFAULT 0,
 record_duration INTEGER NOT NULL DEFAULT 30, upload INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS sessions(token_hash TEXT PRIMARY KEY, csrf TEXT NOT NULL, expires REAL NOT NULL);
CREATE TABLE IF NOT EXISTS audit(id INTEGER PRIMARY KEY, at REAL NOT NULL, action TEXT NOT NULL, serial TEXT, ref INTEGER);
"""
def digest(v):return hashlib.sha256(v.encode()).hexdigest()
@contextmanager
def db(write=False):
    c=sqlite3.connect(DB,timeout=10)
    c.row_factory=sqlite3.Row;c.execute("PRAGMA foreign_keys=ON");c.execute("PRAGMA busy_timeout=10000")
    try:
        if write:c.execute("BEGIN IMMEDIATE")
        yield c
        if write:c.commit()
    except: c.rollback();raise
    finally:c.close()
def initialise():
    Path(DB).parent.mkdir(parents=True,exist_ok=True)
    with db() as c:
        c.execute("PRAGMA journal_mode=WAL");c.executescript(SCHEMA)
        c.execute("INSERT OR IGNORE INTO devices(serial,label,worker,team,transport,token_hash) VALUES(?,?,?,?,?,?)",(SERIAL,"Physical prototype","Ben","Prototype","wifi",digest(TOKEN)))
        c.execute("UPDATE devices SET token_hash=? WHERE serial=?",(digest(TOKEN),SERIAL))
        for serial,name,team in SIMS:
            c.execute("INSERT OR IGNORE INTO devices(serial,label,worker,team,transport,battery,privacy,firmware,storage,queue_count,recording,applied_version) VALUES(?,?,?,?,?,95,0,'simulator','simulated',0,0,1)",(serial,"Virtual device",name,team,"simulator"))
        c.execute("INSERT OR IGNORE INTO prototype_controls(serial) VALUES(?)",(SERIAL,))
        c.commit()
class ApiError(Exception):
    def __init__(self,status,message):self.status=status;self.message=message
def require(cond,msg="Invalid request",status=422):
    if not cond:raise ApiError(status,msg)
def uint(v,allowzero=True):
    return type(v) is int and (0 if allowzero else 1)<=v<=4294967295
def audit(c,action,serial=None,ref=None):
    c.execute("INSERT INTO audit(at,action,serial,ref) VALUES(?,?,?,?)",(time.time(),action,serial,ref))
def event_status(c,serial,i):
    row=c.execute("SELECT * FROM events WHERE serial=? AND id=?",(serial,i)).fetchone()
    require(row is not None,"Unknown event",404)
    closed=False
    if row["incident"]:
        inc=c.execute("SELECT resolved FROM incidents WHERE serial=? AND id=?",(serial,row["incident"])).fetchone()
        closed=bool(inc and inc["resolved"] is not None)
    return {"id":i,"state":"accepted","acknowledged":row["ack_at"] is not None,"incident_resolved":closed,"test":True}
def add_event(c,d,p):
    allowed={"id","type","visit","incident","privacy","uptime_ms","test"}
    require(set(p)==allowed,"Event schema mismatch; location must use its separate endpoint; audio not accepted")
    i=p["id"];k=p["type"];v=p["visit"];inc=p["incident"]
    require(p["test"] is True and isinstance(k,str) and k in KINDS,"Only TEST events allowed")
    require(uint(i,False) and uint(v) and uint(inc) and uint(p["uptime_ms"]) and type(p["privacy"]) is bool)
    require((k in ALERTS and inc>0) or (k not in ALERTS and inc==0 and v>0),"Invalid linkage")
    require(k!="visit.started" or v==i,"Visit ID must match start event")
    serial=d["serial"];ph=digest(json.dumps(p,sort_keys=True,separators=(",",":")))
    old=c.execute("SELECT payload_hash FROM events WHERE serial=? AND id=?",(serial,i)).fetchone()
    if old:
        require(hmac.compare_digest(old["payload_hash"],ph),"Conflicting event ID",409)
        return {**event_status(c,serial,i),"duplicate":True}
    now=time.time()
    if k=="visit.started":
        c.execute("INSERT OR IGNORE INTO visits(serial,id,received,due) VALUES(?,?,?,?)",(serial,v,now,now+d["visit_seconds"]))
    elif k=="visit.ended":
        clear_locations(serial,"visit",v)
        require(c.execute("UPDATE visits SET ended=COALESCE(ended,?) WHERE serial=? AND id=?",(now,serial,v)).rowcount==1,"Visit start not received",409)
    elif k=="visit.overdue_local":
        require(c.execute("UPDATE visits SET overdue=1 WHERE serial=? AND id=?",(serial,v)).rowcount==1,"Visit start not received",409)
    else:
        severity="sos" if k=="alert.sos_test" else "concern"
        c.execute("""INSERT INTO incidents(serial,id,severity,opened) VALUES(?,?,?,?)
            ON CONFLICT(serial,id) DO UPDATE SET severity=CASE WHEN incidents.severity='sos' THEN 'sos' ELSE excluded.severity END,resolved=NULL""",(serial,inc,severity,now))
    if p["privacy"]:clear_locations(serial,"visit")
    if k in ALERTS:clear_locations(serial,"incident",inc)
    c.execute("INSERT INTO events VALUES(?,?,?,?,?,?,?,?,?,NULL)",(serial,i,k,v,inc,int(p["privacy"]),p["uptime_ms"],now,ph))
    c.execute("UPDATE devices SET last_seen=?,privacy=? WHERE serial=?",(now,int(p["privacy"]),serial))
    audit(c,k,serial,i)
    return {**event_status(c,serial,i),"duplicate":False}
AUDIO_MAX=4*1024*1024
AUDIO_CAP=100*1024*1024
def store_test_audio(c,serial,name,ids,wav):
    m=re.fullmatch(r"LW_(\d{1,10})_[0-9a-fA-F]{8}\.wav",name)
    require(m is not None,"Invalid recording name")
    session=int(m[1])
    require(1<=len(ids)<=24 and len(set(ids))==len(ids) and ids[0]==session and all(uint(i,False) for i in ids),"Invalid alert linkage")
    for i in ids:
        e=c.execute("SELECT kind FROM events WHERE serial=? AND id=?",(serial,i)).fetchone()
        require(e and e["kind"] in ALERTS,"Alert event not received yet",409)
    require(44<len(wav)<=AUDIO_MAX and wav[:4]==b"RIFF" and wav[8:16]==b"WAVEfmt " and wav[36:40]==b"data","Invalid TEST WAV")
    require(struct.unpack_from("<IHHIIHH",wav,16)==(16,1,1,16000,32000,2,16),"Expected 16kHz mono PCM16")
    require(struct.unpack_from("<I",wav,4)[0]==len(wav)-8 and struct.unpack_from("<I",wav,40)[0]==len(wav)-44 and len(wav)%2==0,"Incomplete WAV")
    sha=hashlib.sha256(wav).hexdigest()
    old=c.execute("SELECT sha256 FROM test_audio WHERE serial=? AND name=?",(serial,name)).fetchone()
    if old:
        require(old["sha256"]==sha,"Conflicting recording",409)
    else:
        total=c.execute("SELECT COALESCE(SUM(size),0) FROM test_audio").fetchone()[0]
        require(total+len(wav)<=AUDIO_CAP,"Local TEST audio quota reached; SD retained",413)
        c.execute("INSERT INTO test_audio VALUES(?,?,?,?,?,?,?)",(serial,name,session,time.time(),len(wav),sha,wav))
        audit(c,"test_audio.copied",serial,session)
    for i in ids:c.execute("INSERT OR IGNORE INTO evidence_audio VALUES(?,?,?)",(serial,i,name))
    return {"test":True,"stored":True}
def evidence_packets(c,event_id=None):
    rows=c.execute("""SELECT e.serial,e.id,e.kind,e.visit,e.incident,e.received,e.uptime,e.ack_at,
        d.worker,i.resolved FROM events e JOIN devices d USING(serial)
        LEFT JOIN incidents i ON i.serial=e.serial AND i.id=e.incident
        WHERE d.serial='LW-001' AND e.kind IN ('alert.concern','alert.sos_test') AND (? IS NULL OR (e.serial=? AND e.id=?)) ORDER BY e.received DESC LIMIT 100""",(event_id,SERIAL,event_id)).fetchall()
    result=[]
    for row in rows:
        p=dict(row);serial,i=p["serial"],p["id"]
        loc=c.execute("SELECT lat,lon,fix_utc,delay_seconds,received FROM evidence_location WHERE serial=? AND event_id=?",(serial,i)).fetchone()
        p["location"]=dict(loc) if loc else None
        p["audio"]=[dict(a) for a in c.execute("""SELECT a.name,a.size,a.sha256,a.received,a.session FROM evidence_audio l JOIN test_audio a USING(serial,name) WHERE l.serial=? AND l.event_id=?""",(serial,i))]
        result.append(p)
    return result
def config(d):
    return {"test":True,"version":d["config_version"],"visit_seconds":d["visit_seconds"],"record_seconds":30,"heartbeat_seconds":15,"location_mode":"event_gnss","privacy_switch":True}
def heartbeat(c,d,p):
    keys={"test","battery","volts","privacy","firmware","storage","queue_count","recording","applied_version"}
    require(set(p)==keys or set(p)==keys|{"transport"})
    transport=p.get("transport","wifi")
    require(transport in ("wifi","cellular"))
    require(p["test"] is True and type(p["privacy"]) is bool and type(p["recording"]) is bool)
    for key,lo,hi in (("battery",0,100),("volts",2,5)):
        val=p[key]; require(val is None or (type(val) in (int,float) and lo<=val<=hi),key)
    require(isinstance(p["firmware"],str) and len(p["firmware"])<=40 and p["storage"] in ("ready","fault","unknown"))
    require(uint(p["queue_count"]) and p["queue_count"]<=24 and uint(p["applied_version"]))
    if p["privacy"]:
        clear_locations(d["serial"],"visit")
        q=controls(c)
        if q["request_status"] in ("queued","offered"):update_controls(c,request_status="cancelled",interval_seconds=0,session_until=0)
        elif q["interval_seconds"]:update_controls(c,interval_seconds=0,session_until=0)
        if q["record_until"]:update_controls(c,record_until=0)
    c.execute("UPDATE devices SET last_seen=?,battery=?,volts=?,privacy=?,firmware=?,storage=?,queue_count=?,recording=?,applied_version=?,transport=? WHERE serial=?",
        (time.time(),p["battery"],p["volts"],int(p["privacy"]),p["firmware"],p["storage"],p["queue_count"],int(p["recording"]),p["applied_version"] or None,transport,d["serial"]))
    return {"test":True,"config_version":d["config_version"],"server_time":int(time.time())}
def snapshot(c):
    now=time.time()
    devices=[dict(x) for x in c.execute("SELECT serial,label,worker,team,transport,last_seen,battery,volts,privacy,firmware,storage,queue_count,recording,config_version,applied_version,visit_seconds FROM devices ORDER BY serial")]
    for d in devices:d["online"]=d["last_seen"] is not None and now-d["last_seen"]<50
    visits=[dict(x) for x in c.execute("""SELECT v.*,d.worker,d.team FROM visits v JOIN devices d USING(serial) WHERE ended IS NULL ORDER BY due""")]
    purge_locations()
    for v in visits:
        v["overdue"]=bool(v["overdue"] or v["due"]<=now)
        v["location"]=location_for(v["serial"],v["id"])
    incidents=[dict(x) for x in c.execute("""SELECT i.*,d.worker,d.team,(SELECT COUNT(*) FROM events e WHERE e.serial=i.serial AND e.incident=i.id AND e.ack_at IS NULL) unacknowledged
    FROM incidents i JOIN devices d USING(serial) WHERE resolved IS NULL ORDER BY CASE severity WHEN 'sos' THEN 0 ELSE 1 END,opened DESC""")]
    for i in incidents:
        latest=c.execute("SELECT MAX(id) FROM events WHERE serial=? AND incident=?",(i["serial"],i["id"])).fetchone()[0]
        i["location"]=location_for(i["serial"],latest)
    events=[dict(x) for x in c.execute("""SELECT e.serial,e.id,e.kind,e.visit,e.incident,e.privacy,e.received,e.ack_at,d.worker,d.transport FROM events e JOIN devices d USING(serial) ORDER BY e.received DESC LIMIT 60""")]
    pending=[dict(x) for x in c.execute("SELECT serial,id,incident,kind,ack_at FROM events WHERE incident>0 AND ack_at IS NULL")]
    return {"test":True,"now":now,"devices":devices,"visits":visits,"incidents":incidents,"events":events,"pending":pending}
class Handler(BaseHTTPRequestHandler):
    server_version="LocalBench/0.2"
    def log_message(self,*_):pass # no auth/payload/access logs
    def setup(self):
        super().setup();self.connection.settimeout(10)
    def send(self,status,body,ctype="application/json",extra=None):
        if isinstance(body,(dict,list)):body=json.dumps(body,allow_nan=False).encode()
        if isinstance(body,str):body=body.encode()
        self.send_response(status);self.send_header("Content-Type",ctype);self.send_header("Content-Length",str(len(body)))
        self.send_header("Cache-Control","no-store");self.send_header("X-Content-Type-Options","nosniff")
        # Only the portal document may request explicitly enabled OSM tile images.
        html=ctype.startswith("text/html")
        self.send_header("Content-Security-Policy","default-src 'self'; script-src 'self'; style-src 'self'; img-src 'self'"+(" https://tile.openstreetmap.org" if html else "")+"; object-src 'none'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'")
        self.send_header("Referrer-Policy","origin" if html else "no-referrer")
        if HOSTED:self.send_header("Strict-Transport-Security","max-age=31536000")
        for k,v in (extra or {}).items():self.send_header(k,v)
        self.end_headers();self.wfile.write(body)
    def committed(self,c,status,body,**kwargs):
        c.commit();return self.send(status,body,**kwargs)
    def body(self):
        require(self.headers.get("Content-Type","").split(";")[0]=="application/json","JSON required",415)
        try:n=int(self.headers.get("Content-Length","0"))
        except ValueError:raise ApiError(400,"Invalid length")
        require(0<n<=4096,"Invalid body length",413)
        try:p=json.loads(self.rfile.read(n),parse_constant=lambda x: (_ for _ in ()).throw(ValueError()))
        except (ValueError,UnicodeDecodeError):raise ApiError(400,"Invalid JSON")
        require(isinstance(p,dict),"Object required");return p
    def session(self,c,csrf=False):
        try:
            cookie=SimpleCookie(self.headers.get("Cookie",""));token=cookie["lw_session"].value
        except (KeyError,ValueError):raise ApiError(401,"Sign in required")
        s=c.execute("SELECT * FROM sessions WHERE token_hash=? AND expires>?",(digest(token),time.time())).fetchone()
        require(s is not None,"Sign in required",401)
        if csrf:require(hmac.compare_digest(s["csrf"],self.headers.get("X-CSRF-Token","")),"CSRF rejected",403)
        return s
    def device(self,c):
        auth=self.headers.get("Authorization","")
        require(auth.startswith("Bearer "),"Device authentication required",401)
        d=c.execute("SELECT * FROM devices WHERE serial=?",(SERIAL,)).fetchone()
        require(hmac.compare_digest(d["token_hash"],digest(auth[7:])),"Device authentication failed",401)
        return d
    def audio_body(self):
        require(self.headers.get("X-Test-Audio")=="1","Explicit TEST upload required",403)
        require(self.headers.get("Content-Type","").split(";")[0]=="audio/wav","WAV required",415)
        try:n=int(self.headers.get("Content-Length","0"))
        except ValueError:raise ApiError(400,"Invalid length")
        require(44<n<=AUDIO_MAX,"Audio exceeds test limit",413)
        name=self.headers.get("X-Audio-Name","")
        raw=self.headers.get("X-Alert-Ids","")
        require(re.fullmatch(r"\d{1,10}(,\d{1,10}){0,23}",raw) is not None,"Invalid alert IDs")
        wav=self.rfile.read(n);require(len(wav)==n,"Incomplete upload",400)
        return name,[int(x) for x in raw.split(",")],wav
    def audio_response(self,wav,name):
        headers={"Accept-Ranges":"bytes","Content-Disposition":f'inline; filename="{name}"'}
        r=self.headers.get("Range")
        if not r:return self.send(200,wav,"audio/wav",headers)
        m=re.fullmatch(r"bytes=(\d*)-(\d*)",r)
        if not m or (not m[1] and not m[2]):return self.send(416,b"","audio/wav",{"Content-Range":f"bytes */{len(wav)}"})
        if not m[1]:start=max(0,len(wav)-int(m[2]));end=len(wav)-1
        else:start=int(m[1]);end=min(len(wav)-1,int(m[2]) if m[2] else len(wav)-1)
        if start>end:return self.send(416,b"","audio/wav",{"Content-Range":f"bytes */{len(wav)}"})
        headers["Content-Range"]=f"bytes {start}-{end}/{len(wav)}"
        return self.send(206,wav[start:end+1],"audio/wav",headers)
    def dispatch(self):
        path=urlsplit(self.path).path;post=self.command=="POST"
        # Container healthcheck never needs TLS or access to private data.
        if not post and path=="/health" and self.client_address[0]=="127.0.0.1" and self.headers.get("Host")=="127.0.0.1:8080":
            return self.send(200,{"ok":True,"test":True})
        if HOSTED:
            require(self.headers.get("Host","").lower() in (PUBLIC_HOST,PUBLIC_HOST+":443"),"Invalid host",403)
            # Only the trusted reverse proxy may reach this private listener.
            require(self.headers.get("X-Forwarded-Proto")=="https","HTTPS required",403)
        if self.server.device_only or (HOSTED and path.startswith("/api/v1/device/")):
            require(path.startswith("/api/v1/device/"),"Not found",404)
            if path=="/api/v1/device/test-audio" and post:
                require(not HOSTED or HOSTED_AUDIO,"Hosted test audio disabled",403)
                # Read network data outside the SQLite write transaction, so alerts remain responsive.
                with db() as c:self.device(c)
                name,ids,wav=self.audio_body()
                with db(True) as c:
                    d=self.device(c)
                    return self.committed(c,202,store_test_audio(c,d["serial"],name,ids,wav))
            if post:
                with db() as c:self.device(c)
                payload=self.body()
            with db(post or path=="/api/v1/device/config") as c:
                d=self.device(c)
                if path=="/api/v1/device/location-tests" and post:return self.committed(c,200,store_location_test(c,d,payload))
                if path=="/api/v1/device/events" and post:return self.committed(c,202,add_event(c,d,payload))
                if path=="/api/v1/device/heartbeat" and post:return self.committed(c,200,heartbeat(c,d,payload))
                if path=="/api/v1/device/config" and not post:return self.committed(c,200,{**config(d),"prototype":prototype_config(c,d)})
                if path=="/api/v1/device/config-ack" and post:
                    p=payload;require(set(p)=={"test","version"} and p["test"] is True and p["version"]==d["config_version"])
                    c.execute("UPDATE devices SET applied_version=? WHERE serial=?",(p["version"],d["serial"]));return self.committed(c,200,{"test":True,"applied":True})
                m=re.fullmatch(r"/api/v1/device/events/(\d+)/location",path)
                if m and post:return self.committed(c,200,event_location(c,d,int(m[1]),payload))
                m=re.fullmatch(r"/api/v1/device/events/(\d+)/status",path)
                if m and not post:return self.committed(c,200,event_status(c,d["serial"],int(m[1])))
                raise ApiError(404,"Unknown endpoint")
        if not HOSTED:
            require(self.headers.get("Host") in LOCAL_HOSTS,"Dashboard is localhost only",403)
        if post:
            origins=("https://"+PUBLIC_HOST,) if HOSTED else (None,)+tuple("http://"+h for h in LOCAL_HOSTS)
            require(self.headers.get("Origin") in origins,"Invalid origin",403)
        if not post and path in ("/","/app.js","/style.css","/location-map.js"):
            name="index.html" if path=="/" else path[1:];ctype={"index.html":"text/html","app.js":"text/javascript","location-map.js":"text/javascript","style.css":"text/css"}[name]
            return self.send(200,(STATIC/name).read_bytes(),ctype+"; charset=utf-8")
        if not post and path=="/health":return self.send(200,{"ok":True,"test":True})
        if post and path=="/portal/login":
            login_limit()
            p=self.body();require(p.get("username")=="owner" and isinstance(p.get("password"),str) and hmac.compare_digest(p["password"].encode(),OWNER.encode()),"Invalid login",401)
            token=secrets.token_urlsafe(32);csrf=secrets.token_urlsafe(24)
            with db(True) as c:
                c.execute("DELETE FROM sessions WHERE expires<=?",(time.time(),))
                c.execute("INSERT INTO sessions VALUES(?,?,?)",(digest(token),csrf,time.time()+43200))
            return self.send(200,{"csrf":csrf,"role":"Account owner"},extra={"Set-Cookie":f"lw_session={token}; HttpOnly; SameSite=Strict; Path=/; Max-Age=43200"+COOKIE_SUFFIX})
        if post:
            with db() as c:self.session(c,True)
            payload=self.body()
        with db(post) as c:
            s=self.session(c,post)
            if path=="/portal/location-tests" and not post:return self.committed(c,200,test_snapshot(c))
            if path=="/portal/location-tests/reference" and post:return self.committed(c,200,test_reference(c,payload))
            if path=="/portal/prototype" and post:return self.committed(c,200,prototype_action(c,payload))
            if path=="/portal/location-tests/clear" and post:
                require(payload=={},"Invalid request")
                c.execute("DELETE FROM location_test_results")
                return self.committed(c,200,{"ok":True})
            if path=="/portal/evidence" and not post:return self.committed(c,200,{"test":True,"packets":evidence_packets(c)})
            m=re.fullmatch(r"/portal/evidence/packet/(\d+)\.zip",path)
            if m and not post:
                packets=evidence_packets(c,int(m[1]));require(packets,"Unknown alert",404)
                packet=packets[0];buf=io.BytesIO()
                with zipfile.ZipFile(buf,"w",compression=zipfile.ZIP_STORED) as z:
                    z.writestr("manifest.json",json.dumps({"test":True,**packet},indent=2))
                    for a in packet["audio"]:
                        wav=c.execute("SELECT wav FROM test_audio WHERE serial=? AND name=?",(packet["serial"],a["name"])).fetchone()
                        z.writestr(a["name"],wav["wav"])
                return self.send(200,buf.getvalue(),"application/zip",{"Content-Disposition":f'attachment; filename="TEST-evidence-{SERIAL}-{packet["id"]}.zip"'})
            m=re.fullmatch(r"/portal/evidence/audio/(LW_\d{1,10}_[0-9a-fA-F]{8}\.wav)",path)
            if m and not post:
                row=c.execute("SELECT wav FROM test_audio WHERE serial=? AND name=?",(SERIAL,m[1])).fetchone()
                require(row is not None,"Recording unavailable",404)
                return self.audio_response(row["wav"],m[1])
            if path=="/portal/session" and not post:return self.committed(c,200,{"csrf":s["csrf"],"role":"Account owner"})
            if path=="/portal/snapshot" and not post:return self.committed(c,200,snapshot(c))
            if path=="/portal/logout" and post:
                c.execute("DELETE FROM sessions WHERE token_hash=?",(s["token_hash"],));return self.committed(c,200,{"ok":True},extra={"Set-Cookie":"lw_session=; HttpOnly; SameSite=Strict; Path=/; Max-Age=0"+COOKIE_SUFFIX})
            if not post:raise ApiError(404,"Unknown endpoint")
            p=payload;serial=p.get("serial")
            require(isinstance(serial,str),"Device required")
            d=c.execute("SELECT * FROM devices WHERE serial=?",(serial,)).fetchone();require(d is not None,"Unknown device",404)
            if path=="/portal/ack":
                i=p.get("id");require(uint(i,False))
                row=c.execute("SELECT * FROM events WHERE serial=? AND id=? AND incident>0",(serial,i)).fetchone();require(row is not None,"Unknown alert",404)
                if row["ack_at"] is None:
                    c.execute("UPDATE events SET ack_at=? WHERE serial=? AND id=?",(time.time(),serial,i));audit(c,"manager.acknowledged",serial,i)
                return self.committed(c,200,event_status(c,serial,i))
            if path=="/portal/resolve":
                i=p.get("id");require(uint(i,False));require(c.execute("SELECT 1 FROM incidents WHERE serial=? AND id=?",(serial,i)).fetchone(),"Unknown incident",404)
                require(not c.execute("SELECT 1 FROM events WHERE serial=? AND incident=? AND ack_at IS NULL",(serial,i)).fetchone(),"Acknowledge every alert before resolution",409)
                c.execute("UPDATE incidents SET resolved=COALESCE(resolved,?) WHERE serial=? AND id=?",(time.time(),serial,i))
                if d["transport"]=="simulator":c.execute("UPDATE devices SET sim_incident=0 WHERE serial=? AND sim_incident=?",(serial,i))
                clear_locations(serial,"incident",i)
                audit(c,"manager.resolved",serial,i);return self.committed(c,200,{"ok":True})
            if path=="/portal/config":
                v=p.get("visit_seconds");require(type(v) is int and 60<=v<=10800,"Visit timeout 60–10800 seconds")
                c.execute("UPDATE devices SET visit_seconds=?,config_version=config_version+1 WHERE serial=?",(v,serial))
                if d["transport"]=="simulator":c.execute("UPDATE devices SET applied_version=config_version WHERE serial=?",(serial,))
                audit(c,"config.changed",serial);return self.committed(c,200,{"ok":True})
            if path=="/portal/simulate":
                require(d["transport"]=="simulator","Physical device cannot be simulated",403)
                action=p.get("action");now=time.time()
                if action=="battery":
                    b=p.get("battery");require(type(b) is int and 0<=b<=100);c.execute("UPDATE devices SET battery=?,last_seen=? WHERE serial=?",(b,now,serial));return self.committed(c,200,{"ok":True})
                if action=="offline":c.execute("UPDATE devices SET last_seen=NULL WHERE serial=?",(serial,));return self.committed(c,200,{"ok":True})
                if action=="online":c.execute("UPDATE devices SET last_seen=? WHERE serial=?",(now,serial));return self.committed(c,200,{"ok":True})
                if action=="privacy":c.execute("UPDATE devices SET privacy=NOT privacy,last_seen=? WHERE serial=?",(now,serial));return self.committed(c,200,{"ok":True})
                require(action in ("green","amber","red"))
                i=d["sim_next"];v=d["sim_visit"];inc=d["sim_incident"]
                if action=="green":k="visit.ended" if v else "visit.started";v=v or i;link=0
                else:k="alert.concern" if action=="amber" else "alert.sos_test";inc=inc or i;link=inc
                result=add_event(c,d,{"id":i,"type":k,"visit":v,"incident":link,"privacy":bool(d["privacy"]),"uptime_ms":0,"test":True})
                c.execute("UPDATE devices SET sim_next=?,sim_visit=?,sim_incident=?,last_seen=? WHERE serial=?",(i+1,0 if k=="visit.ended" else v,inc,now,serial))
                return self.committed(c,202,result)
            raise ApiError(404,"Unknown endpoint")
    def route(self):
        try:self.dispatch()
        except ApiError as e:self.send(e.status,{"error":e.message})
        except (BrokenPipeError,ConnectionResetError,TimeoutError):pass
        except Exception as e:
            print("Request failed:",type(e).__name__,flush=True)
            try:self.send(500,{"error":"Server error"})
            except (OSError,TimeoutError):pass
    do_GET=route
    do_POST=route
def main():
    if MODE not in ("local","hosted"):raise SystemExit("Invalid DEPLOYMENT_MODE")
    if len(OWNER)<16 or len(TOKEN)<32:raise SystemExit("Missing setup credentials.")
    if HOSTED:
        if not re.fullmatch(r"(?=.{1,253}$)(?:[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\.)+[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?",PUBLIC_HOST):
            raise SystemExit("PUBLIC_HOST must be the exact public DNS hostname, without scheme, port or path.")
        if len(OWNER)<24 or len(TOKEN)<43 or OWNER==TOKEN:
            raise SystemExit("Hosted mode requires distinct randomly generated owner password (24+) and device token (43+).")
    initialise()
    portal=ThreadingHTTPServer(("0.0.0.0",8080),Handler);portal.device_only=False
    if not HOSTED:
        api=ThreadingHTTPServer(("0.0.0.0",8443),Handler);api.device_only=True
        ctx=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER);ctx.minimum_version=ssl.TLSVersion.TLSv1_2
        ctx.load_cert_chain(os.environ.get("TLS_CERT","/tls/server.pem"),os.environ.get("TLS_KEY","/tls/server.key"))
        api.socket=ctx.wrap_socket(api.socket,server_side=True)
        threading.Thread(target=api.serve_forever,daemon=True).start()
    def expire():
        while True:time.sleep(5);purge_locations()
    threading.Thread(target=expire,daemon=True).start()
    print("TEST only: "+("hosted reverse-proxy listener :8080" if HOSTED else "localhost portal :8080; device HTTPS :8443")+"; no emergency response",flush=True)
    portal.serve_forever()
if __name__=="__main__":main()
