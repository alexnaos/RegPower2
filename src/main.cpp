#include "config.h"
#include "secrets.h"
#include "dimmer.h"
#include "mqtt_module.h"
#include "display_module.h"
#include "ota_module.h"
#include "web_server.h"
#include "log_module.h"
#include "csi_sensor.h"
#include "ds1821.h"
#include <time.h>
#include "esp_task_wdt.h"
#include "esp_system.h"
#include <esp_ota_ops.h>

// --- Конфигурация Wi-Fi и MQTT (из secrets.h) ---
const char *ssid = WIFI_SSID;
const char *password = WIFI_PASS;
const char *mqtt_server = MQTT_SERVER;

bool displayReady = false;
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);
ESP32Encoder encoder;
WiFiClient espClient;
PubSubClient client(espClient);
Preferences preferences;

volatile int targetPower = 0;
volatile int dimValue = 8500;
volatile long lastEncoderValue = 0;
volatile long lastEncoderPos = 0;
unsigned long lastMqttUpdate = 0;
unsigned long lastTempMqttUpdate = 0;
unsigned long lastDebugPrint = 0;
float chipTemperature = 0.0;

int dimMin = 8000;
int dimMax = 1000;

// Причина последнего сброса (esp_reset_reason) — помогает понять, был ли это
// сбой прошивки (PANIC/WDT) или просадка питания (BROWNOUT)
int bootResetReason = 0;

// OTA-слот и состояние образа запущенной прошивки (заполняется в setup())
String otaPartitionLabel = "?";
String otaImageState = "?";

volatile unsigned long zeroCrossCount = 0;
volatile unsigned long zeroCrossRawCount = 0;
float networkFrequency = 0.0;
volatile unsigned long lastZeroCrossTime = 0;
int lastNonZeroPower = 50;

// -- Диагностика --
unsigned long startupTime = 0;
int restartCount = 0;
int lastPowerLog = -1;
unsigned long powerSetTime = 0;
unsigned long lastTempWarning = 0;

TaskHandle_t DimmerTask;

// Изолированная задача диммера на Ядре 0
void dimmerWorker(void *pvParameters)
{
  dimmer_init();
  // Задача диммера под наблюдением watchdog: зависание = паника = перезагрузка
  esp_task_wdt_add(NULL);
  for (;;)
  {
    dimmerLoop();
    esp_task_wdt_reset();
    vTaskDelay(1 / portTICK_PERIOD_MS);
  }
}

static const char* resetReasonName(int r) {
  // Имена берём из esp_reset_reason_t, а не из «магических чисел»: раньше
  // значения были сдвинуты на единицу (например, штатный esp_restart()
  // показывался как PANIC, а PANIC — как INT_WDT), что путало диагностику
  // «самопроизвольных остановок».
  switch ((esp_reset_reason_t)r) {
    case ESP_RST_POWERON:   return "POWERON";
    case ESP_RST_EXT:       return "EXT";
    case ESP_RST_SW:        return "SW";
    case ESP_RST_PANIC:     return "PANIC";
    case ESP_RST_INT_WDT:   return "INT_WDT";
    case ESP_RST_TASK_WDT:  return "TASK_WDT";
    case ESP_RST_WDT:       return "WDT";
    case ESP_RST_DEEPSLEEP: return "DEEPSLEEP";
    case ESP_RST_BROWNOUT:  return "BROWNOUT";
    case ESP_RST_SDIO:      return "SDIO";
    case ESP_RST_USB:       return "USB";
    case ESP_RST_JTAG:      return "JTAG";
    case ESP_RST_EFUSE:     return "EFUSE";
    case ESP_RST_PWR_GLITCH:return "PWR_GLITCH";
    case ESP_RST_CPU_LOCKUP:return "CPU_LOCKUP";
    default:                return "UNKNOWN";
  }
}

