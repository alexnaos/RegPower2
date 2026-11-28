// Увеличиваем размер буфера PubSubClient. 
// Строка ОБЯЗАТЕЛЬНО должна быть выше инклуда библиотеки!
#define MQTT_MAX_PACKET_SIZE 1024 
#include "mqtt_module.h"
#include "esp_task_wdt.h"

// Топики MQTT Автообнаружения (Конфигурационные). Префиксы — из config.h
// (у C3-платы свои: homeassistant/light/dimmer2/config и т.д.).
const char *disc_light_topic = "homeassistant/light/" HA_DISC_ID "/config";
const char *disc_temp_topic  = "homeassistant/sensor/" HA_DISC_ID "_temp/config";
const char *disc_temp_ext_topic = "homeassistant/sensor/" HA_DISC_ID "_temp_ext/config";
const char *disc_min_topic   = "homeassistant/number/" HA_DISC_ID "_min/config";
const char *disc_max_topic   = "homeassistant/number/" HA_DISC_ID "_max/config";
const char *disc_chip_topic  = "homeassistant/sensor/" HA_DISC_ID "_chip/config";
const char *disc_reboot_topic = "homeassistant/button/" HA_DISC_ID "_reboot/config";
const char *disc_zc_topic    = "homeassistant/binary_sensor/" HA_DISC_ID "_zc/config";
const char *chip_state_topic = MQTT_PREFIX "/chip_model";

// Топик статуса нуля сети (zero-cross): ok / lost
const char *zc_state_topic = MQTT_PREFIX "/zc";


// Топики состояний и команд (Рабочие)
const char *state_topic       = MQTT_PREFIX "/state";
const char *command_topic     = MQTT_PREFIX "/set";
const char *br_state_topic    = MQTT_PREFIX "/br_state";
const char *br_command_topic   = MQTT_PREFIX "/br_set";
const char *temp_state_topic  = MQTT_PREFIX "/temperature";
const char *min_state_topic   = MQTT_PREFIX "/min_state";
const char *min_command_topic = MQTT_PREFIX "/min_set";
const char *max_state_topic   = MQTT_PREFIX "/max_state";
const char *max_command_topic = MQTT_PREFIX "/max_set";
const char *reboot_command_topic = MQTT_PREFIX "/reboot";

// Для логирования
#include "log_module.h"

// Диагностика Wi-Fi: что вообще видно в эфире. Нужна, чтобы отличить
// «роутер не в диапазоне/нет антенны» от «неверный SSID/пароль/BSSID».
static void wifiDiagnosticScan() {
  Serial.println(F("[WIFI] сканирую эфир (проверка антенны и диапазона 2.4 ГГц)..."));
  // Если сразу после неудачных попыток вызвать scanNetworks(), драйвер ещё
  // в состоянии "connecting" и возвращает -2 (SCAN_FAILED). Поэтому сначала
  // сбрасываем соединение и включаем STA заново.
  WiFi.disconnect(true, false);
  delay(200);
  WiFi.mode(WIFI_STA);
  delay(200);
  int n = WiFi.scanNetworks(false, true);
  if (n <= 0) {
    Serial.printf("[WIFI] сканирование не нашло сетей (код %d) — антенна/радио?\n", n);
    return;
  }
  bool found = false;
  for (int i = 0; i < n; i++) {
    bool target = (strcmp(WiFi.SSID(i).c_str(), ssid) == 0);
    found |= target;
    if (i < 15 || target) {
      // auth: 0=OPEN 1=WEP 2=WPA 3=WPA2 4=WPA/WPA2 6=WPA3 7=WPA2/WPA3
      Serial.printf("[WIFI]   %s  %d dBm  ch%d  auth=%d  bssid=%s%s\n",
                    WiFi.SSID(i).c_str(), (int)WiFi.RSSI(i), (int)WiFi.channel(i),
                    (int)WiFi.encryptionType(i), WiFi.BSSIDstr(i).c_str(),
                    target ? "  <= target" : "");
    }
  }
  Serial.printf("[WIFI] всего сетей: %d; целевая \"%s\": %s\n", n, ssid,
                found ? "ВИДНА" : "НЕ ВИДНА");
  WiFi.scanDelete();
}

