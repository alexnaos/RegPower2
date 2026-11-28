#pragma once
// ============================================================================
// csi_sensor — минимальный CSI-сенсор для WifiMonitor (UDP JSON на сервер)
//
// КАНОНИЧЕСКАЯ копия модуля. Отсюда копируется в проекты:
//   - RegPowerMqtt: include/csi_sensor.h + src/csi_sensor.cpp
//   - zvuk(refaktor): src/csi_sensor.h + src/csi_sensor.cpp
//   - будущие ESP32-устройства (см. ../csi_node/ — автономный шаблон)
// При правках — синхронизировать все копии.
//
// Поддержка: только ESP32-семейство (esp32, s2, s3, c3...) с Arduino-фреймворком.
// ESP8266 (ESP-01 и т.п.) CSI НЕ поддерживает — API esp_wifi_set_csi отсутствует.
//
// Использование (в любой ESP32-прошивке с Wi-Fi):
//   #if ENABLE_CSI
//   #include "csi_sensor.h"
//   #endif
//   ...
//   void setup() {
//       ... // ваш обычный код, включая WiFi.begin(...) и ожидание WL_CONNECTED
//   #if ENABLE_CSI
//       csiSensorBegin({"regpower-20", "192.168.1.23", 5555, 50});
//   #endif
//   }
//   void loop() {
//   #if ENABLE_CSI
//       csiSensorTick();   // дешёвый вызов: повторяет попытку включения CSI
//   #endif                 // после переподключения Wi-Fi
//   }
//
// Принцип работы: esp_wifi_set_csi() отдаёт CSI каждого принятого Wi-Fi-кадра
// (бикены роутера ~10 Гц + любой трафик). Callback только копирует сырой LLTF
// буфер (128 байт) под mux; отдельная задача (Core 1) с троттлингом по maxHz
// строит JSON {"node","rssi","amp":[52 амплитуды]} и шлёт UDP на сервер
// WifiMonitor. Формат совпадает с server/app/ingest.py.
// ============================================================================
#include <Arduino.h>

struct CsiSensorConfig {
    const char *node;      // имя узла для сервера, напр. "regpower-20"
    const char *serverIp;  // IP сервера WifiMonitor, напр. "192.168.1.23"
    uint16_t serverPort;   // UDP-порт CSI, напр. 5555
    uint8_t maxHz;         // макс. частота отправки кадров (рекомендуется 25..50)
};

// Включить CSI. Вызывать ПОСЛЕ подключения Wi-Fi (WL_CONNECTED).
// Повторный вызов безопасен. Если Wi-Fi ещё не подключён — вернёт false,
// повторите через csiSensorTick().
bool csiSensorBegin(const CsiSensorConfig &cfg);

// Вызывать из loop(). Дёшево. При необходимости (реконнект Wi-Fi) повторяет
// включение CSI.
void csiSensorTick();

// Диагностика
bool csiSensorActive();
uint32_t csiSensorFramesSent();

// --- Состояние сенсора (однозначное, для веб-панели / MQTT / лога) ---
// Нужно, чтобы интерфейс отличал «CSI выключен», «нет Wi-Fi», «ошибка
// включения» и «включён, но кадров ещё нет» — а не показывать в этих
// случаях одно и то же «—».
enum CsiSensorState {
    CSI_STATE_OFF = 0,    // begin() ещё не вызывался или CSI отключён в прошивке
    CSI_STATE_WIFI_DOWN,  // ждём подключения Wi-Fi (WL_CONNECTED)
    CSI_STATE_ERROR,      // esp_wifi_set_csi* вернул ошибку (см. csiSensorLastError)
    CSI_STATE_ACTIVE      // CSI включён, кадры принимаются и отправляются
};

CsiSensorState csiSensorState();
const char *csiSensorStateName();  // "off" / "wifi-down" / "error" / "active"
int csiSensorLastError();          // esp_err_t последней неудачной попытки, 0 = нет ошибки

// Сколько CSI-кадров принято с эфира (растёт независимо от отправки на сервер).
// Позволяет отличить «сенсор включён, но в эфире тишина» от «сенсор включён и работает».
uint32_t csiSensorFramesReceived();
