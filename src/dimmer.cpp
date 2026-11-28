#include "dimmer.h"
#include "esp_timer.h"

// =====================================================================
//  МЕХАНИКА ДИММЕРА (переработано после проблемы "вентилятор сам
//  останавливается через 2-3 часа"):
//
//  1. Прерывание ZC подключено ПОСТОЯННО (один attachInterrupt в init).
//     Раньше после каждого импульса TRIAC прерывание отсоединялось
//     (detachInterrupt) и присоединялось обратно через одноразовый
//     esp_timer. В IDF 5.x esp_timer_start_once() на УЖЕ запущенном
//     таймере возвращает ESP_ERR_INVALID_STATE и НЕ перезапускает его
//     (раньше код возврата игнорировался). Если задача esp_timer на
//     мгновение задерживалась (всплеск WiFi на Core 0, запись NVS...),
//     прерывание ZC оставалось отсоединённым НАВСЕГДА -> импульсы на
//     TRIAC прекращались -> вентилятор молча останавливался, при этом
//     веб/MQTT продолжали работать. Теперь вместо отключения прерываний
//     используется "окно глушения": ISR сам игнорирует фронты, попавшие
//     в интервал помехи после коммутации симистора.
//
//  2. Одноразовые esp_timer перезапускаются через esp_timer_restart()
//     с фолбэком на esp_timer_start_once() — сбой запуска таймера
//     больше не приводит к пропавшему полупериоду/остановке.
// =====================================================================

static esp_timer_handle_t triac_timer = NULL;

// Счётчики для отладки
volatile unsigned long zcAccepted = 0;
volatile unsigned long zcRejected = 0;
volatile unsigned long triacArmFailures = 0;
volatile unsigned long zcRescueCount = 0;   // принудительных "раскрытий" антидребезга при zcLost

// Диагностика потери ZC (обновляется из dimmerLoop на Core 0)
volatile bool zcLost = false;
volatile unsigned long zcLostCount = 0;
volatile unsigned long zcLastSeenMs = 0;

// Был ли принят хотя бы один ZC с момента старта. Нужно, чтобы авто-перезапуск
// при «потере нуля» не срабатывал на столе, где сигнал вообще не подключён.
static volatile bool zcEverSeen = false;

// Мягкий старт: до этого millis() подаём полную мощность (старт мотора)
volatile unsigned long softStartUntilMs = 0;

// ===== ФЛАГИ ДЛЯ ПЕРЕДАЧИ ДАННЫХ ИЗ ISR В ЗАДАЧУ =====
volatile bool zcDetected = false;
volatile unsigned long pendingZcTime = 0;

// ===== ОКНО ГЛУШЕНИЯ ZC ПОСЛЕ КОММУТАЦИИ =====
// 32-битный остаток esp_timer_get_time() (мкс). Сравнение через
// знаковую разность — корректно при переполнении 32 бит (~71.6 мин).
static volatile unsigned long zcMuteUntilUs = 0;

// Время последнего фронта для антидребезга (мкс по esp_timer)
static volatile unsigned long lastInterruptTime = 0;

// -------------------------------------------------
// Надёжный запуск однократного таймера.
// esp_timer_restart() перезаряжает УЖЕ заряженный таймер новым
// интервалом; если таймер не заряжен — esp_timer_start_once().
// -------------------------------------------------
static inline void IRAM_ATTR armOnce(esp_timer_handle_t t, uint64_t us) {
  if (t == NULL) {
    triacArmFailures++;
    return;
  }
  if (esp_timer_restart(t, us) != ESP_OK) {
    if (esp_timer_start_once(t, us) != ESP_OK) {
      triacArmFailures++;
    }
  }
}

