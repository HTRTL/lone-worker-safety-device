#include <Arduino.h>
#include <Preferences.h>
#include <esp_system.h>
#include <esp_attr.h>
#include "Board.h"
#include "Domain.h"
#include "Feedback.h"
#include "Battery.h"
#include "Recorder.h"
#include "AudioUpload.h"
#include "Gnss.h"
#include "DeviceTransport.h"
#include "PppBench.h"

using namespace domain;
Preferences prefs;
State state;
Input green,amber,red,privacySwitch;
Feedback feedback;
Battery battery;
Recorder recorder;
AudioUpload uploader;AudioReport lastAudio{};bool uploaderReady=false;
Gnss gnss;
DeviceTransport network;
bool networkReady=false,networkBusy=false,configAck=false;
constexpr uint32_t PPP_DATA_MAGIC=0xb63ca792u,PPP_CMUX_MAGIC=0x45a9fe21u;
RTC_NOINIT_ATTR uint32_t pppBootFlag;
RTC_NOINIT_ATTR uint32_t pppBootInverse;
bool pppBenchBoot=false;
uint32_t appliedVersion=0,visitDuration=board::VISIT_MS,currentVisitDuration=board::VISIT_MS;
uint32_t nextRequest=0,nextLocAttempt=0,lastHeartbeat=0,lastConfig=0,lastStatus=0;
uint8_t audioStorage=0;
uint32_t failures=0;

