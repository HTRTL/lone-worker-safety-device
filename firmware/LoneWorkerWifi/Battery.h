#pragma once
#include <Arduino.h>
#include <Wire.h>
#include "Board.h"
class Battery {
  bool read(uint8_t reg,uint16_t& o){
    Wire.beginTransmission(board::GAUGE);Wire.write(reg);
    if(Wire.endTransmission(false)!=0 || Wire.requestFrom(board::GAUGE,uint8_t(2))!=2)return false;
    o=uint16_t(Wire.read())<<8;o|=uint8_t(Wire.read());return true;
  }
  void color(uint8_t r,uint8_t g,uint8_t b) {
    uint32_t next=(uint32_t(r)<<16)|(uint32_t(g)<<8)|b;
    if(next!=last){rgbLedWrite(board::RGB,g,r,b);last=next;}
  }
  uint32_t last=0xffffffff;
  uint8_t lastHealth=255;
public:
  bool valid=false;float volts=0,rawPercent=0,percent=0,rate=0;
  void sample(bool verbose=false){
    uint16_t v,s,r;
    valid=read(2,v)&&read(4,s)&&read(0x16,r);
    if(valid){volts=v*0.000078125f;rawPercent=s/256.0f;percent=constrain(rawPercent,0.0f,100.0f);rate=int16_t(r)*0.208f;valid=volts>=2.5f&&volts<=4.5f;}
    uint8_t health=!valid?2:volts>4.22f?1:0;
    // Keep sampling for LEDs and telemetry; only log on request or a health transition.
    if(verbose||(health!=lastHealth&&(health!=0||lastHealth!=255))){
      if(valid)Serial.printf("BAT V=%.3f SOC=%.1f%% raw=%.2f%% rate=%.2f%%/h charging=unknown%s\n",volts,percent,rawPercent,rate,health==1?" ELEVATED_VOLTAGE":"");
      else Serial.println("FAULT battery gauge invalid");
    }
    lastHealth=health;
  }
  void led(uint32_t now,bool recording,bool preview,bool fault){
    if(!valid||volts>4.22f){color(10,0,10);return;}
    if(fault){color((now%2000)<200?15:0,0,(now%2000)<200?15:0);return;}
    if(recording){color(0,0,(now%2000)<150?8:0);return;}
    if(percent<10){color((now%5000)<200?15:0,0,0);return;}
    if(percent<20){color((now%10000)<200?12:0,(now%10000)<200?5:0,0);return;}
    if(preview){if(percent>=50)color(0,15,0);else color(12,5,0);return;}
    color(0,0,0);
  }
};
