#pragma once
#include <Arduino.h>
#include <time.h>
#include "Board.h"
#include "Domain.h"
#include "GnssParse.h"
#include "GpsBench.h"
#include "LocationTest.h"
#include "TlsBench.h"
// All modem reads are bounded and non-blocking. No position is written to NVS/SD.
class Gnss {
  enum Mode { Off, Starting, Searching, Stopping };
  Mode mode=Stopping;
  uint32_t next=0;
  char line[256]{};size_t len=0;bool overflow=false;
  // Diagnostic session shares the GNSS UART; only one command may be outstanding.
  GpsBench gpsBench;
  LocationTest locationTest;
  TlsBench tlsBench;
  bool modemQuarantined=false;
  bool diag=false, diagBusy=false, diagExit=false, remoteLocation=false;
  uint32_t remoteStarted=0;
  bool lbsPending=false,lbsAck=false,lbsResult=false;
  uint32_t diagDeadline=0, diagTouched=0, diagLastRx=0;
  void finishDiag(){
    diag=false;diagBusy=false;diagExit=false;remoteLocation=false;len=0;overflow=false;
    lbsPending=false;lbsAck=false;lbsResult=false;
    Serial.println("MODEM diagnostics closed; automatic GNSS resumed");
  }
  static bool finalResult(const char* s){
    return !strcmp(s,"OK")||!strcmp(s,"ERROR")||
      !strncmp(s,"+CME ERROR",10)||!strncmp(s,"+CMS ERROR",10)||
      !strcmp(s,"NO CARRIER");
  }
  static bool allowed(const char* s){
    const char* commands[]={"AT","ATI","AT+CGMR","AT+CPIN?","AT+CSQ",
      "AT+COPS?","AT+CEREG?","AT+CGREG?","AT+CREG?","AT+CGATT?",
      "AT+CGDCONT?","AT+CGACT?","AT+CGPADDR","AT+CGPADDR=1",
      "AT+CSSLCFG=?","AT+CSSLCFG?","AT+CCERTLIST","AT+HTTPPARA=?","AT+CCLK?",
      "AT+CLBS=?","AT+CLBS=1","AT+CLBS=1,1","AT+CPSI?",
      "AT+CGDCONT=1,\"IP\",\"mob.asm.net\"","AT+CGACT=1,1"};
    for(const char* c:commands)if(!strcmp(s,c))return true;
    return false;
  }
  // One-shot modem-only probe. No application credentials or device data.
  enum Probe { ProbeIdle, ProbeSim, ProbeRegistration, ProbeAttach,
    ProbeInit, ProbeUrl, ProbeAction, ProbeTerm };
  Probe probe=ProbeIdle;
  bool probeEvidence=false, probeService=false, probeResponse=false;
  int probeCode=0;
  void probeSend(Probe p,const char* command,uint32_t now,uint32_t timeout=30000){
    probe=p;probeEvidence=false;diagBusy=true;diagTouched=now;diagDeadline=now+timeout;
    Serial.print("CELL > ");Serial.println(command);send(command);
  }
  void probeFinish(uint32_t now,bool cleaned){
    if(probeResponse)Serial.printf("CELL HTTP response: %d; modem internet path reached (not authenticated HTTPS)\n",probeCode);
    else Serial.println("CELL internet reachability NOT verified");
    if(!cleaned)Serial.println("CELL HTTP cleanup unconfirmed; power cycle modem before further tests");
    probe=ProbeIdle;probeService=false;diagBusy=false;diagTouched=now;
    if(!cleaned)diagExit=true;
  }
  void probeClose(uint32_t now){
    if(probeService)probeSend(ProbeTerm,"AT+HTTPTERM",now,30000);
    else probeFinish(now,true);
  }
  void probeLine(const char* s,uint32_t now){
    if(probe==ProbeIdle)return;
    if(probe==ProbeSim&&!strcmp(s,"+CPIN: READY"))probeEvidence=true;
    if(probe==ProbeRegistration){
      int n=0,stat=0;if(sscanf(s,"+CEREG: %d,%d",&n,&stat)==2)
        probeEvidence=stat==1||stat==5;
    }
    if(probe==ProbeAttach&&!strcmp(s,"+CGATT: 1"))probeEvidence=true;
    if(probe==ProbeAction){
      int method=-1,code=0,bytes=0;
      if(sscanf(s,"+HTTPACTION: %d,%d,%d",&method,&code,&bytes)==3&&method==0){
        probeCode=code;probeResponse=code>=100&&code<=599;
        Serial.printf("CELL HTTP action result=%d bytes=%d\n",code,bytes);
        // The modem first acknowledges the command and later reports the HTTP result.
        probeClose(now);return;
      }
      if(!strcmp(s,"OK"))return;
    }
    if(!finalResult(s))return;
    bool ok=!strcmp(s,"OK");
    if(probe==ProbeTerm){probeFinish(now,ok);return;}
    if(!ok){Serial.println("CELL modem rejected probe step");probeClose(now);return;}
    if(probe==ProbeInit)probeService=true;
    if(diagExit){probeClose(now);return;}
    switch(probe){
      case ProbeSim:
        if(probeEvidence)probeSend(ProbeRegistration,"AT+CEREG?",now);
        else {Serial.println("CELL SIM not ready");probeClose(now);}break;
      case ProbeRegistration:
        if(probeEvidence)probeSend(ProbeAttach,"AT+CGATT?",now);
        else {Serial.println("CELL not registered; wait and retry NET");probeClose(now);}break;
      case ProbeAttach:
        if(probeEvidence)probeSend(ProbeInit,"AT+HTTPINIT",now,120000);
        else {Serial.println("CELL not attached; check APN and CGATT");probeClose(now);}break;
      case ProbeInit:
        probeSend(ProbeUrl,"AT+HTTPPARA=\"URL\",\"http://example.com/\"",now);break;
      case ProbeUrl:
        probeSend(ProbeAction,"AT+HTTPACTION=0",now,120000);break;
      default:break;
    }
  }
  void probeTimeout(uint32_t now){
    Serial.println("CELL probe timed out; result unconfirmed");
    // A timed-out command may still be executing. Do not issue further
    // HTTP commands or pretend cleanup succeeded.
    probeFinish(now,false);diagLastRx=now;
  }
  struct Target {domain::Event e{};uint32_t started=0,utc=0;gpsparse::Fix fix{};bool ready=false;};
  Target targets[8]{};
  bool active()const {for(const auto& t:targets)if(t.e.id&&!t.ready)return true;return false;}
  void send(const char* command){Serial1.print(command);Serial1.print("\r");}
  void stop(uint32_t now){mode=Stopping;send("AT+CGNSSPWR=0");next=now+3000;}
  void handle(const char* s,uint32_t now){
    if(mode==Stopping&&!strcmp(s,"OK")){mode=Off;return;}
    if(mode==Starting&&(!strcmp(s,"OK")||!strcmp(s,"+CGNSSPWR: READY!"))){mode=Searching;next=now+1000;}
    if(mode!=Searching)return;
    gpsparse::Fix f;
    if(!gpsparse::parse(s,f))return;
    auto wall=time(nullptr);
    if(wall<1700000000||int64_t(f.utc)>int64_t(wall)+3||int64_t(wall)-f.utc>10)return;
    for(auto& t:targets)if(t.e.id&&!t.ready&&now-t.started<=90000&&t.utc&&f.utc>=t.utc){
      t.fix=f;t.ready=true;Serial.printf("TEST GNSS fix ready for event %lu (coordinates not logged)\n",(unsigned long)t.e.id);
    }
  }
public:
  bool diagnosticSession()const{return diag;}
  bool modemIdleForPpp()const{return diag&&!diagBusy&&!diagExit&&!modemQuarantined&&mode==Off&&!active()&&!Serial1.available()&&!len&&millis()-diagLastRx>=300;}
  void tlsDiagnostics(uint32_t now,bool invalid){
    if(!diag||diagExit||diagBusy||modemQuarantined||now-diagLastRx<300){
      Serial.println("TLS requires idle M diagnostic session");return;
    }
    tlsBench.begin(now,invalid);
    if(tlsBench.active()){diagBusy=true;diagTouched=now;}
  }
  void locationDiagnostics(uint32_t now){
    if(!diag||diagExit||diagBusy||modemQuarantined||now-diagLastRx<300||locationTest.pending()){
      Serial.println("LOC requires idle M session and no pending sample; wait for upload or discard with DROPLOC");return;
    }
    diagBusy=true;diagTouched=now;locationTest.begin(now);
  }
  void remoteControl(uint32_t id,uint32_t now,bool blocked){
    if(remoteLocation&&!diagExit&&(blocked||id!=remoteStarted))endDiagnostics();
    if(locationTest.pending()&&locationTest.data().remote&&(blocked||locationTest.data().id!=id))locationTest.discard();
    if(!id||blocked||id==remoteStarted||diag||mode!=Off||active()||modemQuarantined||
       locationTest.pending()||Serial1.available()||len)return;
    remoteStarted=id;remoteLocation=true;diag=true;diagBusy=true;diagExit=false;diagTouched=now;diagLastRx=now;
    locationTest.begin(now,id);
  }
  bool locationPending()const{return locationTest.pending();}
  LocationReport locationData()const{return locationTest.data();}
  void locationSent(uint32_t id){if(locationTest.pending()&&locationTest.data().id==id)locationTest.sent();}
  void discardLocation(){locationTest.discard();}