void setup()
{
  Serial.begin(115200);
#if defined(BOARD_ESP32C3_MINI)
  // Serial на C3 — это USB Serial/JTAG (HWCDC).
  // ВАЖНО (проверено 28.11.2026 на этой плате): НЕЛЬЗЯ ставить таймаут 0.
  // В HWCDC::write() счётчик попыток tries = tx_timeout_ms уменьшается до нуля
  // и только потом сбрасывает connected; при 0 он уходит в uint32 подполнение
  // (0xFFFFFFFF) и запись ждёт ХОСТ БЕСКОНЕЧНО. Именно из-за этого плата
  // «висела» на первом Serial.println, пока не откроешь монитор порта.
  // 10 мс — максимум, который запись может подождать без хоста.
  Serial.setTxBufferSize(4096);
  Serial.setTxTimeoutMs(10);
#endif
  delay(100);
  Serial.println();
  Serial.println(F("========================================"));
  Serial.printf("  RegPowerMqtt — dimmer (%s)\n", BOARD_NAME);
  Serial.printf("  Chip: %s rev.%d\n", ESP.getChipModel(), ESP.getChipRevision());
  Serial.printf("  Build: %s %s\n", __DATE__, __TIME__);
  Serial.println(F("========================================"));
  Serial.println();
  Serial.println(F("[START] Initializing..."));
  unsigned long t0 = millis();

  log_init();  // Инициализация лога первой

  // Причина последнего сброса — критично для диагностики "самопроизвольных остановок"
  bootResetReason = (int)esp_reset_reason();
  Serial.printf("[STARTUP] Reset reason: %s (%d)\n", resetReasonName(bootResetReason), bootResetReason);

  // === OTA: при запуске проверяем состояние слота и ПОДТВЕРЖДАЕМ приложение ===
  // В prebuilt-загрузчике Arduino-ESP32 включён Application Rollback
  // (CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y): после OTA-заливки приложение
  // стартует в состоянии PENDING_VERIFY и, если его явно не подтвердить,
  // при ПЕРВОЙ же самопроизвольной перезагрузке загрузчик помечает образ
  // INVALID и откатывается на прежний слот со СТАРОЙ прошивкой. Именно поэтому
  // исправления «пропадали» после ночных перезагрузок (инцидент 05-06.09.2026).
  const esp_partition_t *runningPart = esp_ota_get_running_partition();
  otaPartitionLabel = String(runningPart->label);
  esp_ota_img_states_t imgState = ESP_OTA_IMG_UNDEFINED;
  if (esp_ota_get_state_partition(runningPart, &imgState) == ESP_OK) {
    switch (imgState) {
      case ESP_OTA_IMG_VALID:          otaImageState = "valid"; break;
      case ESP_OTA_IMG_PENDING_VERIFY: otaImageState = "pending-verify"; break;
      case ESP_OTA_IMG_INVALID:        otaImageState = "invalid"; break;
      case ESP_OTA_IMG_ABORTED:        otaImageState = "aborted"; break;
      default:                         otaImageState = "undefined"; break;
    }
  } else {
    otaImageState = "no-ota";
  }
  esp_err_t confirmErr = esp_ota_mark_app_valid_cancel_rollback();
  Serial.printf("[STARTUP] OTA: partition=%s state=%s confirm=%s\n",
                otaPartitionLabel.c_str(), otaImageState.c_str(),
                confirmErr == ESP_OK ? "OK (marked valid)" : "not needed");

  #if ESP_IDF_VERSION_MAJOR >= 5
    esp_task_wdt_config_t wdt_config = {
      .timeout_ms = 10000,
      .idle_core_mask = 0,
      .trigger_panic = true   // зависание loop/dimmer => паника => автовосстановление
    };
    if (esp_task_wdt_init(&wdt_config) == ESP_ERR_INVALID_STATE) {
      // WDT уже инициализирован системой — перенастраиваем
      esp_task_wdt_reconfigure(&wdt_config);
    }
  #else
    esp_task_wdt_init(10, true);
  #endif
  esp_task_wdt_add(NULL);
  Serial.printf("[TIME] +%lums watchdog init (10s)\n", millis() - t0);

  // Счётчик перезагрузок
  preferences.begin("dimmer", true);
  restartCount = preferences.getInt("restartCount", 0);
  preferences.end();
  preferences.begin("dimmer", false);
  preferences.putInt("restartCount", restartCount + 1);
  preferences.end();
  restartCount++;
  Serial.printf("[STARTUP] Restart count: %d\n", restartCount);
  startupTime = millis();

  display_init();
  Serial.printf("[TIME] +%lums display init\n", millis() - t0);
  preferences.begin("dimmer", true);
  targetPower = preferences.getInt("power", 0);
  if (targetPower > 0)
  {
    lastNonZeroPower = targetPower;
  }
  dimMin = preferences.getInt("dimMin", 8000);
  dimMax = preferences.getInt("dimMax", 1000);
  preferences.end();
  recalculateDimValue();
  Serial.printf("[TIME] +%lums preferences loaded (power=%d dimMin=%d dimMax=%d)\n", millis() - t0, targetPower, dimMin, dimMax);
  // Маркер загрузки в кольцевом логе: строка 'B', в delta — номер перезагрузки.
  // По ней видно, с какого старта начинается текущая выгрузка лога.
  log_add('B', targetPower, networkFrequency, chipTemperature, restartCount, 0, 0, dimValue);
  lastEncoderValue = targetPower;
  encoder.attachHalfQuad(ENC_A, ENC_B);
  ESP32Encoder::useInternalWeakPullResistors = puType::up;
  encoder.setCount(0);
  encoder.clearCount();
  encoder.setFilter(250);
  // Кнопка энкодера: короткое нажатие = ВКЛ/ВЫКЛ, удержание 3 с = перезагрузка
  pinMode(ENC_BUTTON_PIN, INPUT_PULLUP);
  // Внешний датчик температуры DS1821 (1-Wire)
  ds1821Begin();
  Serial.printf("[TIME] +%lums encoder init (power=%d, btn=GPIO%d)\n", millis() - t0, targetPower,
                ENC_BUTTON_PIN);
  // Запуск диммера на Ядре 0
  xTaskCreatePinnedToCore(dimmerWorker, "DimmerTask", 4096, NULL, 3, &DimmerTask, 0);
  Serial.printf("[TIME] +%lums dimmer task started on Core 0\n", millis() - t0);

  Serial.println(F("[WIFI] Connecting to WiFi..."));
  mqtt_init();
  ota_init();
  web_server_init();

#if ENABLE_CSI
  // CSI-сенсор WifiMonitor: включаем после подключения Wi-Fi. Если Wi-Fi не
  // подключился (или роуминг в loop() сделает reconnect) — csiSensorTick()
  // в loop() повторит включение автоматически.
  csiSensorBegin({CSI_NODE_NAME, CSI_SERVER_IP, CSI_SERVER_PORT, CSI_MAX_HZ});
#endif

  // NTP синхронизация после подключения WiFi
  configTime(3 * 3600, 0, "time.google.com", "pool.ntp.org");
  Serial.println(F("NTP Time Sync Started..."));
  chipTemperature = temperatureRead();
  updateDisplay();
  
  Serial.printf("[TIME] +%lums setup complete\n", millis() - t0);
}

