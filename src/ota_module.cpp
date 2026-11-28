#include "ota_module.h"
#include <ArduinoOTA.h>
#include <ESPmDNS.h>
#include "esp_task_wdt.h"

void ota_init() {
  // Настройка имени устройства в сети: mDNS + DHCP-hostname (config.h).
  // Для C3 это "dimmer2" -> http://dimmer2.local/
  ArduinoOTA.setHostname(DEVICE_HOSTNAME);

  // Можно установить пароль на прошивку (раскомментируйте, если нужно)
  // ArduinoOTA.setPassword("admin");

  ArduinoOTA.onStart([]() {
    String type;
    if (ArduinoOTA.getCommand() == U_FLASH) {
      type = "sketch";
    } else { // U_SPIFFS
      type = "filesystem";
    }
    Serial.println("Start updating " + type);
  });

  ArduinoOTA.onEnd([]() {
    Serial.println("\nEnd");
  });

  ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
    esp_task_wdt_reset(); // Сброс watchdog во время передачи прошивки
    // Печатаем только каждые 10 %: при 1.2 МБ и выводе на каждый чанк
    // Serial (USB CDC без монитора) блокирует loop по 10 мс, OTA-передача
    // встаёт и отваливается с «Receive Failed» (проверено 28.11.2026).
    static unsigned int lastPct = 255;
    unsigned int pct = (total > 0) ? (unsigned int)((uint64_t)progress * 100 / total) : 0;
    if (pct / 10 != lastPct / 10) {
      lastPct = pct;
      Serial.printf("[OTA] %u%%\n", pct);
    }
  });

  ArduinoOTA.onError([](ota_error_t error) {
    Serial.printf("Error[%u]: ", error);
    if (error == OTA_AUTH_ERROR) Serial.println("Auth Failed");
    else if (error == OTA_BEGIN_ERROR) Serial.println("Begin Failed");
    else if (error == OTA_CONNECT_ERROR) Serial.println("Connect Failed");
    else if (error == OTA_RECEIVE_ERROR) Serial.println("Receive Failed");
    else if (error == OTA_END_ERROR) Serial.println("End Failed");
  });

  ArduinoOTA.begin();
  Serial.printf("OTA Ready (host: %s.local)\n", DEVICE_HOSTNAME);

  // ArduinoOTA.begin() уже поднял mDNS с этим именем; добавляем HTTP-сервис,
  // чтобы работало http://<hostname>.local/
  if (MDNS.begin(DEVICE_HOSTNAME)) {
    MDNS.addService("http", "tcp", 80);
    Serial.printf("[MDNS] http://%s.local/\n", DEVICE_HOSTNAME);
  } else {
    Serial.println(F("[MDNS] start failed (имя занято или нет Wi-Fi?)"));
  }
}

void ota_tick() {
  ArduinoOTA.handle();
}
