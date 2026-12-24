#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <NetworkClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <time.h>
#include <sdkconfig.h>
#include "Board.h"
#include "DeviceSecrets.h"

#if CONFIG_LWIP_PPP_SUPPORT && __has_include(<PPP.h>)
#include <PPP.h>
#if defined(ARDUINO_HAS_ESP_MODEM) && !ARDUINO_HAS_ESP_MODEM
#define LW_PPP_BENCH_AVAILABLE 0
#else
#define LW_PPP_BENCH_AVAILABLE 1
#endif
#else
#define LW_PPP_BENCH_AVAILABLE 0
#endif

// Exclusive boot-time transport test. No normal tasks, events, evidence or heartbeats.
namespace pppbench {
inline bool available(){
#if LW_PPP_BENCH_AVAILABLE
  return true;
#else
  return false;
#endif
}
#if LW_PPP_BENCH_AVAILABLE
inline bool onlyCellular(){return WiFi.getMode()==WIFI_OFF&&PPP.connected()&&PPP.hasIP();}
inline bool get(const char* path,bool auth){
  if(!onlyCellular()||time(nullptr)<1700000000)return false;
  NetworkClientSecure client;
  client.setCACert(CA_CERT);client.setHandshakeTimeout(12);
  HTTPClient http;
  http.setConnectTimeout(15000);http.setTimeout(15000);http.setReuse(false);
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
  if(!http.begin(client,String(API_BASE)+path))return false;
  if(auth)http.addHeader("Authorization",String("Bearer ")+DEVICE_TOKEN);
  int code=http.GET();
  Serial.printf("PPP %s HTTP=%d\n",auth?"read-only config":"public health",code);
  bool ok=false;
  const int n=http.getSize();
  if(code==200&&onlyCellular()&&n>=0&&n<=2048){
    JsonDocument j;
    if(!deserializeJson(j,http.getString())&&j["test"].is<bool>()&&j["test"].as<bool>()){
      ok=auth?j["version"].is<uint32_t>()&&j["version"].as<uint32_t>()>0:j["ok"].is<bool>()&&j["ok"].as<bool>();
    }
  }
  http.end();
  return ok;
}
inline void cleanup(){
  bool restored=PPP.mode(ESP_MODEM_MODE_COMMAND)&&PPP.sync();
  PPP.end();
  Serial.println(restored?"PPP command mode restored":"PPP modem state unconfirmed; full power cycle required");
}
#endif
inline void run(bool mixed){
  Serial.println("\nPPP BENCH ONLY: alert buttons, recordings and automatic location tests unavailable");
  Serial.println("PPP does not send events, location, audio or heartbeats");
#if LW_PPP_BENCH_AVAILABLE
  if(strncmp(API_BASE,"https://",8)||strlen(CA_CERT)<100||strlen(DEVICE_TOKEN)<32){
    Serial.println("PPP HTTPS configuration missing");return;
  }
  WiFi.setAutoReconnect(false);
  WiFi.mode(WIFI_OFF);
  if(WiFi.getMode()!=WIFI_OFF){Serial.println("PPP abort: Wi-Fi not disabled");return;}
  Network.begin();
  // Board's established modem path: UART1, ESP32 TX18/RX17, no RTS/CTS.
  PPP.setApn("mob.asm.net");
  PPP.setPins(board::MODEM_TX,board::MODEM_RX,-1,-1,ESP_MODEM_FLOW_CONTROL_NONE);
  // Arduino ESP-Modem has no A7670 profile in the documented API; try SIM7600-compatible AT driver.
  Serial.printf("PPP driver=SIM7600-compatible UART1 115200 mode=%s Wi-Fi=OFF\n",mixed?"CMUX":"DATA");
  if(!PPP.begin(PPP_MODEM_SIM7600,1,115200)){
    Serial.println("PPP driver begin failed; full power cycle if modem is unresponsive");return;
  }
  const uint32_t waitStart=millis();
  while(!PPP.attached()&&millis()-waitStart<60000u){delay(1000);}
  if(!PPP.attached()){Serial.println("PPP packet attachment failed");cleanup();return;}
  const String radio=PPP.cmd("AT+CPSI?",10000);
  if(radio.indexOf("LTE,Online,")<0){
    Serial.println("PPP LTE radio not confirmed; no network requests");cleanup();return;
  }
  Serial.println("PPP LTE radio online");
  if(!PPP.mode(mixed?ESP_MODEM_MODE_CMUX:ESP_MODEM_MODE_DATA)){
    Serial.println("PPP data mode failed");cleanup();return;
  }
  uint32_t started=millis();
  while(!onlyCellular()&&millis()-started<60000u)delay(250);
  if(!onlyCellular()){Serial.println("PPP IP negotiation failed");cleanup();return;}
  Serial.println("PPP assigned IP; Wi-Fi disabled");
  configTime(0,0,"pool.ntp.org","time.google.com");
  started=millis();
  while(onlyCellular()&&time(nullptr)<1700000000&&millis()-started<45000u)delay(250);
  if(!onlyCellular()||time(nullptr)<1700000000){
    Serial.println("PPP clock or connection not ready; no HTTPS requests");cleanup();return;
  }
  Serial.println("PPP UTC ready; using ESP32 certificate and hostname validation");
  const bool health=get("/health",false);
  Serial.println(health?"PPP verified HTTPS health reached":"PPP HTTPS health not confirmed");
  if(health){
    const bool config=get("/api/v1/device/config",true);
    Serial.println(config?"PPP authenticated read-only API verified":"PPP authenticated API not verified");
  }
  if(mixed&&onlyCellular()){
    // A short, non-location AT command probes the command channel without printing cell metadata.
    String reply=PPP.cmd("AT+CGNSSPWR?",10000);
    bool at=reply.indexOf("+CGNSSPWR:")>=0;
    Serial.println(at?"PPP concurrent GNSS command channel responded":"PPP concurrent GNSS command response not confirmed");
    if(at)Serial.println(get("/health",false)?"PPP HTTPS still working after AT command":"PPP HTTPS failed after AT command");
  }
  cleanup();
#else
  (void)mixed;Serial.println("PPP library unavailable in this installed framework");
#endif
  Serial.println("PPP bench complete; power cycle to return to normal Wi-Fi firmware");
}
}
