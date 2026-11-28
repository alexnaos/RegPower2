#ifndef ENCODER_C3_H
#define ENCODER_C3_H

#if defined(BOARD_ESP32C3_MINI)

// ============================================================================
//  ESP32Encoder-совместимый квадратурный декодер для ESP32-C3.
//
//  Зачем: в ESP32-C3 НЕТ периферии PCNT (SOC_PCNT_SUPPORTED отсутствует),
//  поэтому библиотека madhephaestus/ESP32Encoder для C3 не компилируется —
//  её методы объявлены, но не определены (в .cpp остаётся только
//  #warning), и сборка падает на линковке. Здесь тот же минимальный API,
//  который использует проект.
//
//  Как считает: прерывание CHANGE на обоих выводах (A и B), таблица переходов
//  Грея. Дребезг механического энкодера даёт пары встречных переходов
//  (+1/-1), которые гасят друг друга и НЕ накапливаются в счётчике — это
//  заметно устойчивее простого счёта фронтов по A.
//
//  Совместимость: внутри счётчик считает 4 перехода на полный квадратурный
//  цикл, а getCount() возвращает половину — ровно столько же, сколько давал
//  attachHalfQuad() на ESP32. Поэтому логика main.cpp (`getCount() / 2`)
//  не меняется: чувствительность на детент остаётся прежней.
// ============================================================================

#include <Arduino.h>

enum class puType
{
  up,
  down,
  none
};

class ESP32Encoder
{
public:
  ESP32Encoder(bool always_interrupt = false, void *enc_isr_cb = nullptr,
               void *enc_isr_cb_data = nullptr);

  void attachHalfQuad(int aPinNumber, int bPinNumber);
  void attachFullQuad(int aPinNumber, int bPinNumber) { attachHalfQuad(aPinNumber, bPinNumber); }
  void attachSingleEdge(int aPinNumber, int bPinNumber) { attachHalfQuad(aPinNumber, bPinNumber); }

  int64_t getCount();
  int64_t clearCount();
  int64_t pauseCount() { return 0; }
  int64_t resumeCount() { return 0; }
  void setCount(int64_t value);
  void detach();
  bool isAttached() { return attached; }
  void setFilter(uint16_t value) { (void)value; } // фильтр не нужен: таблица переходов

  static ESP32Encoder *encoders[1];
  static puType useInternalWeakPullResistors;
  static uint32_t isrServiceCpuCore;

  bool always_interrupt;
  int aPinNumber = -1;
  int bPinNumber = -1;

private:
  static void IRAM_ATTR isrHandler();
  static volatile int32_t s_raw;   // счётчик в "полных" переходах (4 на цикл)
  static volatile uint8_t s_state; // предыдущее состояние (A<<1)|B
  static int8_t s_a;
  static int8_t s_b;
  bool attached = false;
};

#endif // BOARD_ESP32C3_MINI
#endif // ENCODER_C3_H