// =================================================
// КНОПКА ЭНКОДЕРА (GPIO2)
//   короткое нажатие (<1 c)  — ВКЛ/ВЫКЛ мощности (восстанавливает последнюю);
//   удержание >3 c           — перезагрузка (как кнопка питания).
// Нажатие при старте игнорируется: если кнопку держат в момент включения,
// состояние фиксируется как «отпущена», чтобы случайно не перезагрузиться.
// ВАЖНО: GPIO2 — strapping-пин. Кнопка, зажатая в момент подачи питания,
// может помешать загрузке (Espressif рекомендует держать GPIO2 высоким).
// =================================================
static void encoderButtonPoll() {
  static bool initialized = false;
  static bool lastRaw = true;
  static unsigned long lastChangeMs = 0;
  static unsigned long pressStartMs = 0;
  static bool pressed = false;
  static bool longFired = false;

  bool raw = digitalRead(ENC_BUTTON_PIN);  // true = отпущена (подтяжка вверх)
  unsigned long now = millis();

  if (!initialized) {
    initialized = true;
    lastRaw = raw;
    return;
  }

  if (raw != lastRaw) {
    lastRaw = raw;
    lastChangeMs = now;
  }
  if (now - lastChangeMs < 30) return;  // антидребезг

  if (!raw && !pressed) {               // нажали
    pressed = true;
    pressStartMs = now;
    longFired = false;
  } else if (raw && pressed) {          // отпустили
    pressed = false;
    if (!longFired && now - pressStartMs < 1000) {
      if (targetPower > 0) {
        lastNonZeroPower = targetPower;
        targetPower = 0;
      } else {
        targetPower = (lastNonZeroPower > 0) ? lastNonZeroPower : 50;
      }
      preferences.begin("dimmer", false);
      preferences.putInt("power", targetPower);
      preferences.end();
      recalculateDimValue();
      updateDisplay();
      sendStateToHA();
      log_add('K', targetPower, networkFrequency, chipTemperature, 0,
              zcAccepted, zcRejected, dimValue);
      Serial.printf("[BTN] короткое нажатие -> power %d%%\n", targetPower);
    }
  } else if (!raw && pressed && !longFired && now - pressStartMs > 3000) {
    longFired = true;
    Serial.println(F("[BTN] удержание 3 с -> перезагрузка"));
    log_add('K', targetPower, networkFrequency, chipTemperature, 999,
            zcAccepted, zcRejected, dimValue);
    Serial.flush();
    reboot_esp32();
  }
}