bool storageOK=false, audioTask=false, audioArmed=false, audioActive=false;
bool localArm=false,remoteUpload=false,recordCopy=false;
uint32_t remoteRecord=0,blockedRecord=0,recordDeadline=0,recordDuration=30000,remoteLoc=0,locDeadline=0;
bool audioFault=false, hapticFault=false, eventFault=false, privacy=false;
bool visitClockKnown=false, overdueWarned=false;
uint32_t visitStart=0, lastBattery=0, previewUntil=0, lastPendingWarning=0;
char command[128]{};size_t commandLength=0;bool commandOverflow=false;
const char* receiptName(Receipt s){return s==Receipt::Pending?"pending":s==Receipt::Accepted?"api_accepted":"manager_acknowledged";}
bool save(const State& candidate){
  if(!storageOK || prefs.putBytes("state",&candidate,sizeof(candidate))!=sizeof(candidate)){
    eventFault=true;Serial.println("FAULT event persistence failed");feedback.push(Cue::Fault);return false;
  }
  state=candidate;return true;
}
void printEvent(const Event& e) {
  Serial.printf("TEST id=%lu type=%s visit=%lu incident=%lu privacy=%s location=%s receipt=%s uptime_ms=%lu time_quality=unsynced\n",
    (unsigned long)e.id,name(e.kind),(unsigned long)e.visit,(unsigned long)e.incident,e.privacy?"ON":"OFF",
    e.privacy&&!alert(e.kind)?"suppressed":"event_only",receiptName(e.receipt),(unsigned long)e.uptime);
}
void status(){
  Serial.printf("STATUS visit=%lu visit_clock=%s overdue=%s incident=%lu severity=%s privacy=%s queued=%u audio=%s audio_armed=%s nvs=%s\n",
    (unsigned long)state.visit,state.visit?(visitClockKnown?"monotonic":"unknown_after_reboot"):"none",
    state.overdue?"YES":"NO",(unsigned long)state.incident,state.incident?(state.sos?"TEST_SOS":"concern"):"none",privacy?"ON":"OFF",
    state.count,audioActive?"recording":"idle",audioArmed?"YES":"NO",storageOK?"ready":"fault");
  for(size_t i=0;i<state.count;i++)printEvent(state.events[i]);
}
void trigger(Kind k,uint32_t now) {
  if(gnss.diagnosticSession())gnss.endDiagnostics();
  State next=state;Event e{};
  bool queued=append(next,k,privacy,now,e)&&save(next);
  if(alert(k)){
    // Recording is independent of whether the event could be saved.
    if(audioArmed && audioTask && !privacy) {
      if(!audioActive)recordCopy=localArm||remoteUpload;
      uint32_t id=queued?e.id:(esp_random()|0x80000000u);
      if(!recorder.request(id,localArm?board::RECORD_MS:recordDuration)){audioFault=true;feedback.push(Cue::Fault);Serial.println("FAULT audio request failed");}
    }else{Serial.println("TEST audio not armed/available; no recording");}
  }
  if(!queued){
    eventFault=true;
    Serial.print("TEST NOT QUEUED: ");Serial.println(name(k));
    feedback.push(Cue::Fail);return;
  }
  printEvent(e);
  gnss.add(e,now);
  switch(k){
    case Kind::CheckIn:currentVisitDuration=visitDuration;visitStart=now;visitClockKnown=true;overdueWarned=false;feedback.push(Cue::In);break;
    case Kind::CheckOut:visitClockKnown=false;overdueWarned=false;feedback.push(Cue::Out);break;
    case Kind::Concern:feedback.push(Cue::Concern);break;
    case Kind::SOS:feedback.push(Cue::SOS);break;
    case Kind::Overdue:feedback.push(Cue::Overdue);break;
  }
  if(alert(k))Serial.println("TEST locally queued only; NOT sent, no emergency response");
}
void help(){
  Serial.println("Commands: S status | B battery + LED preview | R ARM TEST recording + local dashboard copies | X stop/disarm recording | U retry last audio upload");
  Serial.println("M modem diagnostics (idle only) | NET cellular HTTP probe | TLS / TLSBAD modem HTTPS diagnostics | GPS 5-minute GNSS test | LOC location comparison upload | DROPLOC discard pending sample | Q exit | AT... modem command");
  Serial.println("PPPTEST / PPPCMUX: one-shot isolated 4G HTTPS bench, reboots and disables normal device functions until power cycle");
  Serial.println("Delivery, acknowledgement and resolution are controlled by the local API and dashboard.");
}
bool parseId(const char* s,uint32_t& id){
  if(*s!=' ' || !s[1])return false;
  uint64_t v=0;
  for(++s;*s;s++){if(*s<'0'||*s>'9')return false;v=v*10+(*s-'0');if(v>UINT32_MAX)return false;}
  id=(uint32_t)v;return id!=0;
}
void handleCommand(const char* c){
  if(!strcmp(c,"PPPTEST")||!strcmp(c,"PPPCMUX")){
    if(!pppbench::available()){Serial.println("PPP unavailable in installed Arduino framework");return;}
    bool pending=false;for(size_t i=0;i<state.count;i++)if(state.events[i].receipt==Receipt::Pending)pending=true;
    if(state.visit||state.incident||audioActive||audioArmed||!storageOK||pending||gnss.locationPending()||!gnss.modemIdleForPpp()){
      Serial.println("PPP bench requires idle device, disarmed recording, no pending location/events, and idle M diagnostics");return;
    }
    pppBootFlag=!strcmp(c,"PPPCMUX")?PPP_CMUX_MAGIC:PPP_DATA_MAGIC;
    pppBootInverse=~pppBootFlag;
    Serial.println("PPP bench reboot: normal alert functions will be disabled; power cycle afterward");
    Serial.flush();delay(100);ESP.restart();return;
  }
  if(!strcmp(c,"M")){
    if(state.visit||state.incident||audioActive||!storageOK)Serial.println("MODEM diagnostics require idle device and ready state");
    else gnss.startDiagnostics(millis());
  }
  else if(!strcmp(c,"GPS")){
    if(state.visit||state.incident||audioActive||!storageOK)Serial.println("GPS diagnostics require idle device");
    else if(privacy)Serial.println("GPS diagnostics unavailable while privacy mode is enabled");
    else gnss.gpsDiagnostics(millis());
  }
  else if(!strcmp(c,"LOC")){
    if(state.visit||state.incident||audioActive||!storageOK||privacy)Serial.println("LOC requires idle device and privacy OFF");
    else gnss.locationDiagnostics(millis());
  }
  else if(!strcmp(c,"DROPLOC"))gnss.discardLocation();
  else if(!strcmp(c,"TLS")||!strcmp(c,"TLSBAD")){
    if(state.visit||state.incident||audioActive||!storageOK)Serial.println("TLS requires idle device");
    else gnss.tlsDiagnostics(millis(),!strcmp(c,"TLSBAD"));
  }
  else if(!strcmp(c,"NET")){
    if(state.visit||state.incident||audioActive||!storageOK)Serial.println("CELL probe requires idle device");
    else gnss.internetProbe(millis());
  }
  else if(!strcmp(c,"Q"))gnss.endDiagnostics();
  else if(!strncmp(c,"AT",2))gnss.diagnosticCommand(c,millis());
  else if(!strcmp(c,"S")){status();Serial.printf("MODEM diagnostics=%s\n",gnss.diagnosticSession()?"active/closing":"off");}
  else if(!strcmp(c,"B")){battery.sample(true);previewUntil=millis()+3000;}
  else if(!strcmp(c,"R")){
    if(!audioTask){Serial.println("FAULT recording unavailable");return;}
    if(privacy){Serial.println("Privacy enabled");return;}localArm=true;audioArmed=true;Serial.println("TEST RECORDING ARMED: plaintext SD + local dashboard copy; consenting synthetic speech only");
  }
  else if(!strcmp(c,"X")){localArm=false;blockedRecord=remoteRecord;audioArmed=false;recordCopy=false;if(audioTask&&!recorder.stop()){audioFault=true;feedback.push(Cue::Fault);Serial.println("FAULT stop request failed");}}
  else if(!strcmp(c,"U")){if(privacy||!uploaderReady||!lastAudio.path[0]||!uploader.submit(lastAudio))Serial.println("TEST audio retry unavailable");}
  else help();
}
void networkTick(uint32_t now){
  if(!networkReady)return;
  NetworkResult result;
  if(network.poll(result)){
    networkBusy=false;
    if(result.op==NetworkOp::LocationTest){
      if(result.ok){gnss.locationSent(result.id);Serial.println("LOC comparison uploaded");}
      else if((result.code==409||result.code==422||result.code==404)&&gnss.locationPending()&&gnss.locationData().remote){gnss.locationSent(result.id);Serial.println("LOC remote test rejected or expired");}
      else Serial.printf("LOC upload unconfirmed HTTP=%d; sample retained in RAM\n",result.code);
      nextLocAttempt=now+(result.ok?250:10000);nextRequest=now+250;
    }else if(result.op==NetworkOp::Location){
      if(result.ok||result.code==404||result.code==409||result.code==422){gnss.done(result.id);Serial.printf("TEST GNSS update id=%lu HTTP=%d\n",(unsigned long)result.id,result.code);}
      nextRequest=now+(result.ok?250:2000);
    }else if(!result.ok){
      if(failures<6)++failures;
      uint32_t wait=1000u<<failures;nextRequest=now+(wait>30000u?30000u:wait);
      if(result.op==NetworkOp::ConfigAck && result.code==422){configAck=false;lastConfig=0;}
      Serial.printf("TEST network unconfirmed op=%u code=%d; pending retained\n",unsigned(result.op),result.code);
    }else{
      failures=0;nextRequest=now+250;
      if(result.op==NetworkOp::Event||result.op==NetworkOp::Status){
        State next=state;
        if(transition(next,result.id,Receipt::Accepted)&&save(next)){
          Serial.printf("TEST API receipt id=%lu; no response implied\n",(unsigned long)result.id);
          feedback.push(Cue::Accepted);
        }
        if(result.ack){
          next=state;
          if(transition(next,result.id,Receipt::Acknowledged)&&save(next)){
            Serial.printf("TEST manager acknowledgement id=%lu\n",(unsigned long)result.id);
            feedback.push(Cue::Ack);
          }
        }
        if(result.resolved&&state.incident==result.id){
          next=state;if(resolve(next)&&save(next))Serial.println("TEST incident resolution received; evidence unchanged");
        }
      }else if(result.op==NetworkOp::Config){
        if(result.proto){
          remoteLoc=result.locId;locDeadline=now+result.locTtl*1000;
          remoteRecord=result.recordId;recordDeadline=now+result.recordTtl*1000;recordDuration=result.recordDuration*1000;remoteUpload=result.upload;
        }else{remoteLoc=remoteRecord=0;remoteUpload=false;}
        if(result.version!=appliedVersion){
          appliedVersion=result.version;visitDuration=result.visitSeconds*1000;
          configAck=true;Serial.printf("TEST config applied v%lu visit=%lu seconds (next visit)\n",(unsigned long)appliedVersion,(unsigned long)result.visitSeconds);
        }
      }else if(result.op==NetworkOp::ConfigAck)configAck=false;
      else if(result.op==NetworkOp::Heartbeat && result.version!=appliedVersion)lastConfig=0;
    }
  }
  if(networkBusy||int32_t(now-nextRequest)<0)return;
  NetworkJob j{};
  // Pending events are sent in sequence to preserve visit dependencies.
  // Periodic heartbeat and config get a turn even during an event backlog.
  if(configAck){j.op=NetworkOp::ConfigAck;j.version=appliedVersion;}
  else if(now-lastHeartbeat>=15000||lastHeartbeat==0){
    lastHeartbeat=now;j.op=NetworkOp::Heartbeat;j.valid=battery.valid;j.battery=battery.percent;j.volts=battery.volts;
    j.privacy=privacy;j.recording=audioActive;j.storage=audioFault?2:audioStorage;j.count=state.count;j.version=appliedVersion;
  }else if(now-lastConfig>=10000||lastConfig==0){lastConfig=now;j.op=NetworkOp::Config;}
  else{
    bool found=false;
    for(size_t i=0;i<state.count;i++)if(state.events[i].receipt==Receipt::Pending){
      j.op=NetworkOp::Event;j.event=state.events[i];found=true;break;
    }
    if(!found&&now-lastStatus>=2000){
      lastStatus=now;
      // Round-robin acknowledged polling so a pending manager response cannot starve later alerts.
      static uint8_t cursor=0;
      for(size_t k=0;k<state.count;k++){
        size_t i=(cursor+k)%state.count;
        if(state.events[i].receipt==Receipt::Accepted){
          j.op=NetworkOp::Status;j.id=state.events[i].id;cursor=(i+1)%state.count;found=true;break;
        }
      }
      if(!found&&state.incident){j.op=NetworkOp::Status;j.id=state.incident;found=true;}
    }
    if(!found){gpsparse::Fix fix;uint32_t delay;
      if(gnss.pending(state,j.id,fix,delay)){j.op=NetworkOp::Location;j.lat=fix.lat;j.lon=fix.lon;j.fixUtc=fix.utc;j.fixDelay=delay;found=true;}
    }
    if(!found&&!privacy&&gnss.locationPending()&&int32_t(now-nextLocAttempt)>=0){
      j.op=NetworkOp::LocationTest;j.testLocation=gnss.locationData();j.id=j.testLocation.id;found=true;
    }
    if(!found)return;
  }
  networkBusy=network.submit(j);
}

