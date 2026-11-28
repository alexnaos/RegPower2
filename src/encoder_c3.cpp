#include "encoder_c3.h"

#if defined(BOARD_ESP32C3_MINI)

#include "soc/gpio_reg.h" // GPIO_IN_REG: чтение обоих входов одним обращением
#include "soc/soc.h"      // REG_READ

ESP32Encoder *ESP32Encoder::encoders[1] = {nullptr};
puType ESP32Encoder::useInternalWeakPullResistors = puType::up;
uint32_t ESP32Encoder::isrServiceCpuCore = 0;

volatile int32_t ESP32Encoder::s_raw = 0;
volatile uint8_t ESP32Encoder::s_state = 0;
int8_t ESP32Encoder::s_a = -1;
int8_t ESP32Encoder::s_b = -1;

ESP32Encoder::ESP32Encoder(bool always_interrupt_, void *enc_isr_cb,
                           void *enc_isr_cb_data)
    : always_interrupt{always_interrupt_}
{
  (void)enc_isr_cb;
  (void)enc_isr_cb_data;
}

// ---------------------------------------------------------------------------
//  ISR: только регистры, никаких вызовов из flash — безопасно при любом
//  состоянии кэша (например, во время записи во flash при OTA/NVS).
//
//  state = (A << 1) | B.  Переходы по Грею: 0-1-3-2-0 (или наоборот).
//  Направление считается арифметикой, без таблицы в flash:
//      delta = (B_prev ^ A_cur) - (A_prev ^ B_cur)
//  Диагональные переходы (00->11, 10->01) дают 0 и игнорируются.
// ---------------------------------------------------------------------------
void IRAM_ATTR ESP32Encoder::isrHandler()
{
  const uint32_t in = REG_READ(GPIO_IN_REG);
  const uint8_t cur = (uint8_t)((((in >> s_a) & 1) << 1) | ((in >> s_b) & 1));
  const uint8_t prev = s_state;
  if (cur == prev)
  {
    return; // ложное срабатывание (фронт не изменил состояние)
  }
  // Знак согласован с attachHalfQuad() библиотеки ESP32Encoder (проверено
  // моделированием обоих направлений вращения): «плюс» — то же направление,
  // что давало +1 на ESP32. Иначе энкодер работал бы наоборот.
  const int8_t delta =
      (int8_t)(((prev & 1) ^ (cur >> 1)) - ((prev >> 1) ^ (cur & 1)));
  s_raw += delta;
  s_state = cur;
}

void ESP32Encoder::attachHalfQuad(int aPinNumber, int bPinNumber)
{
  detach();

  this->aPinNumber = aPinNumber;
  this->bPinNumber = bPinNumber;
  s_a = (int8_t)aPinNumber;
  s_b = (int8_t)bPinNumber;

  // Внутренняя подтяжка ~45 кОм. Внешние 10 кОм на 3.3 В желательны, но
  // не обязательны для ручного энкодера.
  pinMode(aPinNumber, INPUT_PULLUP);
  pinMode(bPinNumber, INPUT_PULLUP);

  s_raw = 0;
  s_state = (uint8_t)(((digitalRead(aPinNumber) & 1) << 1) |
                      (digitalRead(bPinNumber) & 1));

  attachInterrupt(digitalPinToInterrupt(aPinNumber), isrHandler, CHANGE);
  attachInterrupt(digitalPinToInterrupt(bPinNumber), isrHandler, CHANGE);

  encoders[0] = this;
  attached = true;
}

int64_t ESP32Encoder::getCount()
{
  // 32-битная выровненная переменная читается атомарно.
  // Делим на 2 — совместимость с attachHalfQuad() (см. комментарий в .h).
  return (int64_t)(s_raw / 2);
}

int64_t ESP32Encoder::clearCount()
{
  s_raw = 0;
  return 0;
}

void ESP32Encoder::setCount(int64_t value)
{
  s_raw = (int32_t)(value * 2);
}

void ESP32Encoder::detach()
{
  if (!attached)
  {
    return;
  }
  detachInterrupt(digitalPinToInterrupt(aPinNumber));
  detachInterrupt(digitalPinToInterrupt(bPinNumber));
  attached = false;
  if (encoders[0] == this)
  {
    encoders[0] = nullptr;
  }
}

#else

// На других платах используется штатная библиотека ESP32Encoder (lib_deps),
// этот файл должен оставаться пустым, чтобы не дублировать символы.
#include <Arduino.h>

#endif // BOARD_ESP32C3_MINI
