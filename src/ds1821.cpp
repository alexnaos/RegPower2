#include "ds1821.h"
#include "config.h"

#if defined(DS1821_PIN) && (DS1821_PIN >= 0)

// ---------------------------------------------------------------------------
//  1-Wire бит-бэнг. Слот ~60-70 мкс, прерывания выключаем только на слот.
//  Подтяжка 4.7 кОм на линии обязательна (программную не включаем).
// ---------------------------------------------------------------------------
static inline void owLow()     { pinMode(DS1821_PIN, OUTPUT); digitalWrite(DS1821_PIN, LOW); }
static inline void owRelease() { pinMode(DS1821_PIN, INPUT); }
static inline int  owLevel()   { return digitalRead(DS1821_PIN); }

static bool owReset() {
  owLow();
  delayMicroseconds(480);
  owRelease();
  delayMicroseconds(70);
  int presence = owLevel();
  delayMicroseconds(410);
  return presence == 0;
}

static void owWriteBit(uint8_t bit) {
  noInterrupts();
  owLow();
  if (bit) {
    delayMicroseconds(6);
    owRelease();
    delayMicroseconds(64);
  } else {
    delayMicroseconds(60);
    owRelease();
    delayMicroseconds(10);
  }
  interrupts();
}

static uint8_t owReadBit() {
  noInterrupts();
  owLow();
  delayMicroseconds(3);
  owRelease();
  delayMicroseconds(10);
  int v = owLevel();
  delayMicroseconds(53);
  interrupts();
  return v ? 1 : 0;
}

static void owWrite(uint8_t b) {
  for (int i = 0; i < 8; i++) {
    owWriteBit(b & 0x01);
    b >>= 1;
  }
}

static uint8_t owRead() {
  uint8_t r = 0;
  for (int i = 0; i < 8; i++) {
    r |= (uint8_t)(owReadBit() << i);
  }
  return r;
}

// ---------------------------------------------------------------------------
//  Команды DS1821 (даташит, стр. 10-11)
// ---------------------------------------------------------------------------
#define CMD_START_CONVERT   0xEE
#define CMD_STOP_CONVERT    0x22
#define CMD_READ_TEMP       0xAA
#define CMD_READ_CONFIG     0xAC
#define CMD_WRITE_CONFIG    0x0C
#define CMD_READ_COUNTER    0xA0
#define CMD_LOAD_COUNTER    0x41

#define CFG_1SHOT           0x01
#define CFG_POL             0x02
#define CFG_TR              0x04   // 1 = термостат, 0 = 1-Wire
#define CFG_NVB             0x20   // идёт запись в EEPROM
#define CFG_DONE            0x80

// ---------------------------------------------------------------------------
//  Состояние
// ---------------------------------------------------------------------------
static float s_value = NAN;
static bool s_valid = false;
static uint32_t s_errors = 0;
static unsigned long s_nextMs = 0;
static uint8_t s_state = 0;    // 0 = старт преобразования, 1 = чтение
static unsigned long s_lastWarnMs = 0;
static bool s_modeChecked = false;
static bool s_lineOk = false;
static bool s_isThermostat = false;
static uint8_t s_shownReads = 0;

static uint8_t readConfig() {
  if (!owReset()) {
    return 0xFF;
  }
  owWrite(CMD_READ_CONFIG);
  return owRead();
}

// Чтение температуры: 8-битное значение + дробная часть из счётчика.
// Возвращает NAN при ошибке.
static float readTemperature() {
  if (!owReset()) {
    return NAN;
  }
  owWrite(CMD_READ_TEMP);
  int8_t whole = (int8_t)owRead();   // 0..255 -> -128..127

  if (!owReset()) {
    return NAN;
  }
  owWrite(CMD_READ_COUNTER);
  uint16_t countRemain = ((uint16_t)owRead() << 8);
  countRemain |= owRead();

  if (!owReset()) {
    return NAN;
  }
  owWrite(CMD_LOAD_COUNTER);

  if (!owReset()) {
    return NAN;
  }
  owWrite(CMD_READ_COUNTER);
  uint16_t countPerC = ((uint16_t)owRead() << 8);
  countPerC |= owRead();

  if (countPerC == 0) {
    return NAN;
  }
  float t = whole + 0.5f - (float)countRemain / (float)countPerC;
  if (t < -55.0f || t > 125.0f) {
    return NAN;
  }
  return t;
}

void ds1821Begin() {
  pinMode(DS1821_PIN, INPUT);   // линию держит внешний резистор
  delay(5);
  int idle = digitalRead(DS1821_PIN);
  Serial.printf("[DS1821] 1-Wire на GPIO%d, линия в покое=%d (должна быть 1: резистор 4.7к на 3.3В)\n",
                DS1821_PIN, idle);
  s_lineOk = (idle == 1);
  s_state = 0;
  s_nextMs = millis() + 1000;
  s_modeChecked = false;
}

void ds1821Tick() {
  unsigned long now = millis();
  if ((long)(now - s_nextMs) < 0) {
    return;
  }

  // Однократная проверка режима: если чип в режиме термостата — по 1-Wire
  // он не ответит, и это надо явно сказать в лог.
  if (!s_modeChecked && s_lineOk) {
    s_modeChecked = true;
    uint8_t cfg = readConfig();
    if (cfg != 0xFF) {
      s_isThermostat = (cfg & CFG_TR) != 0;
      Serial.printf("[DS1821] config=0x%02X (%s, 1SHOT=%d, DONE=%d)\n", cfg,
                    s_isThermostat ? "ТЕРМОСТАТ!" : "1-Wire", (cfg & CFG_1SHOT) ? 1 : 0,
                    (cfg & CFG_DONE) ? 1 : 0);
      if (s_isThermostat) {
        // Пробуем вернуть в 1-Wire: пишем конфиг без бита T/R
        if (owReset()) {
          owWrite(CMD_WRITE_CONFIG);
          owWrite(cfg & ~CFG_TR);
          Serial.println(F("[DS1821] попытка выйти из режима термостата..."));
        }
      }
    }
  }

  if (s_state == 0) {
    if (owReset()) {
      owWrite(CMD_START_CONVERT);
      s_state = 1;
      s_nextMs = now + 1000;    // 8-битное преобразование: до 1 с
      return;
    }
    s_errors++;
    s_nextMs = now + 2000;
  } else {
    float t = readTemperature();
    if (!isnan(t)) {
      if (s_shownReads < 3) {
        s_shownReads++;
        Serial.printf("[DS1821] T=%.1fC\n", t);
      }
      s_value = t;
      s_valid = true;
    } else {
      s_errors++;
      s_valid = false;
    }
    s_state = 0;
    s_nextMs = now + 2000;
  }

  if (!s_valid && (now - s_lastWarnMs > 30000)) {
    s_lastWarnMs = now;
    Serial.printf("[DS1821] нет данных (ошибок %lu): %s\n", (unsigned long)s_errors, !s_lineOk ? "линия в нуле - нет резистора 4.7к / датчика / КЗ" : (s_isThermostat ? "чип в режиме термостата" : "датчик не отвечает - проверь DQ/питание"));
  }
}

bool ds1821Valid() { return s_valid; }
float ds1821Celsius() { return s_value; }
uint32_t ds1821Errors() { return s_errors; }

#else
// Датчик отключён в config.h
void ds1821Begin() {}
void ds1821Tick() {}
bool ds1821Valid() { return false; }
float ds1821Celsius() { return NAN; }
uint32_t ds1821Errors() { return 0; }
#endif