void setup(){
  Serial.begin(115200);
  const uint32_t mode=pppBootFlag;
  const bool requested=esp_reset_reason()==ESP_RST_SW&&pppBootInverse==~mode&&(mode==PPP_DATA_MAGIC||mode==PPP_CMUX_MAGIC);
  pppBootFlag=0;pppBootInverse=0;
  if(requested){
    pppBenchBoot=true;
    // No Wi-Fi, GNSS UART, recorder, state mutation or transport tasks are started.
    pppbench::run(mode==PPP_CMUX_MAGIC);
    Serial.println("PPP bench inactive; full power cycle restores normal firmware");
    return;
  }
  Serial.printf("\nLONE WORKER %s | TEST ONLY | WIFI | NO EMERGENCY RESPONSE\n",board::VERSION);
  pinMode(board::GREEN,INPUT_PULLUP);pinMode(board::AMBER,INPUT_PULLUP);
  pinMode(board::RED,INPUT_PULLUP);pinMode(board::PRIVACY,INPUT_PULLUP);
  uint32_t now=millis();
  green.init(!digitalRead(board::GREEN),now);amber.init(!digitalRead(board::AMBER),now);
  red.init(!digitalRead(board::RED),now);privacySwitch.init(!digitalRead(board::PRIVACY),now);
  privacy=privacySwitch.stable;
  Wire.begin(board::SDA_PIN,board::SCL_PIN);Wire.setTimeOut(20);
  hapticFault=!feedback.begin();if(hapticFault)Serial.println("FAULT haptic init failed");
  storageOK=prefs.begin("lwwifi01",false);
  if(storageOK){
    size_t n=prefs.getBytesLength("state");
    if(n==0){storageOK=prefs.putBytes("state",&state,sizeof(state))==sizeof(state);}
    else if(n!=sizeof(state)||prefs.getBytes("state",&state,sizeof(state))!=sizeof(state)||state.magic!=MAGIC||state.count>CAPACITY||state.next==0){
      storageOK=false;state=State{}; // do not erase the invalid existing blob
    }
  }
  if(!storageOK){eventFault=true;Serial.println("FAULT state unavailable, no event persistence");feedback.push(Cue::Fault);}
  audioTask=recorder.begin();if(!audioTask){audioFault=true;Serial.println("FAULT audio task unavailable");}
  battery.sample();lastBattery=millis();previewUntil=lastBattery+3000;lastPendingWarning=lastBattery;
  networkReady=network.begin();if(!networkReady)Serial.println("FAULT network not configured; offline queue only");
  gnss.begin();
  uploaderReady=uploader.begin();if(!uploaderReady)Serial.println("FAULT test audio upload task unavailable");
  help();status();
}
void loop(){
  if(pppBenchBoot){delay(250);return;}
  uint32_t now=millis();
  privacySwitch.update(!digitalRead(board::PRIVACY),now,0);
  if(privacySwitch.stable!=privacy){privacy=privacySwitch.stable;lastHeartbeat=0;Serial.printf("Privacy %s; routine location policy %s; event-only GNSS\n",privacy?"ON":"OFF",privacy?"suppressed":"event_only");feedback.push(Cue::Privacy);}
  bool wasArmed=audioArmed;
  audioArmed=!privacy&&(localArm||(remoteRecord&&remoteRecord!=blockedRecord&&int32_t(recordDeadline-now)>0));
  if(privacy){localArm=false;blockedRecord=remoteRecord;}
  if(wasArmed&&!audioArmed){recordCopy=false;if(audioTask)recorder.stop();}
  bool g=green.update(!digitalRead(board::GREEN),now,600);
  bool a=amber.update(!digitalRead(board::AMBER),now,600);
  bool r=red.update(!digitalRead(board::RED),now,1500);
  if(r)trigger(Kind::SOS,now);
  if(a)trigger(Kind::Concern,now);
  if(g)trigger(state.visit?Kind::CheckOut:Kind::CheckIn,now);
  // RTC/UTC intentionally not simulated; after reboot a visit remains open but deadline unknown.
  if(state.visit&&visitClockKnown&&!overdueWarned&&now-visitStart>=currentVisitDuration){
    overdueWarned=true;trigger(Kind::Overdue,now);
  }
  AudioReport report;
  while(audioTask&&recorder.poll(report)){
    switch(report.state){
      case AudioState::Ready:audioStorage=1;Serial.println("SD ready; recording requires explicit test arm");break;
      case AudioState::Started:audioActive=true;Serial.printf("TEST audio started session=%lu\n",(unsigned long)report.session);break;
      case AudioState::Extended:Serial.printf("TEST audio extended trigger=%lu session=%lu\n",(unsigned long)report.event,(unsigned long)report.session);break;
      case AudioState::Finished:
      case AudioState::Stopped:audioActive=false;Serial.printf("TEST WAV finalised session=%lu bytes=%lu\n",(unsigned long)report.session,(unsigned long)report.bytes);
        lastAudio=report;if(recordCopy&&!privacy&&(localArm||remoteUpload)&&(!uploaderReady||!uploader.submit(report)))Serial.println("TEST audio copy queue unavailable; SD original retained; U retries latest");break;
      case AudioState::Error:audioActive=false;audioFault=true;feedback.push(Cue::Fault);Serial.println("FAULT audio/SD; event queue unaffected");break;
    }
  }
  if(now-lastBattery>=5000){lastBattery=now;battery.sample();}
  if(now-lastPendingWarning>=30000){
    lastPendingWarning=now;
    for(size_t i=0;i<state.count;i++){if(alert(state.events[i].kind)&&state.events[i].receipt==Receipt::Pending){Serial.println("TEST alert still offline/unconfirmed");feedback.push(Cue::Fail);break;}}
  }
  for(int i=0;i<64&&Serial.available();i++){
    char ch=Serial.read();
    if(ch=='\r'||ch=='\n'){
      if(commandOverflow)Serial.println("Command too long");
      else if(commandLength){command[commandLength]=0;handleCommand(command);}
      commandOverflow=false;commandLength=0;
    }else if(commandLength<sizeof(command)-1&&!commandOverflow){command[commandLength++]=ch;}
    else commandOverflow=true;
  }
  battery.led(now,audioActive,int32_t(previewUntil-now)>0,audioFault||hapticFault||eventFault);
  feedback.tick(now);
  gnss.remoteControl(int32_t(locDeadline-now)>0?remoteLoc:0,now,privacy||state.incident||!storageOK);
  gnss.tick(now,state,privacy);
  networkTick(now);
  delay(2);
}
