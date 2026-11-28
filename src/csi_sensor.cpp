// См. csi_sensor.h — канонический модуль CSI-сенсора для WifiMonitor.
#include "csi_sensor.h"

#if defined(ESP32) || defined(ARDUINO_ARCH_ESP32)

#include <WiFi.h>
#include <WiFiUdp.h>
#include "esp_wifi.h"
#include <math.h>

static CsiSensorConfig s_cfg = {nullptr, nullptr, 5555, 50};
static WiFiUDP s_udp;
static bool s_started = false;   // begin() уже звали (конфиг зафиксирован)
static bool s_active = false;    // CSI реально включён
static uint32_t s_framesSent = 0;
static TaskHandle_t s_task = nullptr;

// --- Диагностика состояния ---
static CsiSensorState s_state = CSI_STATE_OFF;  // off / wifi-down / error / active
static int s_lastError = 0;                      // esp_err_t последней неудачи, 0 = нет ошибки
static uint32_t s_lastTryMs = 0;                 // последняя попытка включения (для backoff)
static volatile uint32_t s_framesReceived = 0;   // принято с эфира (callback, под mux)

// --- Последний сырой CSI-кадр (LLTF, до 128 байт) под критической секцией ---
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static uint8_t s_raw[128];
static uint8_t s_rawLen = 0;
static int8_t s_rssi = 0;
static bool s_firstWordInvalid = false;
static volatile bool s_frameReady = false;

// Callback выполняется в Wi-Fi-задаче — ТОЛЬКО memcpy, без printf/malloc.
static void csiRxCb(void *ctx, wifi_csi_info_t *info)
{
    (void)ctx;
    if (info == nullptr || info->buf == nullptr || info->len == 0 ||
        info->len > sizeof(s_raw)) {
        return;
    }
    portENTER_CRITICAL(&s_mux);
    memcpy(s_raw, info->buf, info->len);
    s_rawLen = (uint8_t)info->len;
    s_rssi = info->rx_ctrl.rssi;
    s_firstWordInvalid = info->first_word_invalid;
    s_frameReady = true;
    s_framesReceived++;
    portEXIT_CRITICAL(&s_mux);
}

// Задача отправки: Core 1, низкий приоритет (не мешает диммеру на Core 0).
// LLTF 128 байт = 64 комплексных отсчёта (I,Q int8). Для HT20 валидны
// поднесущие +1..+26 и -26..-1: в массиве это индексы 1..26 и 38..63 (0 = DC).
static void csiSenderTask(void *arg)
{
    (void)arg;
    char json[768];
    for (;;) {
        const uint32_t periodMs = 1000UL / (s_cfg.maxHz ? s_cfg.maxHz : 50);
        vTaskDelay(pdMS_TO_TICKS(periodMs > 0 ? periodMs : 20));

        if (!s_frameReady) {
            continue; // кадров нет (молчный эфир) — ждём дальше
        }

        uint8_t buf[128];
        uint8_t len;
        int8_t rssi;
        bool fwInv;
        portENTER_CRITICAL(&s_mux);
        if (!s_frameReady) {
            portEXIT_CRITICAL(&s_mux);
            continue;
        }
        memcpy(buf, s_raw, s_rawLen);
        len = s_rawLen;
        rssi = s_rssi;
        fwInv = s_firstWordInvalid;
        s_frameReady = false;
        portEXIT_CRITICAL(&s_mux);

        if (WiFi.status() != WL_CONNECTED) {
            continue;
        }

        const int maxSub = len / 2;                       // сколько отсчётов есть
        const int start = fwInv ? 3 : 1;                  // битое первое слово → пропускаем
        int n = snprintf(json, sizeof(json), "{\"node\":\"%s\",\"rssi\":%d,\"amp\":[",
                         s_cfg.node, (int)rssi);
        for (int i = start; i <= 26 && i < maxSub; ++i) {
            const float re = (float)(int8_t)buf[i * 2], im = (float)(int8_t)buf[i * 2 + 1];
            n += snprintf(json + n, sizeof(json) - n, "%s%.1f",
                          (i == start) ? "" : ",", sqrtf(re * re + im * im));
        }
        for (int i = 38; i <= 63 && i < maxSub; ++i) {
            const float re = (float)(int8_t)buf[i * 2], im = (float)(int8_t)buf[i * 2 + 1];
            n += snprintf(json + n, sizeof(json) - n, ",%.1f",
                          sqrtf(re * re + im * im));
        }
        n += snprintf(json + n, sizeof(json) - n, "]}");
        if (n <= 0 || n >= (int)sizeof(json)) {
            continue;
        }

        s_udp.beginPacket(s_cfg.serverIp, s_cfg.serverPort);
        s_udp.write((const uint8_t *)json, (size_t)n);
        s_udp.endPacket();
        s_framesSent++;
    }
}

