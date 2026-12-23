#pragma once
#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_DRV2605.h>
#include "Board.h"
enum class Cue : uint8_t { In, Out, Concern, SOS, Accepted, Ack, Fail, Privacy, Fault, Overdue };
class Feedback {
  Adafruit_DRV2605 drv;
  bool ready=false, busy=false;
  uint32_t started=0, polled=0;
  Cue queue[12]{}, active=Cue::In;
  uint8_t count=0;
  static uint8_t priority(Cue c) {
    if(c==Cue::SOS)return 4;
    if(c==Cue::Concern || c==Cue::Ack || c==Cue::Fail || c==Cue::Fault)return 3;
    return 1;
  }
  int readGO() {
    Wire.beginTransmission(board::HAPTIC);Wire.write(0x0C);
    if(Wire.endTransmission(false)!=0 || Wire.requestFrom(board::HAPTIC,uint8_t(1))!=1)return -1;
    return Wire.read();
  }
  void reg(uint8_t r,uint8_t v){Wire.beginTransmission(board::HAPTIC);Wire.write(r);Wire.write(v);Wire.endTransmission();}
  void play(Cue c) {
    // Preserve the patterns Ben tested. Each zero terminates the sequence.
    constexpr uint8_t p=0x80|25, s=14, l=15;
    uint8_t wave[8]{};
    switch(c) {
      case Cue::In:wave[0]=s;break;
      case Cue::Out:wave[0]=s;wave[1]=p;wave[2]=s;break;
      case Cue::Concern:wave[0]=s;wave[1]=p;wave[2]=s;wave[3]=p;wave[4]=s;break;
      case Cue::SOS:wave[0]=l;wave[1]=p;wave[2]=l;break;
      case Cue::Accepted:wave[0]=l;wave[1]=p;wave[2]=s;break;
      case Cue::Ack:wave[0]=s;wave[1]=p;wave[2]=l;wave[3]=p;wave[4]=s;break;
      case Cue::Fail:wave[0]=16;break;
      case Cue::Privacy:wave[0]=l;break;
      case Cue::Fault:wave[0]=l;wave[1]=p;wave[2]=s;wave[3]=p;wave[4]=l;break;
      case Cue::Overdue:wave[0]=s;wave[1]=0x80|50;wave[2]=l;break;
    }
    for(uint8_t i=0;i<8;i++)drv.setWaveform(i,wave[i]);
    drv.go();active=c;busy=true;started=millis();polled=started;
  }
public:
  bool begin() {
    ready=drv.begin();
    if(ready){drv.useERM();drv.selectLibrary(3);reg(0x16,118);reg(0x17,116);drv.setMode(DRV2605_MODE_INTTRIG);}
    return ready;
  }
  void push(Cue c) {
    if(!ready){Serial.println("FAULT haptic unavailable");return;}
    if(busy && priority(c)>priority(active)){drv.stop();busy=false;}
    if(count==12) {
      if(priority(c)<=priority(queue[count-1])){Serial.println("FAULT haptic queue full");return;}
      --count;
    }
    uint8_t i=count++;
    while(i && priority(c)>priority(queue[i-1])){queue[i]=queue[i-1];--i;}
    queue[i]=c;
  }
  void tick(uint32_t now) {
    if(!ready)return;
    if(busy && now-polled>=25) {
      polled=now;int go=readGO();
      if(go<0 || now-started>5000){drv.stop();busy=false;Serial.println("FAULT haptic timeout/bus");}
      else if(go==0)busy=false;
    }
    if(!busy && count) {
      Cue c=queue[0];for(uint8_t i=1;i<count;i++)queue[i-1]=queue[i];--count;play(c);
    }
  }
};
