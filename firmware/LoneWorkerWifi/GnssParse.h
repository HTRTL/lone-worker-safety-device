#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
namespace gpsparse {
struct Fix { double lat=0,lon=0; uint32_t utc=0; };
inline bool digits(const char* s,size_t n){for(size_t i=0;i<n;i++)if(!isdigit((unsigned char)s[i]))return false;return true;}
inline bool coordinate(const char* s,const char* hemi,int width,double& out){
  // SIMCom uses NMEA degrees/minutes, not decimal degrees.
  if(strlen(s)<size_t(width+2)||!digits(s,width+2))return false;
  if(s[width+2] && s[width+2]!='.')return false;
  for(const char* p=s+width+2;*p;p++)if(*p!='.'&&!isdigit((unsigned char)*p))return false;
  char* end;double x=strtod(s,&end);
  if(*end||!isfinite(x)||x<0||strlen(hemi)!=1)return false;
  int deg=int(x/100);double minutes=x-deg*100;
  int limit=width==2?90:180;
  if(minutes>=60||deg>limit||(deg==limit&&minutes>0))return false;
  char positive=width==2?'N':'E',negative=width==2?'S':'W';
  if(hemi[0]!=positive&&hemi[0]!=negative)return false;
  out=(deg+minutes/60)*(hemi[0]==negative?-1:1);return true;
}
inline bool leap(int y){return y%4==0&&(y%100!=0||y%400==0);}
inline bool utc(const char* date,const char* time,uint32_t& out){
  if(strlen(date)!=6||strlen(time)<6||!digits(date,6)||!digits(time,6))return false;
  if(time[6]&&time[6]!='.')return false;
  for(const char* p=time+6;*p;p++)if(*p!='.'&&!isdigit((unsigned char)*p))return false;
  auto two=[](const char* p){return (p[0]-'0')*10+p[1]-'0';};
  int y=2000+two(date+4),m=two(date+2),d=two(date),h=two(time),mi=two(time+2),s=two(time+4);
  int md[]={31,28+leap(y),31,30,31,30,31,31,30,31,30,31};
  if(m<1||m>12||d<1||d>md[m-1]||h>23||mi>59||s>59)return false;
  uint64_t days=0;for(int a=1970;a<y;a++)days+=365+leap(a);
  for(int a=0;a<m-1;a++)days+=md[a];days+=d-1;
  uint64_t epoch=days*86400+h*3600+mi*60+s;
  if(epoch>UINT32_MAX)return false;out=uint32_t(epoch);return true;
}
inline bool parse(const char* line,Fix& out){
  const char* colon=strchr(line,':');if(!colon)return false;
  bool gnss=!strncmp(line,"+CGNSSINFO:",11),gps=!strncmp(line,"+CGPSINFO:",10);
  if(!gnss&&!gps)return false;
  char buf[256];if(strlen(colon+1)>=sizeof(buf))return false;strcpy(buf,colon+1);
  char* field[20]{};size_t n=0;char* p=buf;
  while(n<20){while(*p==' ')p++;field[n++]=p;char* comma=strchr(p,',');if(!comma)break;*comma=0;p=comma+1;}
  // Standard A76xx format has 4 leading mode/satellite fields. Some firmware
  // returns the shorter CGPSINFO format; accept only its explicit hemisphere layout.
  size_t i=(gnss&&n>=16)?4:0;
  if(i&&strcmp(field[0],"2")&&strcmp(field[0],"3"))return false;
  if(n<i+6)return false;
  Fix f;if(!coordinate(field[i],field[i+1],2,f.lat)||!coordinate(field[i+2],field[i+3],3,f.lon)||!utc(field[i+4],field[i+5],f.utc))return false;
  out=f;return true;
}
}