// -------------------------------------------------
// Таймер включения TRIAC (однократный, контекст задачи esp_timer)
// Импульс TRIAC_PULSE_US на PSM/DIM, затем — окно глушения ZC на ZC_MUTE_US:
// помеха от коммутации нагрузки гасится в handleZeroCross().
// -------------------------------------------------
void IRAM_ATTR triacTimerCallback(void *arg) {
  // Окно глушения ZC открываем ДО импульса: помеха от коммутации начинается
  // в момент открытия симистора, а не после импульса. Раньше окно ставилось
  // после паузы на импульс — при 100 мкс это оставляло «дыру», в которую мог
  // пролезть ложный фронт от собственной коммутации.
  zcMuteUntilUs = (unsigned long)esp_timer_get_time() + ZC_MUTE_US;

  // Импульс на вход поджига модуля. 100 мкс (значение rbdimmerESP32) вместо
  // прежних 25 мкс: столько требует драйвер модуля rbdimmer/RobotDyn, и с
  // запасом хватает для открытия симистора на индуктивной нагрузке (мотор),
  // где ток в момент открытия близок к нулю.
  digitalWrite(TRIAC_PIN, HIGH);
  int64_t pulseEnd = esp_timer_get_time() + TRIAC_PULSE_US;
  while (esp_timer_get_time() < pulseEnd) {
    __asm__ __volatile__ ("nop");
  }
  digitalWrite(TRIAC_PIN, LOW);
}

// =================================================
// ИНИЦИАЛИЗАЦИЯ ДИММЕРА
// =================================================
void dimmer_init() {
  // Внутренняя подтяжка ZC безопасна для обоих вариантов (модуль rbdimmer
  // имеет собственный выходной ключ, самодельный детектор — открытый коллектор).
  pinMode(ZC_PIN, INPUT_PULLUP);
  pinMode(TRIAC_PIN, OUTPUT);
  digitalWrite(TRIAC_PIN, LOW);

  Serial.printf("[DIMMER] init: ZC_PIN=%d (edge %s) TRIAC_PIN=%d, pulse %d us\n",
                ZC_PIN, ZC_EDGE == RISING ? "RISING" : "FALLING",
                TRIAC_PIN, TRIAC_PULSE_US);

  esp_timer_create_args_t timer_args = {
    .callback = &triacTimerCallback,
    .arg = NULL,
    .name = "triac_timer"
  };
  esp_err_t err = esp_timer_create(&timer_args, &triac_timer);
  Serial.printf("[DIMMER] esp_timer_create: %s\n", err == ESP_OK ? "OK" : "FAIL");

  attachInterrupt(digitalPinToInterrupt(ZC_PIN), handleZeroCross, ZC_EDGE);
  Serial.println(F("[DIMMER] interrupt attached (permanent)"));

  // Точка отсчёта для диагностики потери ZC (иначе ложное срабатывание при старте)
  zcLastSeenMs = millis();
}

// =================================================
// ПЕРЕСЧЕТ ЗАДЕРЖКИ TRIAC ПО МОЩНОСТИ (+ мягкий старт)
// =================================================
void recalculateDimValue() {
  // Мягкий старт: при переходе 0 -> >0 в режиме MOTOR даём полную
  // мощность на SOFTSTART_MS — фазо-срезанное питание не всегда может
  // раскрутить остановившийся мотор (двигатель гудит и не стартует),
  // из-за этого перезапуск "не помогал" и приходилось снимать питание.
  static int prevPower = 0;
  if (targetPower > 0 && prevPower == 0 && dimMin >= MOTOR_MODE_MIN && SOFTSTART_MS > 0) {
    softStartUntilMs = millis() + SOFTSTART_MS;
    Serial.printf("[DIMMER] Soft start: full power for %d ms (target=%d%%)\n", SOFTSTART_MS, targetPower);
  }
  prevPower = targetPower;

  dimValue = map(targetPower, 0, 100, dimMin, dimMax);
  if (dimValue > dimMin) dimValue = dimMin;
  if (dimValue < dimMax) dimValue = dimMax;
}

