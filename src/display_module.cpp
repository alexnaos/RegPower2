#include "display_module.h"
#include "ds1821.h"
//Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);

// Диагностика: если на штатных 3/4 ничего нет — ищем, к каким пинам реально
// подключён дисплей. SCL уверенно сидит на GPIO4 (там есть подтяжка модуля),
// поэтому перебираем все пины как SDA при SCL=4, и наоборот (если провода
// перепутаны местами).
static void i2cSweepOtherPins() {
  static const uint8_t candidates[] = {0, 1, 2, 3, 5, 6, 7, 8, 9, 10, 20, 21};
  Serial.println(F("[I2C] перебираю пары: SCL=GPIO4 + любой SDA, затем SDA=GPIO4 + любой SCL"));
  for (uint8_t pass = 0; pass < 2; pass++) {
    for (uint8_t i = 0; i < sizeof(candidates); i++) {
      uint8_t other = candidates[i];
      if (other == I2C_SDA || other == I2C_SCL) {
        continue;
      }
      uint8_t sda = (pass == 0) ? other : I2C_SDA;
      uint8_t scl = (pass == 0) ? I2C_SCL : other;
      Wire.end();
      if (!Wire.begin(sda, scl)) {
        continue;
      }
      Wire.setClock(100000);
      for (uint8_t a = 1; a < 127; a++) {
        Wire.beginTransmission(a);
        if (Wire.endTransmission() == 0) {
          Serial.printf("[I2C] !!! ОТВЕТ 0x%02X при SDA=GPIO%d SCL=GPIO%d\n", a, sda, scl);
        }
      }
      Wire.end();
    }
  }
  Wire.begin(I2C_SDA, I2C_SCL);
  Wire.setClock(400000);
  Serial.println(F("[I2C] вернулся на штатные 3/4"));
}

