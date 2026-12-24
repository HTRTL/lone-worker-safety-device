#pragma once
#include <Arduino.h>
#include <esp_system.h>
#include <time.h>
#include "GnssParse.h"
struct TestFix {
  uint8_t status=0; // 0 unavailable, 1 fix, 2 timeout, 3 modem error
  double lat=0,lon=0;
  uint32_t elapsed=0;
  int32_t accuracy=-1, satellites=-1;
  float hdop=-1;
};
struct LocationReport { uint32_t id=0; TestFix gnss{},lbs{}; bool remote=false; };
// Explicit, idle-only comparison: LBS then GNSS. Never creates visit/alert evidence.
class LocationTest {
  enum Stage { Idle, Lbs, Power, Wait, Query, Stop };
  Stage stage=Idle;
  uint32_t start=0,deadline=0,powered=0,next=0;
  bool lbsOK=false,lbsResult=false,cancel=false,ready=false,clean=true;
  LocationReport report{};
  void issue(Stage s,const char* cmd,uint32_t now,uint32_t timeout=10000){
    stage=s;deadline=now+timeout;
    Serial.print("LOC > ");Serial.println(cmd);Serial1.print(cmd);Serial1.print("\r");
  }
  void power(uint32_t now){
    if(cancel){finish(true);return;}
    powered=now;issue(Power,"AT+CGNSSPWR=1",now);
  }
  void stop(uint32_t now){issue(Stop,"AT+CGNSSPWR=0",now);}
  void finish(bool confirmed){
    clean=confirmed;stage=Idle;ready=!cancel&&confirmed;
    Serial.printf("LOC finished: cellular=%u GNSS=%u report=%s\n",report.lbs.status,report.gnss.status,ready?"queued in RAM":"not queued");
    if(!confirmed)Serial.println("LOC cleanup unconfirmed; power cycle before further modem tests");
    if(!ready)report=LocationReport{};
  }
  void parseGnss(const char* s,uint32_t now){
    if(strncmp(s,"+CGNSSINFO:",11))return;
    gpsparse::Fix f;
    if(gpsparse::parse(s,f)){
      auto wall=time(nullptr);
      if(wall>=1700000000 && llabs((long long)wall-f.utc)<=15){
        report.gnss.status=1;report.gnss.lat=f.lat;report.gnss.lon=f.lon;
        report.gnss.elapsed=now-powered;
      }
    }
    char buf[256];if(strlen(s+11)>=sizeof(buf))return;strcpy(buf,s+11);
    char* fields[20]{};int n=0;char* p=buf;
    while(n<20){fields[n++]=p;char* comma=strchr(p,',');if(!comma)break;*comma=0;p=comma+1;}
    if(n>=16){
      int total=0;bool valid=true;
      for(int i=1;i<=3;i++){char* end;long v=strtol(fields[i],&end,10);if(end==fields[i]||*end||v<0||v>100){valid=false;break;}total+=v;}
      if(valid)report.gnss.satellites=total;
      char* end;float h=strtof(fields[14],&end);
      if(end!=fields[14]&&!*end&&isfinite(h)&&h>=0&&h<=99.99)report.gnss.hdop=h;
    }
  }
public:
  bool active()const{return stage!=Idle;}
  bool cleanupOK()const{return clean;}
  bool pending()const{return ready;}
  LocationReport data()const{return report;}
  void sent(){ready=false;report=LocationReport{};}
  void discard(){if(ready){sent();Serial.println("LOC unsent sample discarded");}}
  void begin(uint32_t now,uint32_t id=0){
    if(active()||ready)return;
    report=LocationReport{};report.remote=id!=0;report.id=id?id:esp_random();if(!report.id)report.id=1;
    start=now;cancel=false;clean=true;lbsOK=lbsResult=false;
    Serial.println("LOC TEST: one vendor cellular lookup, then up to 90s GNSS; test location uploaded on Wi-Fi, no visits or incidents");
    issue(Lbs,"AT+CLBS=1",now,65000);
  }
  void line(const char* s,uint32_t now){
    if(!active())return;
    bool ok=!strcmp(s,"OK"),err=!strcmp(s,"ERROR")||!strncmp(s,"+CME ERROR",10);
    if(stage==Lbs){
      if(!strncmp(s,"+CLBS:",6)){
        int rc=-1;double lat=0,lon=0;int acc=-1;
        int fields=sscanf(s,"+CLBS: %d,%lf,%lf,%d",&rc,&lat,&lon,&acc);
        lbsResult=true;report.lbs.elapsed=now-start;
        if(fields==4&&rc==0&&isfinite(lat)&&isfinite(lon)&&fabs(lat)<=90&&fabs(lon)<=180&&acc>=0&&acc<=1000000){
          report.lbs.status=1;report.lbs.lat=lat;report.lbs.lon=lon;report.lbs.accuracy=acc;
        }else report.lbs.status=3;
      }
      if(ok)lbsOK=true;
      if(err){report.lbs.status=3;report.lbs.elapsed=now-start;power(now);}
      else if(lbsOK&&lbsResult)power(now);
      return;
    }
    if(stage==Query)parseGnss(s,now);
    if(!ok&&!err)return;
    if(stage==Power){
      if(err){report.gnss.status=3;report.gnss.elapsed=now-powered;stop(now);}
      else if(cancel)stop(now);
      else {stage=Wait;next=now+1000;}
    }else if(stage==Query){
      if(cancel||report.gnss.status==1)stop(now);
      else if(err){report.gnss.status=3;report.gnss.elapsed=now-powered;stop(now);}
      else {stage=Wait;next=now+5000;}
    }else if(stage==Stop)finish(ok);
  }
  void tick(uint32_t now,bool stopRequested){
    if(!active())return;
    if(stopRequested)cancel=true;
    if(stage==Wait){
      if(cancel||now-powered>=90000u){
        report.gnss.status=2;report.gnss.elapsed=now-powered;stop(now);
      }else if(int32_t(now-next)>=0)issue(Query,"AT+CGNSSINFO",now);
    }else if(int32_t(now-deadline)>=0){
      // A late response may belong to the old command; do not send another.
      finish(false);
    }
  }
};