bool csiSensorBegin(const CsiSensorConfig &cfg)
{
    s_cfg = cfg;
    s_started = true;

    if (WiFi.status() != WL_CONNECTED) {
        s_active = false;
        s_state = CSI_STATE_WIFI_DOWN;
        s_lastError = 0;
        Serial.println(F("[CSI] WiFi not connected yet - deferring enable"));
        return false;
    }

    // Pure LLTF only: 128-byte buffer = 64 complex samples, parser expects it.
    // htltf/stbc/merge off - they append extra LTF fields to the buffer.
    // channel_filter_en off - we pick valid subcarriers ourselves (1..26, 38..63).
    wifi_csi_config_t csiConfig = {};
    csiConfig.lltf_en = true;
    csiConfig.htltf_en = false;
    csiConfig.stbc_htltf2_en = false;
    csiConfig.ltf_merge_en = false;
    csiConfig.channel_filter_en = false;
    csiConfig.manu_scale = false;
    csiConfig.shift = false;

    esp_err_t e1 = esp_wifi_set_csi_config(&csiConfig);
    esp_err_t e2 = esp_wifi_set_csi_rx_cb(csiRxCb, nullptr);
    esp_err_t e3 = esp_wifi_set_csi(true);

    // Do not sleep: missed beacons = missed CSI stream
    WiFi.setSleep(false);

    if (e1 == ESP_OK && e2 == ESP_OK && e3 == ESP_OK) {
        s_active = true;
        s_state = CSI_STATE_ACTIVE;
        s_lastError = 0;
        s_lastTryMs = millis();
        if (s_task == nullptr) {
            // ESP32: отдельное ядро под Wi-Fi/CSI. ESP32-C3 одноядерный:
            // xTaskCreatePinnedToCore(coreID=1) там аварийно завершается,
            // поэтому на одноядерных чипах создаём задачу без привязки.
#if portNUM_PROCESSORS > 1
            xTaskCreatePinnedToCore(csiSenderTask, "csiTx", 4096, nullptr, 1,
                                    &s_task, 1);
#else
            xTaskCreate(csiSenderTask, "csiTx", 4096, nullptr, 1, &s_task);
#endif
        }
        Serial.printf("[CSI] ON: node=%s -> %s:%u (max %u Hz)\n", s_cfg.node,
                      s_cfg.serverIp, s_cfg.serverPort, s_cfg.maxHz);
    } else {
        s_active = false;
        s_state = CSI_STATE_ERROR;
        s_lastError = (int)(e1 != ESP_OK ? e1 : (e2 != ESP_OK ? e2 : e3));
        s_lastTryMs = millis();
        Serial.printf("[CSI] enable FAILED: cfg=%d cb=%d on=%d (err=%d)\n", (int)e1,
                      (int)e2, (int)e3, s_lastError);
    }
    return s_active;
}

void csiSensorTick()
{
    // Wi-Fi reconnect does not restart the driver, but if CSI got disabled
    // for any reason - re-enable it.
    if (!s_started) {
        return;
    }
    if (WiFi.status() != WL_CONNECTED) {
        if (s_state != CSI_STATE_WIFI_DOWN) {
            s_active = false;
            s_state = CSI_STATE_WIFI_DOWN;
        }
        return;
    }
    if (!s_active) {
        // Backoff: не пытаемся включать CSI чаще, чем раз в 5 секунд.
        // Без этого при устойчивой ошибке esp_wifi_set_csi() мы бы
        // перезапускали попытки каждый цикл loop() и засоряли Serial.
        const uint32_t now = millis();
        if (now - s_lastTryMs >= 5000) {
            csiSensorBegin(s_cfg);
        }
    }
}

bool csiSensorActive() { return s_active; }
uint32_t csiSensorFramesSent() { return s_framesSent; }

CsiSensorState csiSensorState() { return s_state; }

const char *csiSensorStateName()
{
    switch (s_state) {
        case CSI_STATE_ACTIVE:   return "active";
        case CSI_STATE_WIFI_DOWN: return "wifi-down";
        case CSI_STATE_ERROR:    return "error";
        case CSI_STATE_OFF:
        default:                 return "off";
    }
}

int csiSensorLastError() { return s_lastError; }

uint32_t csiSensorFramesReceived()
{
    uint32_t v;
    portENTER_CRITICAL(&s_mux);
    v = s_framesReceived;
    portEXIT_CRITICAL(&s_mux);
    return v;
}

#else
// ESP8266 / other platforms: no CSI API - stub, compiles as no-op.
#include <Arduino.h>
static CsiSensorConfig s_cfg = {nullptr, nullptr, 5555, 50};
bool csiSensorBegin(const CsiSensorConfig &cfg) {
    s_cfg = cfg;
    Serial.println(F("[CSI] this platform has no CSI support (need ESP32)"));
    return false;
}
void csiSensorTick() {}
bool csiSensorActive() { return false; }
uint32_t csiSensorFramesSent() { return 0; }
CsiSensorState csiSensorState() { return CSI_STATE_OFF; }
const char *csiSensorStateName() { return "off"; }
int csiSensorLastError() { return 0; }
uint32_t csiSensorFramesReceived() { return 0; }
#endif