// Причина отключения от точки доступа (esp_wifi reason):
// 2=AUTH_EXPIRE, 3=ASSOC_LEAVE, 15=4WAY_HANDSHAKE_TIMEOUT (неверный пароль),
// 201=NO_AP_FOUND, 205=CONNECTION_FAIL. Печатается в лог, чтобы не гадать.
static void wifiEventCb(void *arg, esp_event_base_t base, int32_t id, void *data) {
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    wifi_event_sta_disconnected_t *e = (wifi_event_sta_disconnected_t *)data;
    Serial.printf("[WIFI] disconnect reason=%d\n", (int)e->reason);
  }
}

// Ожидание подключения с периодическим сбросом WDT. true — подключились.
static bool wifiWaitConnected(unsigned long waitMs) {
  unsigned long t0 = millis();
  while (millis() - t0 < waitMs) {
    esp_task_wdt_reset();
    if (WiFi.status() == WL_CONNECTED) {
      return true;
    }
    delay(200);
  }
  return WiFi.status() == WL_CONNECTED;
}

// Одна попытка подключения по SSID с ожиданием. true — подключились.
static bool wifiConnectSsid(unsigned long waitMs) {
  WiFi.disconnect(true, false);
  delay(150);
  WiFi.begin(ssid, password);
  if (wifiWaitConnected(waitMs)) {
    return true;
  }
  return false;
}

void mqtt_init() {
#ifdef WIFI_DEBUG_LOG
  // Подробный лог Wi-Fi драйвера (auth/assoc/deauth) — для разбора
  // "disconnect reason=2" на конкретной точке доступа.
  esp_log_level_set("wifi", ESP_LOG_VERBOSE);
  esp_log_level_set("wifi_init", ESP_LOG_VERBOSE);
#endif
#ifdef WIFI_SCAN_ON_BOOT
  // Диагностический режим (собирается с -D WIFI_SCAN_ON_BOOT=1): один чистый
  // скан эфира до любых попыток подключения — видно, слышит ли плата роутер
  // вообще (проверка антенны/радио).
  WiFi.mode(WIFI_STA);
  delay(200);
  wifiDiagnosticScan();
#endif
  client.setServer(mqtt_server, 1883);
  // Принудительно задаем размер буфера в коде инициализации
  client.setBufferSize(1024); 
  client.setCallback(callback);
  // Короткий таймаут сокета: иначе connect() блокирует loop() до 15 с,
  // если брокер недоступен (веб-интерфейс замирал, WDT ругался)
  client.setSocketTimeout(5);
  
  // Подключаемся по SSID. Если не вышло — перебираем УЗЛЫ (BSSID) с этим
  // SSID по одному. В домашней сети репитер вещает тот же SSID, что и роутер,
  // но клиентов может не обслуживать (AUTH_EXPIRE, reason=2), а драйвер
  // упорно выбирает его, потому что он ближе и громче. Перебор заставляет
  // плату «переехать» на узел, который реально пускает.

// WiFi connection status flag
bool wifi_connected = false;

// ВАЖНО: режим STA нужно включить ДО регистрации обработчика — иначе драйвер
// Wi-Fi ещё не инициализирован, event loop не создан, esp_event_handler_register()
// тихо возвращает ошибку и лог причин отключения не работает.
WiFi.mode(WIFI_STA);
// DHCP-hostname: под этим именем плата видна в списке клиентов роутера
// (mDNS dimmer2.local поднимается в ota_init()).
WiFi.setHostname(DEVICE_HOSTNAME);
esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &wifiEventCb, NULL);