void loop()
{
  esp_task_wdt_reset();

  encoderButtonPoll();
  ds1821Tick();

  ota_tick();
  mqtt_tick();
  web_server_tick();

#if ENABLE_CSI
  csiSensorTick(); // дёшево: (ре)включает CSI после Wi-Fi reconnect/роуминга
#endif
  
  vTaskDelay(1 / portTICK_PERIOD_MS);

  // ===== Алгоритм: относительное изменение мощности =====
  
  long currentEncoderPos = encoder.getCount() / 2;
  long encoderDelta = currentEncoderPos - lastEncoderPos;
  lastEncoderPos = currentEncoderPos;
  
  if (encoderDelta != 0)
  {
    int newPower = constrain(targetPower + (int)encoderDelta, 0, 100);
    if (newPower != targetPower)
    {
      targetPower = newPower;
      powerSetTime = millis();
      recalculateDimValue();

      preferences.begin("dimmer", false);
      preferences.putInt("power", targetPower);
      preferences.end();

      if (millis() - lastMqttUpdate > 300)
      {
        sendStateToHA();
        lastMqttUpdate = millis();
      }
      updateDisplay();
      
      // ЛОГ: изменение энкодером
      log_add('E', targetPower, networkFrequency, chipTemperature, 
              (int)encoderDelta, zcAccepted, zcRejected, dimValue);
    }
  }

  // Диагностика раз в 2 секунды
  if (millis() - lastDebugPrint > 2000)
  {
    unsigned long currentTicks = zeroCrossCount;
    zeroCrossCount = 0;
    float newFreq = (float)currentTicks / 4.0;
    
    networkFrequency = newFreq;
    chipTemperature = temperatureRead();
    long rawEncoderCount = encoder.getCount();
    long encoderPos = rawEncoderCount / 2;
    
    unsigned long zcAcc = zcAccepted;
    unsigned long zcRej = zcRejected;
    zcAccepted = 0;
    zcRejected = 0;
    
    unsigned long uptimeSec = (millis() - startupTime) / 1000;
    
    // Снимок диагностики диммера (Core 0 меняет эти volatile-переменные)
    bool zcLostNow = zcLost;
    unsigned long zcLostCnt = zcLostCount;
    unsigned long armFail = triacArmFailures;
    unsigned long zcRescue = zcRescueCount;
    unsigned long freeHeap = ESP.getFreeHeap();
    unsigned long softRemainMs = (millis() < softStartUntilMs) ? (softStartUntilMs - millis()) : 0;

    Serial.printf("[DIAG] Enc raw=%ld pos=%ld target=%d delta=%ld btn=%d | "
                  "Freq=%.1fHz Temp=%.1fC | "
                  "ZC: acc=%lu rej=%lu lost=%s(%lu) armFail=%lu rescue=%lu soft=%lums | "
                  "Heap=%lu Up=%lus Restart#%d Rst=%s\n", 
                  rawEncoderCount, encoderPos, targetPower, encoderDelta,
                  digitalRead(ENC_BUTTON_PIN),
                  networkFrequency, chipTemperature,
                  zcAcc, zcRej, zcLostNow ? "YES" : "no", zcLostCnt, armFail, zcRescue, softRemainMs,
                  freeHeap, uptimeSec, restartCount, resetReasonName(bootResetReason));
    
    // Публикуем диагностику в MQTT
    if (client.connected())
    {
      static char diagMsg[512];
      snprintf(diagMsg, sizeof(diagMsg),
               "{\"encoder_raw\":%ld,"
               "\"encoder_pos\":%ld,"
               "\"target\":%d,"
               "\"delta\":%ld,"
               "\"freq\":%.1f,"
               "\"temp\":%.1f,"
               "\"temp_ext\":%s,"
               "\"zc_acc\":%lu,"
               "\"zc_rej\":%lu,"
               "\"zc_lost\":%d,"
               "\"zc_lost_cnt\":%lu,"
               "\"zc_rescue\":%lu,"
               "\"arm_fail\":%lu,"
               "\"heap\":%lu,"
               "\"uptime\":%lu,"
               "\"build\":\"" FIRMWARE_VERSION " | " __DATE__ " " __TIME__ "\"," 
               "\"part\":\"%s\","
               "\"ota\":\"%s\","
               "\"restart\":%d}",
               rawEncoderCount, encoderPos, targetPower, encoderDelta,
               networkFrequency, chipTemperature,
               ds1821Valid() ? String(ds1821Celsius(), 1).c_str() : "null",
               zcAcc, zcRej, zcLostNow ? 1 : 0, zcLostCnt,
               zcRescue, armFail, freeHeap, uptimeSec,
               otaPartitionLabel.c_str(), otaImageState.c_str(), restartCount);
      client.publish(MQTT_PREFIX "/diagnostic", diagMsg, true);
    }

    // Статус нуля сети: событие при изменении состояния + запись в лог
    // 'Z' = потеря нуля сети (диммер остановился), 'R' = восстановился
    static bool prevZcLost = false;
    if (zcLostNow != prevZcLost)
    {
      prevZcLost = zcLostNow;
      Serial.printf("[ZC] Zero-cross %s (lost events total=%lu)\n",
                    zcLostNow ? "LOST — dimmer output stopped!" : "recovered",
                    zcLostCnt);
      if (client.connected()) {
        client.publish(MQTT_PREFIX "/zc", zcLostNow ? "lost" : "ok", true);
      }
      log_add(zcLostNow ? 'Z' : 'R', targetPower, networkFrequency, chipTemperature,
              0, zcAcc, zcRej, dimValue);
    }

    // Логирование изменения мощности
    if (lastPowerLog != targetPower) {
      Serial.printf("[POWER_CHANGE] target=%d time=%lums uptime=%lus\n",
                    targetPower, millis(), uptimeSec);
      log_add('P', targetPower, networkFrequency, chipTemperature, 
              0, zcAcc, zcRej, dimValue);
      lastPowerLog = targetPower;
    }

    if (chipTemperature > 70.0 && millis() - lastTempWarning > 30000) {
      Serial.printf("[TEMP_WARN] Chip temperature %.1f°C!\n", chipTemperature);
      lastTempWarning = millis();
    }

    if (zcAcc + zcRej == 0 && currentTicks == 0 && millis() > 5000) {
      Serial.println(F("[ZC_FAIL] NO zero-cross interrupts detected! Check ZC circuit!"));
    }

    // D-запись в кольцевой лог раз в DIAG_LOG_INTERVAL_MS (30 с).
    // Раньше писали каждые 2 с — буфер на 300 записей заполнялся за 10 минут,
    // и лог не покрывал интервал в 2-3 часа, где и происходила остановка.
    static unsigned long lastDiagLog = 0;
    if (millis() - lastDiagLog > DIAG_LOG_INTERVAL_MS) {
      lastDiagLog = millis();
      log_add('D', targetPower, networkFrequency, chipTemperature, 
              (int)encoderDelta, zcAcc, zcRej, dimValue);
    }
    
    updateDisplay();
    lastDebugPrint = millis();
  }

  if (millis() - lastTempMqttUpdate > 10000)
  {
    if (client.connected())
    {
      client.publish(MQTT_PREFIX "/temperature", String(chipTemperature, 1).c_str(), true);
      if (ds1821Valid())
      {
        client.publish(MQTT_PREFIX "/temperature_ext", String(ds1821Celsius(), 1).c_str(), true);
      }
    }
    lastTempMqttUpdate = millis();
  }
}
