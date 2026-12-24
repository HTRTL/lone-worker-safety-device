#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <NetworkClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <time.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include "DeviceSecrets.h"
#include "Domain.h"
#include "Board.h"
#include "LocationTest.h"
enum class NetworkOp : uint8_t { Event, Status, Heartbeat, Config, ConfigAck, Location, LocationTest };
struct NetworkJob {
  NetworkOp op;domain::Event event{};uint32_t id=0,version=0,count=0;
  bool valid=false,privacy=false,recording=false;uint8_t storage=0;
  float battery=0,volts=0;
  LocationReport testLocation{};
  double lat=0,lon=0;uint32_t fixUtc=0,fixDelay=0;
};
struct NetworkResult {
  NetworkOp op;uint32_t id=0,version=0,visitSeconds=0;
  int code=0;bool ok=false,ack=false,resolved=false;
  uint32_t locId=0,locTtl=0,recordId=0,recordTtl=0,recordDuration=30;bool proto=false,upload=false;
};
class DeviceTransport {
  QueueHandle_t jobs=nullptr,results=nullptr;
  uint32_t lastReconnect=0;
  void run(){
    WiFi.mode(WIFI_STA);WiFi.setAutoReconnect(true);WiFi.begin(WIFI_SSID,WIFI_PASSWORD);
    configTime(0,0,"pool.ntp.org","time.google.com");
    for(;;){
      NetworkJob j;
      if(xQueueReceive(jobs,&j,pdMS_TO_TICKS(500))!=pdTRUE)continue;
      NetworkResult r{};r.op=j.op;r.id=j.op==NetworkOp::Event?j.event.id:j.id;
      if(WiFi.status()!=WL_CONNECTED){
        if(millis()-lastReconnect>=15000){lastReconnect=millis();WiFi.reconnect();}
        r.code=-100;
      }else if(time(nullptr)<1700000000){r.code=-101;} // fail closed until TLS clock is available
      else r=request(j);
      xQueueSend(results,&r,portMAX_DELAY);
    }
  }
  NetworkResult request(const NetworkJob& j){
    NetworkResult r{};r.op=j.op;r.id=j.op==NetworkOp::Event?j.event.id:j.id;
    String path="/api/v1/device/";bool post=true;JsonDocument payload;
    payload["test"]=true;
    switch(j.op){
      case NetworkOp::Event:
        path+="events";payload["id"]=j.event.id;payload["type"]=domain::name(j.event.kind);
        payload["visit"]=j.event.visit;payload["incident"]=j.event.incident;payload["privacy"]=j.event.privacy;payload["uptime_ms"]=j.event.uptime;break;
      case NetworkOp::Status:path+="events/"+String(j.id)+"/status";post=false;break;
      case NetworkOp::Heartbeat:
        path+="heartbeat";
        if(j.valid){payload["battery"]=j.battery;payload["volts"]=j.volts;}
        else{payload["battery"]=nullptr;payload["volts"]=nullptr;}
        payload["privacy"]=j.privacy;payload["firmware"]=board::VERSION;payload["transport"]="wifi";
        payload["storage"]=j.storage==2?"fault":j.storage==1?"ready":"unknown";
        payload["queue_count"]=j.count;payload["recording"]=j.recording;payload["applied_version"]=j.version;break;
      case NetworkOp::Location:path+="events/"+String(j.id)+"/location";payload["lat"]=j.lat;payload["lon"]=j.lon;payload["fix_utc"]=j.fixUtc;payload["delay_seconds"]=j.fixDelay;break;
      case NetworkOp::LocationTest:{
        path+="location-tests";payload["run_id"]=j.testLocation.id;if(j.testLocation.remote)payload["remote"]=true;
        auto addFix=[&](const char* key,const TestFix& f){
          JsonObject x=payload[key].to<JsonObject>();
          x["status"]=f.status==1?"fix":f.status==2?"timeout":f.status==3?"error":"unavailable";
          x["elapsed_ms"]=f.elapsed;
          if(f.status==1){x["lat"]=f.lat;x["lon"]=f.lon;}else{x["lat"]=nullptr;x["lon"]=nullptr;}
          if(f.accuracy>=0)x["accuracy_m"]=f.accuracy;else x["accuracy_m"]=nullptr;
          if(f.satellites>=0)x["satellites"]=f.satellites;else x["satellites"]=nullptr;
          if(f.hdop>=0)x["hdop"]=f.hdop;else x["hdop"]=nullptr;
        };
        addFix("gnss",j.testLocation.gnss);addFix("lbs",j.testLocation.lbs);break;
      }
      case NetworkOp::Config:path+="config";post=false;break;
      case NetworkOp::ConfigAck:path+="config-ack";payload["version"]=j.version;break;
    }
    NetworkClientSecure client;client.setCACert(CA_CERT);client.setHandshakeTimeout(5);
    HTTPClient http;http.setConnectTimeout(3500);http.setTimeout(3500);http.setReuse(false);
    if(!http.begin(client,String(API_BASE)+path)){r.code=-102;return r;}
    http.addHeader("Authorization",String("Bearer ")+DEVICE_TOKEN);http.addHeader("Content-Type","application/json");
    String body;serializeJson(payload,body);
    r.code=post?http.POST(body):http.GET();
    if(r.code==200||r.code==202){
      int len=http.getSize();
      if(len>=0&&len<=2048){
        JsonDocument response;
        if(!deserializeJson(response,http.getString())&&response["test"].is<bool>()&&response["test"].as<bool>()){
          if(j.op==NetworkOp::Event||j.op==NetworkOp::Status){
            r.ok=response["id"].is<uint32_t>()&&response["id"].as<uint32_t>()==r.id&&response["state"].as<String>()=="accepted"&&response["acknowledged"].is<bool>()&&response["incident_resolved"].is<bool>();
            r.ack=response["acknowledged"].as<bool>();r.resolved=response["incident_resolved"].as<bool>();
          }else if(j.op==NetworkOp::Location){r.ok=response["stored"].is<bool>()&&response["stored"].as<bool>()&&response["id"].as<uint32_t>()==r.id;
          }else if(j.op==NetworkOp::LocationTest){r.ok=response["stored"].as<bool>()&&response["run_id"].as<uint32_t>()==r.id;
          }else if(j.op==NetworkOp::Config){
            r.version=response["version"].as<uint32_t>();r.visitSeconds=response["visit_seconds"].as<uint32_t>();
            r.ok=r.version>0&&r.visitSeconds>=60&&r.visitSeconds<=10800&&response["record_seconds"].as<int>()==30&&(response["location_mode"].as<String>()=="event_gnss"||response["location_mode"].as<String>()=="disabled_bench")&&response["privacy_switch"].as<bool>();
            JsonObject p=response["prototype"].as<JsonObject>();
            if(r.ok&&!p.isNull()&&p["location_id"].is<uint32_t>()&&p["location_ttl"].is<uint32_t>()&&p["record_id"].is<uint32_t>()&&p["record_ttl"].is<uint32_t>()&&p["record_duration"].is<uint32_t>()&&p["upload"].is<bool>()){
              r.locId=p["location_id"];r.locTtl=p["location_ttl"];r.recordId=p["record_id"];r.recordTtl=p["record_ttl"];r.recordDuration=p["record_duration"];r.upload=p["upload"];
              r.proto=r.locTtl<=240&&r.recordTtl<=1800&&r.recordDuration>=15&&r.recordDuration<=120;
            }
          }else if(j.op==NetworkOp::ConfigAck){r.ok=response["applied"].as<bool>();}
          else {r.ok=response["config_version"].is<uint32_t>();r.version=response["config_version"].as<uint32_t>();}
        }
      }
    }
    http.end();return r;
  }
  static void entry(void* p){static_cast<DeviceTransport*>(p)->run();}
public:
  bool begin(){
    if(strlen(WIFI_SSID)==0||strlen(DEVICE_TOKEN)<32||strlen(CA_CERT)<100||strncmp(API_BASE,"https://",8)!=0)return false;
    jobs=xQueueCreate(1,sizeof(NetworkJob));results=xQueueCreate(1,sizeof(NetworkResult));
    return jobs&&results&&xTaskCreate(entry,"network",12288,this,1,nullptr)==pdPASS;
  }
  bool submit(const NetworkJob& j){return jobs&&xQueueSend(jobs,&j,0)==pdTRUE;}
  bool poll(NetworkResult& r){return results&&xQueueReceive(results,&r,0)==pdTRUE;}
};