// Попытка 1: обычное подключение по SSID на полной мощности.
bool connected = wifiConnectSsid(10000);
if (!connected) {
  // 28.11.2026: на этой плате БЕЗ антенны (голый IPEX) приём отличный
  // (-36 dBm), а передатчик на полной мощности «захлёбывается»: AP не может
  // декодировать кадры клиента и отвечает AUTH_EXPIRE / assoc refused.
  // Снижение мощности до 8.5 dBm сразу решает проблему (проверено).
  Serial.println(F("[WIFI] полная мощность не прошла — пробую TX 8.5 dBm (антенна?)..."));
  WiFi.setTxPower(WIFI_POWER_8_5dBm);
  connected = wifiConnectSsid(10000);
  if (connected) {
    Serial.println(F("[WIFI] помогло снижение TX — похоже, антенна не подключена или плохая"));
  }
}
if (connected) {
  Serial.printf("[WIFI] Connected! IP: %s (bssid=%s)\n",
                WiFi.localIP().toString().c_str(), WiFi.BSSIDstr().c_str());
} else {
  // Попытка 3: перебор узлов с нашим SSID.
  Serial.println(F("[WIFI] SSID failed — перебираю узлы (BSSID) с этим SSID..."));
  WiFi.disconnect(true, false);
  delay(200);
  int n = WiFi.scanNetworks(false, true);
  Serial.printf("[WIFI] сетей в эфире: %d\n", n);
  for (int i = 0; i < n && WiFi.status() != WL_CONNECTED; i++) {
    if (strcmp(WiFi.SSID(i).c_str(), ssid) != 0) {
      continue;
    }
    Serial.printf("[WIFI] пробую %s (%d dBm, ch%d)...\n", WiFi.BSSIDstr(i).c_str(),
                  (int)WiFi.RSSI(i), (int)WiFi.channel(i));
    WiFi.disconnect(true, false);
    delay(150);
    WiFi.begin(ssid, password, WiFi.channel(i), WiFi.BSSID(i));
    if (wifiWaitConnected(7000)) {
      connected = true;
      Serial.printf("[WIFI] Connected to %s, IP: %s\n", WiFi.BSSIDstr().c_str(),
                    WiFi.localIP().toString().c_str());
      break;
    }
  }
  WiFi.scanDelete();
  if (!connected) {
    Serial.println(F("[WIFI] Connection FAILED. Continuing without WiFi..."));
    Serial.printf("[WIFI] WiFi.status()=%d (0=IDLE 1=NO_SSID 4=CONNECT_FAILED 6=DISCONNECTED)\n",
                  (int)WiFi.status());
    wifiDiagnosticScan();
  }
}
}

void mqtt_tick() {
  // Сторож WiFi: WiFi.begin() вызывается только при старте, и если связь
  // отвалилась (router reboot и т.п.), связь могла не восстановиться никогда.
  if (WiFi.status() != WL_CONNECTED) {
    static unsigned long lastWifiAttempt = 0;
    if (millis() - lastWifiAttempt > 30000) {
      lastWifiAttempt = millis();
      Serial.println(F("[WIFI] Connection lost — attempting reconnect..."));
      WiFi.reconnect();
    }
    return; // без WiFi MQTT не опрашиваем
  }

  if (!client.connected()) {
    reconnect();
  } else {
    client.loop();
  }
}

void sendStateToHA() {
  if (!client.connected()) return;
  
  // Отправка состояния On/Off
  if (targetPower > 0) client.publish(state_topic, "ON", true);
  else client.publish(state_topic, "OFF", true);
  
  // Отправка яркости (0-255)
  int haBrightness = map(targetPower, 0, 100, 0, 255);
  client.publish(br_state_topic, String(haBrightness).c_str(), true);
  
  // Отправка калибровочных данных
  client.publish(min_state_topic, String(dimMin).c_str(), true);
  client.publish(max_state_topic, String(dimMax).c_str(), true);
  // Статус нуля сети: lost = синхронизация потеряна (диммер не работает)
  client.publish(zc_state_topic, zcLost ? "lost" : "ok", true);
// Отправка точной модели чипа
  #if defined(ESP32)
    String chipInfo = String(ESP.getChipModel()) + " (Rev." + String(ESP.getChipRevision()) + ", " + String(ESP.getChipCores()) + " Cores)";
    client.publish(chip_state_topic, chipInfo.c_str(), true);
  #else
    client.publish(chip_state_topic, "ESP8266/Другой", true);
  #endif

}

