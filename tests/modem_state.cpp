#include <assert.h>
#include "LocationTest.h"
#include "TlsBench.h"
FakeSerial Serial,Serial1;
int main(){
 LocationTest loc;loc.begin(1000);
 assert(loc.active());
 loc.line("OK",1100);
 loc.line("+CLBS: 0,51.3,-0.4,550",1400);
 assert(Serial1.output.find("AT+CGNSSPWR=1")!=std::string::npos);
 loc.line("OK",1500);loc.tick(2500,false);
 loc.line("+CGNSSINFO: ,,,,,,,,",2600);loc.line("OK",2601);
 loc.tick(92000,false);loc.tick(93000,false);loc.line("OK",93001);
 assert(loc.pending());
 auto data=loc.data();
 assert(data.lbs.status==1&&data.lbs.accuracy==550&&data.gnss.status==2);
 loc.sent();assert(!loc.pending());
 loc.begin(1000,12345);assert(loc.data().remote&&loc.data().id==12345);loc.tick(67000,false);
 assert(!loc.active()&&!loc.cleanupOK()&&!loc.pending());
 TlsBench tls;Serial1.output.clear();tls.begin(0,false);
 tls.line("+CGATT: 1",100);tls.line("OK",101);tls.line("+CPSI: LTE,Online,234-20",102);tls.line("OK",102);tls.line("OK",102);
 assert(Serial1.output.find("AT+CCLK=\"")!=std::string::npos);
 tls.line("OK",103);
 char stamp[32],response[48];time_t wall=time(nullptr);struct tm utc{};gmtime_r(&wall,&utc);
 strftime(stamp,sizeof(stamp),"%y/%m/%d,%H:%M:%S+00",&utc);
 snprintf(response,sizeof(response),"+CCLK: \"%s\"",stamp);
 tls.line(response,104);tls.line("OK",105);
 tls.line("ERROR",106);assert(tls.waitingPrompt());
 tls.prompt(104);assert(Serial1.output.find(CA_CERT)!=std::string::npos);
 for(int n=0;n<8;n++)tls.line("OK",105+n);
 assert(Serial1.output.find("https://worker.example.test/health")!=std::string::npos);
 tls.line("OK",120);tls.line("+HTTPACTION: 0,200,26",121);
 tls.line("OK",122);assert(!tls.active()&&tls.cleanupOK());
 assert(Serial1.output.find("Authorization")==std::string::npos);
 assert(Serial1.output.find("ignorelocaltime\",3,0")!=std::string::npos);
 TlsBench badClock;Serial1.output.clear();badClock.begin(0,false);
 badClock.line("+CGATT: 1",100);badClock.line("OK",101);badClock.line("+CPSI: LTE,Online,234-20",102);badClock.line("OK",102);badClock.line("OK",102);badClock.line("OK",103);
 badClock.line("+CCLK: \"70/01/01,00:00:00+00\"",104);badClock.line("OK",105);
 assert(!badClock.active()&&Serial1.output.find("AT+CCERTDOWN")==std::string::npos);
 TlsBench noLte;Serial1.output.clear();noLte.begin(0,false);
 noLte.line("+CGATT: 1",100);noLte.line("OK",101);noLte.line("+CPSI: GSM,Online,234-20",102);noLte.line("OK",103);
 assert(!noLte.active()&&Serial1.output.find("AT+CCLK")==std::string::npos);
 puts("PASS: location timeout/sample, TLS certificate prompt, validated configuration sequence, no credential transfer");
}
