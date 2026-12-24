#pragma once
#include <Arduino.h>
#include "DeviceSecrets.h"
// Modem TLS capability experiment, never sends a bearer token, evidence or location.
class TlsBench {
  enum Stage { Idle, Attach, Clock, DeleteCert, CertPrompt, CertData,
    Version, Auth, Cacert, CheckTime, Sni, Init, Context, Url, Action, Term };
  Stage stage=Idle;uint32_t deadline=0;
  bool attached=false,service=false,negative=false,clean=true,cancel=false;
  int status=0;
  void issue(Stage next,const char* command,uint32_t now,uint32_t timeout=30000){
    stage=next;deadline=now+timeout;
    Serial.print("TLS > ");Serial.println(command);
    Serial1.print(command);Serial1.print("\r");
  }
  void finish(bool confirmed){
    stage=Idle;clean=confirmed;
    Serial.printf("TLS diagnostic HTTP result=%d cleanup=%s\n",status,confirmed?"confirmed":"UNCONFIRMED; power cycle");
    if(negative)Serial.println(status>=100&&status<=599?"TLS NEGATIVE: unexpectedly reached HTTP; do not enable credential transport":"TLS NEGATIVE: no HTTP response; reason not proven");
    else Serial.println(status==200?"TLS POSITIVE: reached health endpoint; hostname validation not independently established":"TLS POSITIVE: health endpoint not confirmed");
    Serial.println("TLS TEST ONLY: no token sent; cellular alert transport still disabled");
  }
  void close(uint32_t now){if(service)issue(Term,"AT+HTTPTERM",now);else finish(true);}
public:
  bool active()const{return stage!=Idle;}
  bool cleanupOK()const{return clean;}
  bool waitingPrompt()const{return stage==CertPrompt;}
  void begin(uint32_t now,bool invalid){
    if(active())return;
    if(strncmp(API_BASE,"https://",8)||strchr(API_BASE,'"')||strchr(API_BASE,'\r')||strchr(API_BASE,'\n')||strlen(API_BASE)>120||
       strlen(CA_CERT)<100||strlen(CA_CERT)>10240){
      Serial.println("TLS requires HTTPS API_BASE and a PEM trust anchor");return;
    }
    attached=service=cancel=false;negative=invalid;clean=true;status=0;
    Serial.println("TLS BENCH only: modem TLS with configured root, TLS 1.2, time validation and SNI; no application secrets");
    issue(Attach,"AT+CGATT?",now);
  }
  void prompt(uint32_t now){
    if(stage!=CertPrompt)return;
    stage=CertData;deadline=now+120000;
    // Exact advertised length, no trailing Ctrl-Z or command terminator.
    Serial1.write((const uint8_t*)CA_CERT,strlen(CA_CERT));
    Serial.println("TLS public CA transmitted");
  }
  void line(const char* s,uint32_t now){
    if(!active())return;
    while(*s==' ')++s;
    if(stage==Attach&&!strcmp(s,"+CGATT: 1"))attached=true;
    if(stage==Clock&&!strncmp(s,"+CCLK:",6)){Serial.print("TLS modem ");Serial.println(s);}
    if(stage==Action){
      int method=-1,code=0,bytes=0;
      if(sscanf(s,"+HTTPACTION: %d,%d,%d",&method,&code,&bytes)==3&&method==0){
        status=code;Serial.printf("TLS HTTPACTION code=%d bytes=%d\n",code,bytes);
        close(now);return;
      }
      if(!strcmp(s,"OK"))return;
    }
    bool ok=!strcmp(s,"OK");
    bool failed=!strcmp(s,"ERROR")||!strncmp(s,"+CME ERROR",10)||!strncmp(s,"+CMS ERROR",10);
    if(!ok&&!failed)return;
    if(stage==Term){finish(ok);return;}
    if(stage==Init&&ok)service=true;
    if(cancel){close(now);return;}
    if(failed&&stage!=DeleteCert){Serial.println("TLS modem rejected command; no credentials sent");close(now);return;}
    switch(stage){
      case Attach:if(attached)issue(Clock,"AT+CCLK?",now);else close(now);break;
      case Clock:issue(DeleteCert,"AT+CCERTDELE=\"lw-bench-ca.pem\"",now);break;
      case DeleteCert:{char cmd[90];snprintf(cmd,sizeof(cmd),"AT+CCERTDOWN=\"lw-bench-ca.pem\",%u",unsigned(strlen(CA_CERT)));issue(CertPrompt,cmd,now,120000);break;}
      case CertPrompt:Serial.println("TLS certificate prompt missing; fail closed");finish(false);break;
      case CertData:issue(Version,"AT+CSSLCFG=\"sslversion\",3,3",now);break;
      case Version:issue(Auth,"AT+CSSLCFG=\"authmode\",3,1",now);break;
      case Auth:issue(Cacert,"AT+CSSLCFG=\"cacert\",3,\"lw-bench-ca.pem\"",now);break;
      case Cacert:issue(CheckTime,"AT+CSSLCFG=\"ignorelocaltime\",3,0",now);break;
      case CheckTime:issue(Sni,"AT+CSSLCFG=\"enableSNI\",3,1",now);break;
      case Sni:issue(Init,"AT+HTTPINIT",now,120000);break;
      case Init:issue(Context,"AT+HTTPPARA=\"SSLCFG\",3",now);break;
      case Context:{char cmd[200];snprintf(cmd,sizeof(cmd),"AT+HTTPPARA=\"URL\",\"%s%s\"",negative?"https://expired.x1.test-certs.letsencrypt.org":API_BASE,negative?"/":"/health");issue(Url,cmd,now);break;}
      case Url:issue(Action,"AT+HTTPACTION=0",now,120000);break;
      default:break;
    }
  }
  void tick(uint32_t now,bool stopRequested){
    if(!active())return;
    if(stopRequested)cancel=true;
    if(int32_t(now-deadline)>=0){
      // A command may still be active, so don't send cleanup/other AT commands.
      Serial.println("TLS command timeout; modem ownership quarantined");
      finish(false);
    }
  }
};