void reboot_esp32() {
  Serial.println(F("[REBOOT] Remote reboot requested! Saving state and restarting..."));
  
  // Сохраняем текущее состояние
  preferences.begin("dimmer", false);
  preferences.putInt("power", targetPower);
  preferences.putInt("dimMin", dimMin);
  preferences.putInt("dimMax", dimMax);
  preferences.end();
  
  // Уведомление по MQTT
  if (client.connected()) {
    client.publish(MQTT_PREFIX "/reboot_status", "rebooting", true);
    delay(100);
    client.loop();
  }
  
  delay(500);
  ESP.restart();
}

void sendDiscoveryConfig() {
  Serial.println(F("Sending HA Discovery Config..."));
  
  // Базовый блок устройства для правильной группировки всех объектов в одну карточку
  String dev = String(",\"dev\":{\"ids\":[\"") + HA_DEVICE_ID + "\"],\"name\":\""
               HA_DEVICE_NAME "\",\"mf\":\"AlexNaos\",\"mdl\":\"RegPower\"}";

    // 1. ИСПРАВЛЕННЫЙ JSON для Диммера (Убрана schema, добавлен жесткий color_mode)
  String lightConfig = "{\"name\":\"Диммер\",\"uniq_id\":\"" HA_UNIQ_PREFIX "_light\","
                       "\"stat_t\":\"" + String(state_topic) + "\",\"cmd_t\":\"" + String(command_topic) + "\","
                       "\"bri_stat_t\":\"" + String(br_state_topic) + "\",\"bri_cmd_t\":\"" + String(br_command_topic) + "\","
                       "\"color_mode\":true,\"supported_color_modes\":[\"brightness\"]" + dev + "}";
  client.publish(disc_light_topic, lightConfig.c_str(), true);
  client.loop();

  // 2. Датчик температуры (Sensor)
  String tempConfig = "{\"name\":\"Темп. диммера\",\"uniq_id\":\"" HA_UNIQ_PREFIX "_t\","
                      "\"stat_t\":\"" + String(temp_state_topic) + "\",\"unit_of_meas\":\"°C\",\"dev_cla\":\"temperature\"" + dev + "}";
  client.publish(disc_temp_topic, tempConfig.c_str(), true);
  client.loop();

  // 2б. Внешний датчик DS1821 (температура радиатора/корпуса/батареи)
  String tempExtConfig = "{\"name\":\"Темп. корпуса\",\"uniq_id\":\"" HA_UNIQ_PREFIX "_t_ext\","
                         "\"stat_t\":\"" MQTT_PREFIX "/temperature_ext\",\"unit_of_meas\":\"°C\","
                         "\"dev_cla\":\"temperature\"" + dev + "}";
  client.publish(disc_temp_ext_topic, tempExtConfig.c_str(), true);
  client.loop();

  // 3. Поле ввода Минимальной калибровки (Number)
  String minConfig = "{\"name\":\"Калибровка Мин (мкс)\",\"uniq_id\":\"" HA_UNIQ_PREFIX "_min\","
                     "\"stat_t\":\"" + String(min_state_topic) + "\",\"cmd_t\":\"" + String(min_command_topic) + "\","
                     "\"min\":4000,\"max\":9500,\"step\":50,\"mode\":\"box\"" + dev + "}";
  client.publish(disc_min_topic, minConfig.c_str(), true);
  client.loop();

  // 4. Поле ввода Максимальной калибровки (Number)
  String maxConfig = "{\"name\":\"Калибровка Макс (мкс)\",\"uniq_id\":\"" HA_UNIQ_PREFIX "_max\","
                     "\"stat_t\":\"" + String(max_state_topic) + "\",\"cmd_t\":\"" + String(max_command_topic) + "\","
                     "\"min\":500,\"max\":4000,\"step\":50,\"mode\":\"box\"" + dev + "}";
  client.publish(disc_max_topic, maxConfig.c_str(), true);
  client.loop();

  // 5. Диагностический датчик модели чипа
  String chipConfig = "{\"name\":\"Модель чипа\",\"uniq_id\":\"" HA_UNIQ_PREFIX "_chip\","
                      "\"stat_t\":\"" + String(chip_state_topic) + "\"" + dev + "}";
  client.publish(disc_chip_topic, chipConfig.c_str(), true);
  client.loop();

  // 6. Кнопка перезагрузки (Button entity)
  String rebootConfig = "{\"name\":\"Перезагрузка\",\"uniq_id\":\"" HA_UNIQ_PREFIX "_reboot\","
                        "\"cmd_t\":\"" + String(reboot_command_topic) + "\","
                        "\"icon\":\"mdi:restart\",\"entity_category\":\"diagnostic\"" + dev + "}";
  client.publish(disc_reboot_topic, rebootConfig.c_str(), true);
  client.loop();

  // 7. Датчик нуля сети (Binary Sensor, diagnostic) — сигнализирует о
  //    самопроизвольной остановке диммера из-за потери синхронизации
  String zcConfig = "{\"name\":\"Ноль сети (ZC)\",\"uniq_id\":\"" HA_UNIQ_PREFIX "_zc\","
                    "\"stat_t\":\"" + String(zc_state_topic) + "\","
                    "\"payload_on\":\"lost\",\"payload_off\":\"ok\","
                    "\"entity_category\":\"diagnostic\"" + dev + "}";
  client.publish(disc_zc_topic, zcConfig.c_str(), true);
  client.loop();
  
  Serial.println(F("All configs sent to HA successfully!"));
}