void display_init() {
  // Даем дисплею время на включение внутреннего контроллера
  delay(500); 

  // --- Диагностика шины ДО инициализации драйвера ---
  // На рабочем модуле SSD1306 линии SDA/SCL подтянуты к VCC резисторами
  // (обычно 10 кОм). Читаем их БЕЗ внутренних подтяжек: 1/1 — подтяжки модуля
  // на месте и контроллер под питанием; 0/0 или «плавает» — КЗ, мёртвый
  // модуль или не те пины.
  pinMode(I2C_SDA, INPUT);
  pinMode(I2C_SCL, INPUT);
  delay(5);
  int sdaLevel = digitalRead(I2C_SDA);
  int sclLevel = digitalRead(I2C_SCL);
  Serial.printf("[I2C] линии без подтяжек: SDA=%d SCL=%d (на рабочем модуле 1 1)\n",
                sdaLevel, sclLevel);

  // Более однозначный тест: внутренняя ПОДТЯЖКА ВНИЗ (~45 кОм). Внешние
  // 10 кОм модуля к 3.3 В дают ~2.7 В и читаются как 1; «висящая» линия
  // садится в 0. Так видно, есть ли на линии реальные подтяжки модуля.
  pinMode(I2C_SDA, INPUT_PULLDOWN);
  pinMode(I2C_SCL, INPUT_PULLDOWN);
  delay(5);
  Serial.printf("[I2C] тест подтяжек (внутр. вниз): SDA=%d SCL=%d (1 = подтяжка модуля есть)\n",
                digitalRead(I2C_SDA), digitalRead(I2C_SCL));
  pinMode(I2C_SDA, INPUT);
  pinMode(I2C_SCL, INPUT);

  // Ищем, на каком пине гребёнки вообще есть внешняя подтяжка (резистор
  // модуля дисплея). Так видно, куда физически попал провод SDA/SCL, даже
  // если он воткнут не в тот пин. GPIO8 (светодиод) и GPIO9 (BOOT) подтянуты
  // на самой плате — они будут в списке всегда.
  {
    static const uint8_t candidates[] = {0, 1, 2, 3, 5, 6, 7, 8, 9, 10, 20, 21};
    Serial.print(F("[I2C] внешняя подтяжка вверх найдена на пинах:"));
    for (uint8_t i = 0; i < sizeof(candidates); i++) {
      uint8_t pin = candidates[i];
      pinMode(pin, INPUT_PULLDOWN);
      delay(2);
      if (digitalRead(pin)) {
        Serial.printf(" GPIO%d", pin);
      }
      pinMode(pin, INPUT);
    }
    Serial.println(F("  (8 и 9 — свои, LED/BOOT)"));
  }
  // Тест самих пинов: выдаём HIGH и читаем обратно. Если пин цел и снаружи
  // нет КЗ — прочитается 1; 0 означает, что линию держит земля (КЗ/мёртвый
  // пин). 200 мкс — безопасно даже при КЗ (ток ограничен драйвером пина).
  pinMode(I2C_SDA, OUTPUT);
  digitalWrite(I2C_SDA, HIGH);
  pinMode(I2C_SCL, OUTPUT);
  digitalWrite(I2C_SCL, HIGH);
  delayMicroseconds(200);
  int sdaDrive = digitalRead(I2C_SDA);
  int sclDrive = digitalRead(I2C_SCL);
  pinMode(I2C_SDA, INPUT);
  pinMode(I2C_SCL, INPUT);
  Serial.printf("[I2C] пины как выход HIGH: SDA=%d SCL=%d (0 = КЗ на землю или мёртвый пин)\n",
                sdaDrive, sclDrive);

  // Пины I2C берутся из config.h: на ESP32 это 21/22, на ESP32-C3 — 3/4
  // (у C3 нет GPIO22, а стандартные для Arduino 8/9 заняты светодиодом и кнопкой BOOT).
  if (!Wire.begin(I2C_SDA, I2C_SCL)) {
    Serial.printf("[I2C] Wire.begin(%d,%d) FAILED\n", I2C_SDA, I2C_SCL);
  }
  // 400 кГц: обновление экрана быстрее, loopTask блокируется не на ~90 мс, а на ~25 мс
  Wire.setClock(400000);
  
  Serial.println("\n--- НАЧАЛО ПОЛНОГО СКАНИРОВАНИЯ ШИНЫ I2C ---");
  byte error, address;
  int nDevices = 0;

  for (address = 1; address < 127; address++) {
    Wire.beginTransmission(address);
    error = Wire.endTransmission();

    if (error == 0) {
      Serial.printf("[УСПЕХ] Устройство НАЙДЕНО по адресу: 0x%02X\n", address);
      nDevices++;
    } 
    else if (error == 4) {
      Serial.printf("[ОШИБКА] Неизвестная ошибка на адресе: 0x%02X\n", address);
    }
  }

  if (nDevices == 0) {
    Serial.println("[ВНИМАНИЕ] Шина пуста. Ни одного I2C устройства не обнаружено!");
  }
  Serial.println("--- КОНЕЦ СКАНИРОВАНИЯ ШИНЫ I2C ---\n");

  // Нет ни одного устройства на шине — дисплея нет. Adafruit_SSD1306::begin()
  // в этом случае всё равно возвращает true (он не проверяет ACK), и затем
  // updateDisplay() каждые 2 с сыплет ошибками i2c_master_transmit. Поэтому
  // при пустой шине экран просто не включаем.
  if (nDevices == 0) {
    displayReady = false;
    Serial.println("[OLED] Экран не найден — вывод на дисплей отключён.");
    i2cSweepOtherPins();
    return;
  }

  // Инициализация дисплея
  if (display.begin(SSD1306_SWITCHCAPVCC, SCREEN_ADDRESS)) {
    displayReady = true;
    display.clearDisplay();
    display.display();
    
    
    
    Serial.println("OLED Display initialized successfully.");
  } else {
    Serial.println("OLED Display initialization FAILED.");
  }
}

