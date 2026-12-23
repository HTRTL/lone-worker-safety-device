#pragma once
#include <stdint.h>
namespace board {
constexpr int GREEN=7, AMBER=8, RED=9, PRIVACY=10;
constexpr int MIC_BCLK=11, MIC_WS=12, MIC_DATA=13;
constexpr int SDA_PIN=15, SCL_PIN=16, RGB=38;
constexpr int SD_CLK=5, SD_CMD=4, SD_DATA=6;
constexpr int MODEM_RX=17, MODEM_TX=18;
constexpr uint8_t HAPTIC=0x5A, GAUGE=0x36;
constexpr uint32_t VISIT_MS=120000, RECORD_MS=30000, RECORD_MAX_MS=120000;
constexpr char VERSION[]="0.4.4-gps-diagnostics";
}