void callback(char *topic, byte *payload, unsigned int length) {
  String msg;
  for (unsigned int i = 0; i < length; i++) msg += (char)payload[i];
  String topicStr = String(topic);

  if (topicStr == reboot_command_topic) {
    // Команда на перезагрузку
    reboot_esp32();
    return;  // reboot_esp32 не возвращается, но на всякий случай
  }
  else if (topicStr == command_topic) {
    if (msg == "OFF") {
      if (targetPower > 0) {
        lastNonZeroPower = targetPower; 
      }
      targetPower = 0;
    } 
    else if (msg == "ON") {
      if (targetPower == 0) {
        targetPower = lastNonZeroPower; 
      }
    }
    // Сброс энкодера при команде ON/OFF
    encoder.setCount(0);
    encoder.clearCount();
    lastEncoderPos = 0;
    recalculateDimValue();
    // ЛОГ: MQTT команда
    log_add('M', targetPower, networkFrequency, chipTemperature, 0, 0, 0, dimValue);
  } 
  else if (topicStr == br_command_topic) {
    targetPower = map(msg.toInt(), 0, 255, 0, 100);
    targetPower = constrain(targetPower, 0, 100);
    // Сброс энкодера при установке яркости из HA
    encoder.setCount(0);
    encoder.clearCount();
    lastEncoderPos = 0;
    recalculateDimValue();
    // ЛОГ: MQTT команда яркости
    log_add('M', targetPower, networkFrequency, chipTemperature, 0, 0, 0, dimValue);
  } 
  else if (topicStr == min_command_topic) {
    dimMin = msg.toInt();
    preferences.begin("dimmer", false);
    preferences.putInt("dimMin", dimMin);
    preferences.end();
    recalculateDimValue();
    client.publish(min_state_topic, String(dimMin).c_str(), true);
  } 
  else if (topicStr == max_command_topic) {
    dimMax = msg.toInt();
    preferences.begin("dimmer", false);
    preferences.putInt("dimMax", dimMax);
    preferences.end();
    recalculateDimValue();
    client.publish(max_state_topic, String(dimMax).c_str(), true);
  }

  preferences.begin("dimmer", false);
  preferences.putInt("power", targetPower);
  preferences.end();

  void updateDisplay();
  updateDisplay();

  sendStateToHA();
}

void reconnect() {
  if (WiFi.status() != WL_CONNECTED) return;
  static unsigned long lastReconnectAttempt = 0;
  if (!client.connected()) {
    unsigned long now = millis();
    if (now - lastReconnectAttempt > 5000) {
      lastReconnectAttempt = now;
      if (client.connect(MQTT_CLIENT_ID)) {
        sendDiscoveryConfig();
        client.subscribe(command_topic);
        client.subscribe(br_command_topic);
        client.subscribe(min_command_topic);
        client.subscribe(max_command_topic);
        client.subscribe(reboot_command_topic);
        sendStateToHA();
      }
    }
  }
}