// =================================================
// ОБРАБОТЧИК ПРЕРЫВАНИЯ ZERO-CROSS (IRAM)
// =================================================
void IRAM_ATTR handleZeroCross() {
  zeroCrossRawCount++;
  unsigned long currentTime = (unsigned long)esp_timer_get_time();

  // 1) Окно глушения после коммутации TRIAC: ложный фронт от помехи.
  //    Прерывание больше никогда не отключается — фильтруем здесь.
  if ((long)(currentTime - zcMuteUntilUs) < 0) {
    zcRejected++;
    return;
  }

  // Антидребезг: игнорируем фронты ближе 9000 мкс от последнего ПРИНЯТОГО
  // ZC. Полуволна 50 Гц = 10000 мкс, поэтому окно 9000 мкс пропускает
  // только 1 фронт за полуволну (100 ZC/с для 50 Гц). Беззнаковое
  // сравнение корректно и при переполнении 32 бит.
  //
  // ВАЖНО (фикс 05.09.2026, "выставил мощность — диммер не запустился"):
  // при отклонении lastInterruptTime НЕ сдвигается. Раньше окно
  // сдвигалось на каждом отброшенном фронте, и помехи с периодом <9000
  // мкс (звон ZC-детектора, сетевые искажения 100 Гц от соседних
  // приборов) бесконечно "оттягивали" окно от настоящих переходов через
  // ноль: все ~100 ZC/с отбрасывались (zcAcc=0 при zcRej~200/с), это
  // держалось минутами — ISR жив, а диммер слеп. Лог 05.09: эпизоды на
  // uptime 21300с (сам восстановился) и 27940с (как раз перед
  // попыткой включения на 40%).
  if (currentTime - lastInterruptTime < 9000) {
    zcRejected++;
    return;
  }
  lastInterruptTime = currentTime;

  // Считаем принятые ZC прямо в ISR: частота и диагностика не должны
  // теряться, если dimmerLoop (Core 0) не успел забрать флаг между двумя
  // переходами через ноль (шум/нагрузка, WiFi на Core 0).
  zeroCrossCount++;
  zcAccepted++;
  zcEverSeen = true;

  // Сохраняем время ZC для задачи (триак)
  pendingZcTime = currentTime;
  zcDetected = true;
}

