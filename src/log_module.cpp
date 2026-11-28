#include "log_module.h"
#include "csi_sensor.h"

// Кольцевой буфер
static LogEntry logBuffer[LOG_ENTRIES];
static int logHead = 0;       // куда пишем следующую запись
static int logCount = 0;      // сколько всего записей
static bool logInitialized = false;

void log_init() {
  logHead = 0;
  logCount = 0;
  logInitialized = true;
  Serial.println(F("[LOG] Log buffer initialized (300 entries)"));
}

void log_add(char event, int power, float freq, float temp, int delta, 
             unsigned long zcAcc, unsigned long zcRej, int dimVal) {
  if (!logInitialized) return;
  
  LogEntry *e = &logBuffer[logHead];
  e->timestamp = millis();
  e->power = power;
  e->freq = freq;
  e->temp = temp;
  e->delta = delta;
  e->zcAcc = zcAcc;
  e->zcRej = zcRej;
  e->dimVal = dimVal;
  e->event = event;

  // Снимок состояния диммера из глобальных переменных (config.h) —
  // делает лог самодостаточным для разбора без доступа к устройству
  e->zcLostFlag = zcLost ? 1 : 0;
  e->zcLostCnt = zcLostCount;
  e->armFailCnt = triacArmFailures;
  e->rescueCnt = zcRescueCount;
  e->fwVer = FIRMWARE_VERSION_NUM;
  e->csi = csiSensorActive() ? 1 : 0;
  
  logHead = (logHead + 1) % LOG_ENTRIES;
  if (logCount < LOG_ENTRIES) logCount++;
}

int log_get_count() {
  return (logCount < LOG_ENTRIES) ? logCount : LOG_ENTRIES;
}

LogEntry log_get(int index) {
  // index 0 = самая старая запись
  if (index < 0 || index >= logCount || logCount == 0) {
    LogEntry empty = {};
    return empty;
  }
  int oldest = logHead;
  if (logCount < LOG_ENTRIES) {
    oldest = 0; // буфер ещё не переполнен, записи идут с нуля
  }
  // При полном буфере (logCount == LOG_ENTRIES) самая старая запись
  // находится в logHead (позиция следующей записи), а не в 0. Раньше
  // всегда брали 0, из-за чего выгрузка CSV/JSON шла не в хронологическом
  // порядке: свежий "хвост" оказывался в начале файла. Это путало разбор
  // лога при диагностике (см. разбор инцидента 05.09.2026).
  int pos = (oldest + index) % LOG_ENTRIES;
  return logBuffer[pos];
}

String log_get_csv() {
  // Шапка CSV — отпечаток версии прошивки: старые сборки не имеют
  // колонок lost/lostCnt/armFail/rescue. Если в выгруженном файле их нет —
  // на устройстве работает не та прошивка, что в репозитории.
  String csv = "ts,event,power,freq,temp,delta,zcAcc,zcRej,dimVal,uptime,lost,lostCnt,armFail,rescue,fw,csi\n";
  int n = log_get_count();
  for (int i = 0; i < n; i++) {
    LogEntry e = log_get(i);
    csv += String(e.timestamp) + ",";
    csv += String(e.event) + ",";
    csv += String(e.power) + ",";
    csv += String(e.freq, 1) + ",";
    csv += String(e.temp, 1) + ",";
    csv += String(e.delta) + ",";
    csv += String(e.zcAcc) + ",";
    csv += String(e.zcRej) + ",";
    csv += String(e.dimVal) + ",";
    csv += String(e.timestamp / 1000) + ",";
    csv += String(e.zcLostFlag) + ",";
    csv += String(e.zcLostCnt) + ",";
    csv += String(e.armFailCnt) + ",";
    csv += String(e.rescueCnt) + ",";
    csv += String(e.fwVer) + "," + String(e.csi) + "\n";
  }
  return csv;
}

void log_clear() {
  logHead = 0;
  logCount = 0;
}

String log_get_json() {
  String json = "[";
  int n = log_get_count();
  for (int i = 0; i < n; i++) {
    LogEntry e = log_get(i);
    if (i > 0) json += ",";
    json += "{";
    json += "\"ts\":" + String(e.timestamp) + ",";
    json += "\"ev\":\"" + String(e.event) + "\",";
    json += "\"p\":" + String(e.power) + ",";
    json += "\"f\":" + String(e.freq, 1) + ",";
    json += "\"t\":" + String(e.temp, 1) + ",";
    json += "\"d\":" + String(e.delta) + ",";
    json += "\"za\":" + String(e.zcAcc) + ",";
    json += "\"zr\":" + String(e.zcRej) + ",";
    json += "\"dv\":" + String(e.dimVal) + ",";
    json += "\"lost\":" + String(e.zcLostFlag) + ",";
    json += "\"lostCnt\":" + String(e.zcLostCnt) + ",";
    json += "\"armFail\":" + String(e.armFailCnt) + ",";
    json += "\"rescue\":" + String(e.rescueCnt) + ",";
    json += "\"fw\":" + String(e.fwVer);
    json += "}";
  }
  json += "]";
  return json;
}