  void startDiagnostics(uint32_t now){
    if(modemQuarantined){Serial.println("MODEM unavailable; power cycle");return;}
    if(diag){Serial.println(diagExit?"MODEM waiting to close":"MODEM diagnostics already active");return;}
    if(mode!=Off||active()||Serial1.available()||len){
      Serial.println("MODEM GNSS busy or not confirmed off; retry M when idle");return;
    }
    diag=true;diagBusy=false;diagExit=false;diagTouched=now;diagLastRx=now;
    Serial.println("MODEM diagnostics active; type AT commands individually; Q exits");
    Serial.println("TEST ONLY: Wi-Fi still handles alerts; no emergency or cellular delivery");
  }
  void endDiagnostics(){
    if(!diag)return;
    diagExit=true;
    if(diagBusy)Serial.println("MODEM closing after current command completes; GNSS may be delayed");
    else diagTouched=millis();
  }
  void diagnosticCommand(const char* c,uint32_t now){
    if(!diag||diagExit){Serial.println("MODEM type M while idle to start diagnostics");return;}
    if(diagBusy){Serial.println("MODEM busy; wait for OK or ERROR");return;}
    if(now-diagLastRx<300){Serial.println("MODEM wait briefly for UART to settle, then retry");return;}
    if(!allowed(c)){Serial.println("MODEM command not allowed in this bench diagnostic build");return;}
    diagTouched=now;diagBusy=true;
    lbsPending=!strcmp(c,"AT+CLBS=1")||!strcmp(c,"AT+CLBS=1,1");
    lbsAck=false;lbsResult=false;
    if(lbsPending)Serial.println("TEST LBS: this request uses the modem vendor's external location service");
    diagDeadline=now+(!strcmp(c,"AT+CGACT=1,1")?150000u:lbsPending?60000u:30000u);
    Serial.print("MODEM > ");Serial.println(c);send(c);
  }
  void gpsDiagnostics(uint32_t now){
    if(!diag||diagExit||diagBusy||now-diagLastRx<300){
      Serial.println("GPS enter idle modem diagnostics with M; wait briefly before GPS");return;
    }
    diagBusy=true;diagTouched=now;gpsBench.start(now);
  }
  void internetProbe(uint32_t now){
    if(!diag||diagExit||diagBusy||now-diagLastRx<300){
      Serial.println("CELL enter idle modem diagnostics with M; wait before NET");return;
    }
    probeResponse=false;probeCode=0;probeService=false;
    Serial.println("CELL TEST ONLY: HTTP GET example.com via A7670E; no secrets or evidence");
    probeSend(ProbeSim,"AT+CPIN?",now);
  }
  void begin(){Serial1.begin(115200,SERIAL_8N1,board::MODEM_RX,board::MODEM_TX);stop(millis());}
  void add(const domain::Event& e,uint32_t now){
    if(!domain::alert(e.kind)&&(e.kind!=domain::Kind::CheckIn||e.privacy))return;
    for(auto& t:targets)if(!t.e.id){
      auto wall=time(nullptr);if(wall<1700000000){Serial.println("TEST GNSS skipped: clock not synced");return;}
      t=Target{};t.e=e;t.started=now;t.utc=uint32_t(wall);
      Serial.printf("TEST GNSS requested for event %lu\n",(unsigned long)e.id);return;
    }
    Serial.println("TEST GNSS queue full; event delivery unaffected");
  }
  void tick(uint32_t now,const domain::State& state,bool privacy){
    for(auto& t:targets)if(t.e.id){
      bool relevant=domain::alert(t.e.kind)?state.incident==t.e.incident:(!privacy&&state.visit==t.e.visit);
      if(!relevant||now-t.started>(t.ready?120000u:90000u)){
        Serial.printf("TEST GNSS %s id=%lu\n",relevant?"expired/no fix":"cancelled",(unsigned long)t.e.id);t=Target{};
      }
    }
    if(privacy)locationTest.discard();
    if(modemQuarantined)return;
    if(diag){
      if(((state.visit&&!remoteLocation)||state.incident|| (remoteLocation&&active()))&&!diagExit)endDiagnostics();
      bool gpsWasActive=gpsBench.active(),locWasActive=locationTest.active(),tlsWasActive=tlsBench.active();
      for(int i=0;i<256&&Serial1.available();i++){
        char c=Serial1.read();diagLastRx=now;
        if(tlsWasActive&&tlsBench.waitingPrompt()&&c=='>'){
          len=0;overflow=false;tlsBench.prompt(now);continue;
        }
        if(c=='\r'||c=='\n'){
          if(len&&!overflow){
            line[len]=0;
            if(tlsWasActive){if(tlsBench.active())tlsBench.line(line,now);}
            else if(locWasActive){if(locationTest.active())locationTest.line(line,now);}
            else if(gpsBench.active())gpsBench.line(line,now);
            else if(line[0]!='$'){ // Never echo unsolicited raw NMEA with coordinates.
              Serial.print("MODEM < ");Serial.println(line);
              if(probe!=ProbeIdle)probeLine(line,now);
            else if(diagBusy&&lbsPending){
              if(!strncmp(line,"+CLBS:",6))lbsResult=true;
              if(!strcmp(line,"OK"))lbsAck=true;
              bool failed=finalResult(line)&&strcmp(line,"OK");
              if(failed||(lbsAck&&lbsResult)){
                lbsPending=false;diagBusy=false;diagTouched=now;
                Serial.println(failed?"TEST LBS command rejected":"TEST LBS response complete; inspect result code and reported accuracy");
              }
            }
            else if(diagBusy&&finalResult(line)){diagBusy=false;diagTouched=now;}
            }
          }else if(overflow)Serial.println("MODEM response line too long (discarded)");
          len=0;overflow=false;
        }else if(len<sizeof(line)-1&&!overflow)line[len++]=c;else overflow=true;
      }
      if(tlsWasActive){
        tlsBench.tick(now,diagExit||state.visit||state.incident);
        if(!tlsBench.active()){
          diagBusy=false;diagTouched=now;diagLastRx=now;
          if(!tlsBench.cleanupOK()){finishDiag();modemQuarantined=true;}
        }
        return;
      }
      if(locWasActive){
        locationTest.tick(now,diagExit||privacy||(state.visit&&!remoteLocation)||state.incident||(remoteLocation&&active()));
        if(!locationTest.active()){
          diagBusy=false;diagTouched=now;diagLastRx=now;
          if(!locationTest.cleanupOK()){finishDiag();modemQuarantined=true;}
          else if(remoteLocation)finishDiag();
        }
        return;
      }
      if(gpsWasActive){
        gpsBench.tick(now,diagExit||privacy);
        if(!gpsBench.active()){diagBusy=false;diagTouched=now;diagLastRx=now;}
        return;
      }
      if(probe!=ProbeIdle&&int32_t(now-diagDeadline)>=0)probeTimeout(now);
      if(diagBusy&&int32_t(now-diagDeadline)>=0){
        Serial.println("MODEM command timed out; closing diagnostics; GNSS may be unavailable");
        lbsPending=false;diagBusy=false;diagExit=true;diagLastRx=now;diagTouched=now;
      }
      if(!diagBusy&&!diagExit&&now-diagTouched>=120000u){
        Serial.println("MODEM idle timeout");diagExit=true;
      }
      if(diagExit&&!diagBusy&&now-diagLastRx>=1000u){finishDiag();stop(now);}
      return;
    }
    // Read pending UART lines before issuing another command.
    for(int i=0;i<256&&Serial1.available();i++){
      char c=Serial1.read();if(c=='\r'||c=='\n'){
        if(len&&!overflow){line[len]=0;handle(line,now);}len=0;overflow=false;
      }else if(len<sizeof(line)-1&&!overflow)line[len++]=c;else overflow=true;
    }
    bool wanted=active();
    if(!wanted&&(mode==Starting||mode==Searching)){stop(now);return;}
    if(mode==Off&&wanted){send("AT+CGNSSPWR=1");mode=Starting;next=now+10000;return;}
    if(int32_t(now-next)<0)return;
    if(mode==Stopping){if(wanted){send("AT+CGNSSPWR=1");mode=Starting;next=now+10000;}else stop(now);return;}
    if(mode==Starting){ // Some revisions reply ERROR when already powered; try a position query.
      mode=Searching;next=now;
    }
    if(mode==Searching){send("AT+CGNSSINFO");next=now+10000;}
  }
  bool pending(const domain::State& state,uint32_t& id,gpsparse::Fix& fix,uint32_t& delay){
    for(auto& t:targets)if(t.e.id&&t.ready){
      bool queued=false;for(size_t i=0;i<state.count;i++)if(state.events[i].id==t.e.id&&state.events[i].receipt==domain::Receipt::Pending)queued=true;
      if(queued)continue;
      id=t.e.id;fix=t.fix;delay=t.fix.utc-t.utc;return true;
    }
    return false;
  }
  void done(uint32_t id){for(auto& t:targets)if(t.e.id==id)t=Target{};}
};