// =================================================
// ОСНОВНАЯ ЛОГИКА ДИММЕРА (вызывается из dimmerWorker на Core 0)
// =================================================
void dimmerLoop() {
  unsigned long nowMs = millis();

  // Контроль потери нуля сети: при включённой нагрузке ZC должен
  // приходить каждые 10 мс. Пропал — фиксируем событие для лога/MQTT
  // (импульсы на TRIAC при этом прекращаются сами: нет опорной точки).
  if (targetPower > 0 && !zcLost &&
      (nowMs - zcLastSeenMs > ZC_LOST_TIMEOUT_MS)) {
    zcLost = true;
    zcLostCount++;
  }

  // Предохранитель: нагрузка включена, ZC потерян, но ISR жив (фронты
  // продолжают приходить и отклоняться). Раз в ZC_RESCUE_INTERVAL_MS
  // принудительно открываем антидребезг — следующий фронт будет принят.
  // После фикса самоблокировки в ISR (см. handleZeroCross) такое
  // состояние почти невозможно, но защита дешевая: восстановление за
  // ~1 с вместо минут "слепоты". 32-битная запись атомарна на ESP32.
  static unsigned long lastZcRescueMs = 0;
  if (targetPower > 0 && zcLost &&
      (nowMs - lastZcRescueMs > ZC_RESCUE_INTERVAL_MS)) {
    lastZcRescueMs = nowMs;
    zcRescueCount++;
    lastInterruptTime = 0;
    zcMuteUntilUs = 0;  // страховка от теоретически «залипшего» окна глушения
    Serial.printf("[ZC] rescue #%lu: ZC lost while ISR alive — reopen anti-debounce window\n",
                  zcRescueCount);
  }

#if ZC_AUTO_RESTART_MS > 0
  // Последний рубеж самовосстановления: если под нагрузкой ноль сети не
  // восстановился за ZC_AUTO_RESTART_MS (принудительное раскрытие антидребезга
  // каждую секунду уже не помогло) — перезагружаемся сами. После рестарта
  // dimmer_init() заново подключает прерывание и пересоздаёт таймер TRIAC,
  // мощность восстанавливается из NVS с мягким стартом — то, что раньше
  // приходилось делать руками. Причина сброса будет SW_RESET (видна в
  // /api/status «rst» и в [DIAG]), счётчик «Перезагрузок» вырастет.
  //
  // ВАЖНО (29.11.2026): перезапускаемся ТОЛЬКО если ZC хоть раз был принят.
  // Иначе на столе без подключённого модуля диммера (или при обрыве) плата
  // уходит в бесконечный ребут каждые 30 с: экран гаснет, Wi-Fi/MQTT падают.
  // Если сигнала не было ни разу — перезагрузка ничего не изменит.
  if (targetPower > 0 && zcLost && zcEverSeen &&
      (nowMs - zcLastSeenMs > ZC_AUTO_RESTART_MS)) {
    Serial.printf("[ZC] no zero-cross for >%d ms under load — auto-restart for recovery\n",
                  (int)ZC_AUTO_RESTART_MS);
    Serial.flush();
    ESP.restart();
  }
#endif

  // Предохранитель от самоблокировки антидребезга при power=0: если ZC не
  // принимались более 100 мс — сбрасываем окно, чтобы следующий фронт
  // прошёл (иначе частота остаётся 0).
  if (targetPower <= 0 && (nowMs - zcLastSeenMs > 100)) {
    lastInterruptTime = 0;
    zcMuteUntilUs = 0;
  }

  if (!zcDetected) return;

  // Атомарно забираем данные: момент фронта ZC (мкс по esp_timer) и сбрасываем флаг
  unsigned long zcTimeUs = pendingZcTime;
  zcDetected = false;

  // Принимаем ZC (счётчики частоты/диагностики уже инкрементированы в ISR)
  zcLastSeenMs = nowMs;
  if (zcLost) zcLost = false;  // ZC вернулся

  // Если мощность = 0, TRIAC не включаем (нагрузка выключена)
  if (targetPower <= 0) {
    return;
  }

  // Определяем задержку для TRIAC
  int delayUs;
  if (nowMs < softStartUntilMs) {
    // Мягкий старт: полная мощность, чтобы мотор гарантированно стартовал
    delayUs = ZC_MIN_DELAY_US;
  } else if (targetPower >= 100) {
    // 100%: открываем с минимально допустимой задержкой
    delayUs = ZC_MIN_DELAY_US;
  } else {
    // 1-99%: задержка из калибровки
    delayUs = (dimValue < ZC_MIN_DELAY_US) ? ZC_MIN_DELAY_US : dimValue;
  }

  // Запускаем таймер TRIAC на нужную задержку (с перезарядкой, см. armOnce).
  //
  // ВАЖНО (порт на ESP32-C3, 27.11.2026): задержка считается от РЕАЛЬНОГО
  // момента перехода через ноль (zcTimeUs снят в ISR), а не от момента, когда
  // проснулась задача. На ESP32 задача диммера жила на отдельном ядре, а на
  // C3 ядро одно: Wi-Fi, обновление OLED (до 25 мс), запись NVS задерживают
  // пробуждение задачи на 0..1 мс — это до 10% полуволны 50 Гц. Раньше
  // таймер взводился от момента пробуждения, и угол открытия симистора всегда
  // «уезжал» на эту задержку (мощность занижалась и дрожала).
  // Знаковая разность корректна и при переполнении 32-битного счётчика мкс.
  long lateUs = (long)((unsigned long)esp_timer_get_time() - zcTimeUs);
  long remainUs = (long)delayUs - lateUs;
  if (remainUs < ZC_MIN_DELAY_US) remainUs = ZC_MIN_DELAY_US; // уже опоздали — открываем немедленно
  armOnce(triac_timer, (uint64_t)remainUs);
}