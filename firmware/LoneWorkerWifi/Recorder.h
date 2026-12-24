#pragma once
#include <Arduino.h>
#include <ESP_I2S.h>
#include <SD_MMC.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include "Board.h"
enum class AudioState : uint8_t { Ready, Started, Extended, Finished, Error, Stopped };
struct AudioReport { AudioState state; uint32_t event, session, bytes; char path[56]; uint32_t links[24]; uint8_t count; };
class Recorder {
  struct Command {uint32_t event;bool stop;uint32_t duration;};
  QueueHandle_t commands=nullptr,reports=nullptr;
  I2SClass mic;
  File file;
  uint32_t start=0,deadline=0,session=0,bytes=0;
  bool mounted=false,recording=false;
  char partial[56]{},finalPath[56]{};
  uint32_t links[24]{};uint8_t linkCount=0;
  int32_t frames[512]{};
  int16_t pcm[256]{};
  void report(AudioState s,uint32_t e=0) {
    AudioReport r{};r.state=s;r.event=e;r.session=session;r.bytes=bytes;
    if(s==AudioState::Finished||s==AudioState::Stopped){strlcpy(r.path,finalPath,sizeof(r.path));r.count=linkCount;memcpy(r.links,links,sizeof(links));}
    // A lost diagnostic is visible; never block the recorder indefinitely.
    if(xQueueSend(reports,&r,0)!=pdTRUE)Serial.println("FAULT audio report queue full");
  }
  static void put16(uint8_t* p,uint16_t v){p[0]=v;p[1]=v>>8;}
  static void put32(uint8_t* p,uint32_t v){for(int i=0;i<4;i++)p[i]=v>>(8*i);}
  bool header(uint32_t n) {
    uint8_t h[44]{};
    memcpy(h,"RIFF",4);put32(h+4,n+36);memcpy(h+8,"WAVEfmt ",8);
    put32(h+16,16);put16(h+20,1);put16(h+22,1);put32(h+24,16000);
    put32(h+28,32000);put16(h+32,2);put16(h+34,16);
    memcpy(h+36,"data",4);put32(h+40,n);
    return file.seek(0)&&file.write(h,sizeof(h))==sizeof(h);
  }
  void finish(bool error,bool stopped=false) {
    if(!recording)return;
    bool ok=header(bytes);
    file.flush();file.close();mic.end();recording=false;
    if(!error && ok && bytes && !SD_MMC.exists(finalPath) && SD_MMC.rename(partial,finalPath))
      report(stopped?AudioState::Stopped:AudioState::Finished);
    else report(AudioState::Error); // preserve partial, never clear or overwrite it
  }
  void trigger(uint32_t event,uint32_t duration) {
    if(recording){
      if(linkCount<24)links[linkCount++]=event;
      uint32_t elapsed=millis()-start;
      uint32_t remaining=elapsed<board::RECORD_MAX_MS?board::RECORD_MAX_MS-elapsed:0;
      deadline=millis()+min(duration,remaining);
      report(AudioState::Extended,event);return;
    }
    bytes=0;session=event;linkCount=1;links[0]=event;
    if(!mounted || SD_MMC.totalBytes()-SD_MMC.usedBytes()<8ULL*1024*1024){report(AudioState::Error,event);return;}
    uint32_t suffix=esp_random();
    snprintf(partial,sizeof(partial),"/LW_%lu_%08lx.part",(unsigned long)event,(unsigned long)suffix);
    snprintf(finalPath,sizeof(finalPath),"/LW_%lu_%08lx.wav",(unsigned long)event,(unsigned long)suffix);
    if(SD_MMC.exists(partial)||SD_MMC.exists(finalPath)){report(AudioState::Error,event);return;}
    mic.setPins(board::MIC_BCLK,board::MIC_WS,-1,board::MIC_DATA);
    if(!mic.begin(I2S_MODE_STD,16000,I2S_DATA_BIT_WIDTH_32BIT,I2S_SLOT_MODE_STEREO)){
      report(AudioState::Error,event);return;
    }
    mic.setTimeout(100);
    file=SD_MMC.open(partial,FILE_WRITE);
    if(!file || !header(0)){if(file)file.close();mic.end();report(AudioState::Error,event);return;}
    recording=true;start=millis();deadline=start+duration;report(AudioState::Started,event);
  }
  void run() {
    mounted=SD_MMC.setPins(board::SD_CLK,board::SD_CMD,board::SD_DATA)&&SD_MMC.begin("/sdcard",true,false);
    if(mounted)report(AudioState::Ready);else report(AudioState::Error);
    for(;;){
      Command c{};
      if(xQueueReceive(commands,&c,recording?0:pdMS_TO_TICKS(100))==pdTRUE){
        if(c.stop)finish(false,true);else trigger(c.event,c.duration);
      }
      if(!recording)continue;
      if(int32_t(millis()-deadline)>=0){finish(false);continue;}
      size_t n=mic.readBytes(reinterpret_cast<char*>(frames),sizeof(frames));
      if(n==0 || n%8!=0){finish(true);continue;}
      size_t samples=n/8;
      for(size_t i=0;i<samples;i++)pcm[i]=int16_t(frames[i*2]>>16);
      size_t want=samples*2, written=file.write(reinterpret_cast<uint8_t*>(pcm),want);
      bytes+=written;
      if(written!=want){finish(true);continue;}
      taskYIELD();
    }
  }
  static void entry(void* p){static_cast<Recorder*>(p)->run();}
public:
  bool begin(){
    commands=xQueueCreate(8,sizeof(Command));reports=xQueueCreate(16,sizeof(AudioReport));
    if(!commands||!reports)return false;
    return xTaskCreate(entry,"audio",8192,this,1,nullptr)==pdPASS;
  }
  bool request(uint32_t id,uint32_t duration=board::RECORD_MS){Command c{id,false,min(duration,board::RECORD_MAX_MS)};return commands&&xQueueSend(commands,&c,0)==pdTRUE;}
  bool stop(){Command c{0,true,0};return commands&&xQueueSend(commands,&c,0)==pdTRUE;}
  bool poll(AudioReport& r){return reports&&xQueueReceive(reports,&r,0)==pdTRUE;}
};
