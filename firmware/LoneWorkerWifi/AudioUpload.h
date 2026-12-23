#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <NetworkClientSecure.h>
#include <HTTPClient.h>
#include <SD_MMC.h>
#include <time.h>
#include "DeviceSecrets.h"
#include "Recorder.h"
// TEST-only copy. Independent worker; never delays local recording or alert queue.
class AudioUpload {
  QueueHandle_t jobs=nullptr;
  bool upload(const AudioReport& j){
    if(WiFi.status()!=WL_CONNECTED||time(nullptr)<1700000000)return false;
    File f=SD_MMC.open(j.path,FILE_READ);
    if(!f||f.size()!=j.bytes+44||!j.count||j.count>24){if(f)f.close();return false;}
    NetworkClientSecure client;client.setCACert(CA_CERT);client.setHandshakeTimeout(5);
    HTTPClient http;http.setConnectTimeout(3500);http.setTimeout(8000);
    if(!http.begin(client,String(API_BASE)+"/api/v1/device/test-audio")){f.close();return false;}
    http.addHeader("Authorization",String("Bearer ")+DEVICE_TOKEN);
    http.addHeader("Content-Type","audio/wav");http.addHeader("X-Test-Audio","1");
    http.addHeader("X-Audio-Name",String(j.path+1));
    String ids;for(uint8_t i=0;i<j.count;i++){if(i)ids+=",";ids+=String(j.links[i]);}
    http.addHeader("X-Alert-Ids",ids);
    int code=http.sendRequest("POST",&f,f.size());http.end();f.close();
    Serial.printf("TEST audio copy session=%lu HTTP=%d; SD retained\n",(unsigned long)j.session,code);
    return code==202;
  }
  void run(){for(;;){AudioReport j{};if(xQueueReceive(jobs,&j,portMAX_DELAY)==pdTRUE){
    bool ok=false;for(int i=0;i<3&&!ok;i++){ok=upload(j);if(!ok)vTaskDelay(pdMS_TO_TICKS(5000));}
    if(!ok)Serial.println("TEST local audio copy unconfirmed; SD retained; U retries latest recording");
  }}}
  static void entry(void* p){static_cast<AudioUpload*>(p)->run();}
public:
  bool begin(){jobs=xQueueCreate(4,sizeof(AudioReport));return jobs&&xTaskCreate(entry,"test-audio-upload",12288,this,1,nullptr)==pdPASS;}
  bool submit(const AudioReport& r){return jobs&&xQueueSend(jobs,&r,0)==pdTRUE;}
};
