#ifndef CONFIG_H
#define CONFIG_H

#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <Adafruit_SSD1306.h>
#include <Preferences.h>

// ============================================================================
//  ВЫБОР ПЛАТЫ
//
//  BOARD_ESP32C3_MINI задаётся в platformio.ini:
//    [env:esp32c3_usb] / [env:esp32c3_ota]  -> -D BOARD_ESP32C3_MINI=1
//    [env:esp32_usb]   / [env:esp32_ota]     -> флага нет, старое железо
// ============================================================================
#if defined(BOARD_ESP32C3_MINI)

// --- ESP32-C3 SuperMini (модуль ESP32-C3-MINI-1U, 16 pin, 4 МБ flash) ---
// Доступны только GPIO 0-10, 20, 21. GPIO11-17 — флеш, 18/19 — USB.
// GPIO2/8/9 — strapping; 8 — синий LED, 9 — кнопка BOOT.
// Подробности и обоснование пинов: docs/esp32c3-supermini.md
#define BOARD_NAME "ESP32-C3 SuperMini"

#define ZC_PIN 6           // Пин детектора нуля сети (прерывание FALLING)
#define TRIAC_PIN 10       // Пин управления симистором (нужен внешний 10к на GND!)
#define ENC_A 1            // Пин A энкодера
#define ENC_B 0            // Пин B энкодера
#define ENC_BUTTON_PIN 2   // Пин кнопки энкодера (в прошивке пока не используется)
#define I2C_SDA 3          // OLED SDA
#define I2C_SCL 4          // OLED SCL

// Свой квадратурный декодер: у ESP32Encoder нет поддержки C3 (нет PCNT)
#include "encoder_c3.h"

#else

// --- ESP32 DevKit (прежняя проверенная конфигурация) ---
#define BOARD_NAME "ESP32 DevKit"

#define ZC_PIN 13          // Пин детектора нуля сети
#define TRIAC_PIN 12       // Пин управления симистором
#define ENC_A 16           // Пин A энкодера
#define ENC_B 17           // Пин B энкодера
#define ENC_BUTTON_PIN 19  // Пин кнопки энкодера
#define I2C_SDA 21         // OLED SDA
#define I2C_SCL 22         // OLED SCL

#include <ESP32Encoder.h>

#endif

// --- Дисплей (общее для обеих плат) ---
#define SCREEN_WIDTH 128   // Ширина OLED дисплея
#define SCREEN_HEIGHT 64   // Высота OLED дисплея
#define OLED_RESET -1      // Пин сброса дисплея (-1 если не используется)
#define SCREEN_ADDRESS 0x3C // I2C адрес OLED дисплея

// --- Версия прошивки ---
#define FIRMWARE_VERSION "1.2.0"
#define FIRMWARE_VERSION_NUM 120

// --- CSI-сенсор WifiMonitor (опционально) ---
#ifndef ENABLE_CSI
#define ENABLE_CSI 1  // Установите 0 для отключения CSI
#endif
#define CSI_NODE_NAME    "esp32-dimmer"    // Имя узла для WifiMonitor
#define CSI_SERVER_IP    "192.168.1.100"   // IP сервера WifiMonitor
#define CSI_SERVER_PORT  5555
#define CSI_MAX_HZ       50               // Максимальная частота отправки кадров

// --- Настраиваемые константы ---
// Полярность фронта ZC: модуль rbdimmer/RobotDyn 8A выдаёт импульс ВЫСОКОГО
// уровня (штатная библиотека модуля — GPIO_INTR_POSEDGE) => RISING;
// самодельный детектор с открытым коллектором => FALLING.
#if defined(BOARD_ESP32C3_MINI)
#define ZC_EDGE RISING          // C3 + модуль rbdimmer 8A
#else
#define ZC_EDGE FALLING         // ESP32 + прежний самодельный детектор
#endif
#define TRIAC_PULSE_US 100       // Длительность импульса поджига на PSM/DIM (мкс)
#define ZC_MIN_DELAY_US 100      // Минимальная задержка ZC -> поджиг (мкс)
#define SOFTSTART_MS 1500        // Длительность мягкого старта (мс)
#define ZC_MUTE_US 1200          // Окно глушения ZC после коммутации TRIAC (мкс)
#define ZC_LOST_TIMEOUT_MS 500   // Порог диагностики "потеря нуля сети" (мс)
#define ZC_RESCUE_INTERVAL_MS 1000 // Интервал раскрытия антидребезга при zcLost (мс)
#define ZC_AUTO_RESTART_MS 30000   // Авто-перезагрузка при потере ZC (мс, 0 = выкл)
#define MOTOR_MODE_MIN 7000      // Порог режима MOTOR (dimMin >= этого значения)
#define DIAG_LOG_INTERVAL_MS 30000 // Интервал диагностических записей в лог

#endif
