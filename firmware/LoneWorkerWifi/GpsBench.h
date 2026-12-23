#pragma once
#include <Arduino.h>
#include "GnssParse.h"
#include <stdio.h>
#include <string.h>

// Bench-only receiver test, no coordinates logged, uploaded or persisted.
class GpsBench {
  enum Stage { Idle, Power, Warmup, RouteRead, RouteSet, RawOn,
    Running, Query, RawOff, RouteRestore, PowerOff };
  Stage stage=Idle;
  uint32_t started=0,deadline=0,nextQuery=0,lastGga=0,lastProgress=0;
  bool cancel=false,fix=false,rawSeen=false,routeChanged=false,rawRequested=false,cleanupOK=true;
  int oldParsed=0,oldRaw=0;
  bool routeKnown=false;
  void issue(Stage next,const char* cmd,uint32_t now){
    stage=next;deadline=now+10000;
    Serial.print("GPS > ");Serial.println(cmd);Serial1.print(cmd);Serial1.print("\r");
  }
  void found(uint32_t now){
    if(!fix){fix=true;Serial.printf("GPS first valid fix after %lu s (power-on, not forced cold start)\n",(unsigned long)((now-started)/1000));}
  }
  void run(uint32_t now){
    stage=Running;nextQuery=now;lastProgress=now;
    Serial.println("GPS observing for up to five minutes; GSV entries show satellite signal when available");
  }
  void cleanup(uint32_t now){
    if(rawRequested){rawRequested=false;issue(RawOff,"AT+CGNSSTST=0",now);}
    else if(routeChanged){
      routeChanged=false;char cmd[48];snprintf(cmd,sizeof(cmd),"AT+CGNSSPORTSWITCH=%d,%d",oldParsed,oldRaw);
      issue(RouteRestore,cmd,now);
    }else issue(PowerOff,"AT+CGNSSPWR=0",now);
  }
  void finish(bool confirmed){
    Serial.printf("GPS finished: fix=%s raw_NMEA=%s shutdown=%s\n",fix?"yes":"no",rawSeen?"received":"not received",confirmed&&cleanupOK?"confirmed":"UNCONFIRMED; power cycle before further tests");
    stage=Idle;
  }
  static bool nmeaChecksum(const char* s){
    if(*s!='$')return false;
    const char* star=strchr(s,'*');if(!star||strlen(star)!=3)return false;
    unsigned v=0;for(const char* p=s+1;p<star;p++)v^=(unsigned char)*p;
    unsigned ref=0;return sscanf(star+1,"%2x",&ref)==1&&v==ref;
  }
  void nmea(const char* s,uint32_t now){
    if(!nmeaChecksum(s)||strlen(s)<7)return;
    rawSeen=true;
    if(!strncmp(s+3,"GSV",3)){
      if((now-started)%10000u<1800u){Serial.print("GPS satellites in view (GSV): ");Serial.println(s);}
    }else if(!strncmp(s+3,"GGA",3)){
      char b[256];if(strlen(s)>=sizeof(b))return;strcpy(b,s);
      char* a[16]{};size_t n=0;char* p=b;
      while(n<16){a[n++]=p;char* c=strchr(p,',');if(!c)break;*c=0;p=c+1;}
      if(n<9||!a[6][0])return;
      int quality=atoi(a[6]);if(quality>0&&quality<=5)found(now);
      if(!lastGga||now-lastGga>=10000u){
        lastGga=now;Serial.printf("GPS GGA quality=%s satellites_used=%s HDOP=%s\n",a[6],a[7],a[8]);
      }
    }
  }
public:
  bool active()const{return stage!=Idle;}
  void start(uint32_t now){
    if(active())return;
    cancel=fix=rawSeen=routeChanged=rawRequested=routeKnown=false;cleanupOK=true;
    started=now;lastGga=0;
    Serial.println("GPS TEST ONLY: 300s receiver observation; no coordinates sent or logged");
    issue(Power,"AT+CGNSSPWR=1",now);
  }
  void line(const char* s,uint32_t now){
    if(*s=='$'){if(stage==Running||stage==Query)nmea(s,now);return;}
    if(stage==RouteRead&&!strncmp(s,"+CGNSSPORTSWITCH:",17)){
      int a=-1,b=-1;if(sscanf(s+17," %d,%d",&a,&b)==2&&a>=0&&a<=1&&b>=0&&b<=1){oldParsed=a;oldRaw=b;routeKnown=true;}
    }
    if(stage==Query&&!strncmp(s,"+CGNSSINFO:",11)){
      gpsparse::Fix f;bool valid=gpsparse::parse(s,f);
      if(valid)found(now);
      char b[256];if(strlen(s+11)<sizeof(b)){
        strcpy(b,s+11);char* a[20]{};size_t n=0;char* p=b;
        while(n<20){a[n++]=p;char* c=strchr(p,',');if(!c)break;*c=0;p=c+1;}
        if(n>=16)Serial.printf("GPS GNSSINFO fix=%s mode=%s SV counts=%s/%s/%s PDOP=%s HDOP=%s VDOP=%s\n",valid?"yes":"no",a[0],a[1],a[2],a[3],a[13],a[14],a[15]);
        else Serial.printf("GPS GNSSINFO fix=%s (short format; satellite counts unavailable)\n",valid?"yes":"no");
      }
    }
    bool ok=!strcmp(s,"OK"),failed=!strcmp(s,"ERROR")||!strncmp(s,"+CME ERROR",10);
    if(!ok&&!failed)return;
    switch(stage){
      case Power: if(ok){stage=Warmup;deadline=now+10000;}else{cleanupOK=false;cleanup(now);}break;
      case RouteRead:
        if(cancel){cleanup(now);break;}
        if(ok&&routeKnown){char cmd[48];snprintf(cmd,sizeof(cmd),"AT+CGNSSPORTSWITCH=%d,1",oldParsed);routeChanged=true;issue(RouteSet,cmd,now);}
        else {Serial.println("GPS raw route unavailable; using GNSSINFO polling");run(now);}break;
      case RouteSet:
        if(cancel){cleanup(now);break;}
        if(ok){rawRequested=true;issue(RawOn,"AT+CGNSSTST=1",now);}
        else {Serial.println("GPS raw routing rejected; using GNSSINFO polling");run(now);}break;
      case RawOn:
        if(cancel){cleanup(now);break;}
        if(!ok)Serial.println("GPS raw NMEA rejected; using GNSSINFO polling");
        run(now);break;
      case Query: stage=Running;nextQuery=now+10000;break;
      case RawOff: if(!ok)cleanupOK=false;cleanup(now);break;
      case RouteRestore: if(!ok)cleanupOK=false;cleanup(now);break;
      case PowerOff: finish(ok);break;
      default:break;
    }
  }
  void tick(uint32_t now,bool stopRequested){
    if(!active())return;
    if(stopRequested||now-started>=300000u)cancel=true;
    if(stage==Warmup){
      if(cancel){cleanup(now);return;}
      if(int32_t(now-deadline)>=0)issue(RouteRead,"AT+CGNSSPORTSWITCH?",now);
      return;
    }
    if(stage==Running){
      if(cancel){cleanup(now);return;}
      if(now-lastProgress>=10000u){
        lastProgress=now;
        Serial.printf("GPS elapsed=%lu s fix_seen=%s NMEA=%s\n",(unsigned long)((now-started)/1000),fix?"yes":"no",rawSeen?"yes":"no");
      }
      if(int32_t(now-nextQuery)>=0)issue(Query,"AT+CGNSSINFO",now);
      return;
    }
    if(int32_t(now-deadline)>=0){
      Serial.println("GPS command timeout; attempting cleanup");
      cleanupOK=false;cancel=true;
      if(stage==PowerOff)finish(false);else cleanup(now);
    }
  }
};
