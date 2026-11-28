#ifndef LOG_MODULE_H
#define LOG_MODULE_H

#include "config.h"

#define LOG_ENTRIES 300  // кольцевой буфер на 300 записей

typedef struct {
  unsigned long timestamp;  // millis() когда произошло событие
  int power;                // targetPower в этот момент
  float freq;               // частота сети
  float temp;               // температура чипа
  int delta;                // изменение энкодера
  unsigned long zcAcc;      // принято ZC за последние 2 сек
  unsigned long zcRej;      // отклонено ZC за последние 2 сек
  int dimVal;               // текущее значение dimValue
  char event;               // 'B'=boot, 'E'=encoder, 'M'=mqtt, 'W'=web, 'D'=diag, 'P'=power change
  int zcLostFlag;           // 1 = «потеря нуля сети» активна в момент записи
  unsigned long zcLostCnt;  // сколько раз фиксировалась потеря ZC
  unsigned long armFailCnt; // сбои запуска таймера TRIAC
  unsigned long rescueCnt;  // аварийные раскрытия антидребезга
  int fwVer;                // номер версии прошивки (FIRMWARE_VERSION_NUM)
  int csi;                  // режим CSI на момент записи (0/1)
} LogEntry;

void log_init();
void log_add(char event, int power, float freq, float temp, int delta, unsigned long zcAcc, unsigned long zcRej, int dimVal);
int log_get_count();
LogEntry log_get(int index);
String log_get_json();
String log_get_csv();
void log_clear();

#endif