// Повторная попытка найти и инициализировать дисплей (горячее подключение).
// Вызывается из updateDisplay(), не чаще раза в 5 с. Без delay(500) — чтобы
// не тормозить loop(), когда экрана нет.
static void displayTick() {
  static unsigned long lastProbe = 0;
  static bool warned = false;
  if (millis() - lastProbe < 5000) return;
  lastProbe = millis();

  int found = -1;
  for (uint8_t a = 1; a < 127; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) { found = a; break; }
  }
  if (found < 0) {
    if (!warned) {
      Serial.println(F("[OLED] на шине никого — ищу раз в 5 с (проверь SDA/SCL/питание)"));
      warned = true;
    }
    return;
  }
  Serial.printf("[OLED] найден 0x%02X — инициализирую...\n", found);
  if (display.begin(SSD1306_SWITCHCAPVCC, SCREEN_ADDRESS)) {
    displayReady = true;
    display.clearDisplay();
    display.display();
    Serial.println("OLED Display initialized successfully (hot-plug).");
  } else {
    Serial.println("OLED Display initialization FAILED.");
  }
  warned = false;
}

void updateDisplay() {
  if (!displayReady) { displayTick(); return; }
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  
  // 1. Верхний статус-бар
  display.setTextSize(1);
  display.setCursor(0, 1);
  if (WiFi.status() == WL_CONNECTED) display.print(WiFi.localIP().toString());
  else display.print("WiFi: DISCONNECTED");
  display.setCursor(92, 1);
  display.printf("T:%.0fC", chipTemperature);
  display.drawFastHLine(0, 12, 128, SSD1306_WHITE);

  // 2. Центральный блок
  display.setTextSize(1);
    //display.print("TYPE:");
    // Б) Вывод автономного времени РОДНО ОДИНАКОВО ПО ЦЕНТРУ (X = 50)
  time_t now;
  struct tm timeinfo;
  if (getLocalTime(&timeinfo)) {
    //display.setCursor(50, 1);
    display.setCursor(4, 18);
    // Форматируем время в красивую строчку ЧЧ:ММ
    display.printf("%02d:%02d", timeinfo.tm_hour, timeinfo.tm_min);
  } else {
    display.setCursor(4, 18);
    display.print("--:--"); // Если интернет еще не успел подгрузить время
  }

  display.setCursor(4, 28);
  if (zcLost) {
    // Аварийная индикация: ноль сети потерян, диммер остановился
    display.print("ZC-LOSS!");
  } else if (dimMin >= 7000) {
    display.print("MOTOR");
  } else {
    display.print("LAMP");
  }  

  // СТРОЧКА ДЛЯ ВЫВОДА ЧАСТОТЫ НА ЭКРАН (разместим чуть ниже типа нагрузки):
  display.setCursor(4, 38);
  display.printf("%.1f Hz", networkFrequency);

  // Внешний датчик DS1821 — справа на той же строке (--.-C, если не найден)
  display.setCursor(78, 38);
  if (ds1821Valid()) {
    display.printf("%.1fC", ds1821Celsius());
  } else {
    display.print("--.-C");
  }

  // Вывод процентов мощности
  int xPos = 70; 
  if (targetPower >= 100) xPos = 58;
  else if (targetPower < 10) xPos = 88;

  display.setCursor(xPos, 18);
  display.setTextSize(3); 
  display.print(targetPower);
  display.setTextSize(1);
  display.setCursor(display.getCursorX() + 2, 18);
  display.print("%");

  // 3. Нижний прогресс-бар
  display.drawRect(4, 52, 120, 10, SSD1306_WHITE);
  int barWidth = map(targetPower, 0, 100, 0, 116);
  if (barWidth > 0) display.fillRect(6, 54, barWidth, 6, SSD1306_WHITE);

  display.display();
}
