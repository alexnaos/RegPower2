#include "web_server.h"
#include "mqtt_module.h"
#include "log_module.h"
#include <WebServer.h>
#include <Update.h>
#include "esp_task_wdt.h"
#if ENABLE_CSI
#include "csi_sensor.h"
#include "ds1821.h"
#endif

WebServer server(80);

// Состояние OTA-загрузки
static size_t otaUploadSize = 0;

// ─── HTML/CSS/JS веб-интерфейса ───
const char PAGE_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="ru">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>ESP32 Диммер — Управление</title>
<style>
  *{box-sizing:border-box;margin:0;padding:0}
  body{font-family:'Segoe UI',system-ui,sans-serif;background:#0f1923;color:#e0e0e0;min-height:100vh;padding:16px}
  .container{max-width:480px;margin:0 auto}
  h1{text-align:center;font-size:1.4em;margin-bottom:16px;color:#4fc3f7}
  .card{background:#1a2733;border-radius:12px;padding:16px;margin-bottom:14px;border:1px solid #263545}
  .card-title{font-size:.85em;text-transform:uppercase;letter-spacing:1px;color:#78909c;margin-bottom:12px;border-bottom:1px solid #263545;padding-bottom:8px}
  .status-grid{display:grid;grid-template-columns:1fr 1fr;gap:10px}
  .stat-item{text-align:center;padding:10px;background:#14202a;border-radius:8px}
  .stat-value{font-size:1.8em;font-weight:700;color:#4fc3f7}
  .stat-label{font-size:.75em;color:#78909c;margin-top:4px}
  .slider-group{margin-top:8px}
  .slider-row{display:flex;align-items:center;gap:12px}
  .slider-val{font-size:2em;font-weight:700;min-width:60px;text-align:center;color:#ffb74d}
  input[type=range]{flex:1;-webkit-appearance:none;height:8px;border-radius:4px;background:#263545;outline:none}
  input[type=range]::-webkit-slider-thumb{-webkit-appearance:none;width:28px;height:28px;border-radius:50%;background:#ffb74d;cursor:pointer;box-shadow:0 2px 6px rgba(255,183,77,.4)}
  .btn-row{display:flex;gap:8px;margin-top:12px}
  .btn{flex:1;padding:10px;border:none;border-radius:8px;font-size:.95em;font-weight:600;cursor:pointer;transition:opacity .2s}
  .btn:active{opacity:.7}
  .btn-on{background:#4caf50;color:#fff}
  .btn-off{background:#f44336;color:#fff}
  .btn-preset{background:#37474f;color:#b0bec5}
  .input-row{display:flex;align-items:center;gap:10px;margin-bottom:8px}
  .input-row label{flex:1;font-size:.9em;color:#b0bec5}
  .input-row input[type=number]{width:90px;padding:6px 8px;border-radius:6px;border:1px solid #263545;background:#14202a;color:#e0e0e0;font-size:1em;text-align:center}
  .apply-btn{padding:8px 20px;border:none;border-radius:8px;background:#4fc3f7;color:#0f1923;font-weight:600;cursor:pointer;font-size:.9em}
  .apply-btn:hover{opacity:.85}
  .conn-status{text-align:center;font-size:.8em;margin-bottom:10px}
  .conn-ok{color:#4caf50}
  .conn-err{color:#f44336}
  .ota-box{border:2px dashed #37474f;border-radius:8px;padding:20px;text-align:center;transition:border-color .2s}
  .ota-box.dragover{border-color:#4fc3f7}
  .ota-box input[type=file]{display:none}
  .ota-label{font-size:.9em;color:#b0bec5;cursor:pointer;display:block;margin-bottom:8px}
  .ota-fname{font-size:.85em;color:#4fc3f7;min-height:1.2em;margin-bottom:8px}
  .ota-progress{width:100%;height:8px;background:#263545;border-radius:4px;overflow:hidden;margin:8px 0;display:none}
  .ota-bar{height:100%;background:#4fc3f7;width:0%;transition:width .3s}
  .ota-status{font-size:.8em;min-height:1.2em;margin-top:4px}
  .ota-ok{color:#4caf50}
  .ota-err{color:#f44336}
  .ota-wait{color:#ffb74d}
  .btn-ota{padding:10px 20px;border:none;border-radius:8px;background:#ff9800;color:#fff;font-size:.95em;font-weight:600;cursor:pointer;width:100%}
  .btn-ota:disabled{opacity:.4;cursor:not-allowed}
  @media(max-width:360px){.status-grid{grid-template-columns:1fr}}
</style>
</head>
<body>
<div class="container">
  <h1>&#9889; Диммер ESP32</h1>
  <div class="conn-status" id="connStatus"></div>

  <!-- Статус -->
  <div class="card">
    <div class="card-title">Состояние</div>
    <div class="status-grid">
      <div class="stat-item"><div class="stat-value" id="sPower">--</div><div class="stat-label">Мощность %</div></div>
      <div class="stat-item"><div class="stat-value" id="sState">--</div><div class="stat-label">Статус</div></div>
      <div class="stat-item"><div class="stat-value" id="sTemp">--</div><div class="stat-label">Температура °C</div></div>
      <div class="stat-item"><div class="stat-value" id="sFreq">--</div><div class="stat-label">Частота Гц</div></div>
    </div>
  </div>

  <!-- Регулировка -->
  <div class="card">
    <div class="card-title">Регулировка мощности</div>
    <div class="slider-group">
      <div class="slider-row">
        <span class="slider-val" id="slVal">0</span>
        <input type="range" id="slider" min="0" max="100" value="0">
      </div>
      <div class="btn-row">
        <button class="btn btn-on" onclick="setPower(100)">ВКЛ 100%</button>
        <button class="btn btn-off" onclick="setPower(0)">ВЫКЛ</button>
      </div>
      <div class="btn-row">
        <button class="btn btn-preset" onclick="setPower(25)">25%</button>
        <button class="btn btn-preset" onclick="setPower(50)">50%</button>
        <button class="btn btn-preset" onclick="setPower(75)">75%</button>
      </div>
    </div>
  </div>

  <!-- Калибровка -->
  <div class="card">
    <div class="card-title">Калибровка (мкс)</div>
    <div class="input-row">
      <label for="dimMin">Минимум (мкс):</label>
      <input type="number" id="dimMin" min="4000" max="9500" step="50" value="8000">
    </div>
    <div class="input-row">
      <label for="dimMax">Максимум (мкс):</label>
      <input type="number" id="dimMax" min="500" max="4000" step="50" value="1000">
    </div>
    <button class="apply-btn" onclick="applyCalibration()">Применить</button>
  </div>

  <!-- OTA Обновление -->
  <div class="card">
    <div class="card-title">&#128229; Обновление прошивки (OTA)</div>
    <div class="ota-box" id="otaBox">
      <input type="file" id="otaFile" accept=".bin">
      <label class="ota-label" for="otaFile">Нажмите или перетащите .bin файл сюда</label>
      <div class="ota-fname" id="otaFileName"></div>
      <div class="ota-progress" id="otaProgress"><div class="ota-bar" id="otaBar"></div></div>
      <div class="ota-status" id="otaStatus"></div>
      <button class="btn-ota" id="otaBtn" disabled onclick="startOTA()">Загрузить прошивку</button>
    </div>
  </div>

  <!-- Инфо -->
  <div class="card">
    <div class="card-title">Информация</div>
    <div class="input-row"><label>IP:</label><span id="iIp">--</span></div>
    <div class="input-row"><label>MAC роутера:</label><span id="iBssid">--</span></div>
    <div class="input-row"><label>Uptime:</label><span id="iUp">--</span></div>
    <div class="input-row"><label>Перезагрузок:</label><span id="iRestart">--</span></div>
    <div class="input-row"><label>Ноль сети (ZC):</label><span id="iZc">--</span></div>
    <div class="input-row"><label>Память (heap):</label><span id="iHeap">--</span></div>
    <div class="input-row"><label>Чип:</label><span id="iChip">--</span></div>
    <div class="input-row"><label>Прошивка:</label><span id="iBuild">--</span></div>
    <div class="input-row"><label>Слот OTA:</label><span id="iOta">--</span></div>
  <div style="margin-top:12px;text-align:center">
    <button class="btn btn-off" onclick="rebootDevice()" style="width:100%">🔄 Перезагрузить ESP32</button>
  </div>
</div>

  <!-- CSI-сенсор -->
  <div class="card">
    <div class="card-title">CSI-сенсор WifiMonitor</div>
    <div class="input-row"><label>Активен:</label><span id="iCsi">--</span></div>
    <div class="input-row"><label>Отправлено кадров:</label><span id="iCsiFrames">--</span></div>
    <div class="input-row"><label>Принято кадров:</label><span id="iCsiRx">--</span></div>
  </div>
</div>

<script>
const slider=document.getElementById('slider');
const slVal=document.getElementById('slVal');
let updating=false;
let calUpdating=false;

slider.oninput=function(){slVal.textContent=this.value};
slider.onchange=function(){sendPower(this.value)};

function sendPower(v){
  fetch('/api/power',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({power:parseInt(v)})});
}

function setPower(v){
  slider.value=v; slVal.textContent=v; sendPower(v);
}

function applyCalibration(){
  var min=parseInt(document.getElementById('dimMin').value);
  var max=parseInt(document.getElementById('dimMax').value);
  var btn=document.querySelector('.apply-btn');
  btn.textContent='Сохранение...';
  btn.disabled=true;
  fetch('/api/calibration',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({dimMin:min,dimMax:max})})
    .then(function(r){
      if(r.ok){
        btn.textContent='Сохранено!';
        setTimeout(function(){btn.textContent='Применить';btn.disabled=false;},2000);
      }else{
        btn.textContent='Ошибка!';
        setTimeout(function(){btn.textContent='Применить';btn.disabled=false;},2000);
      }
    })
    .catch(function(){
      btn.textContent='Ошибка сети';
      setTimeout(function(){btn.textContent='Применить';btn.disabled=false;},2000);
    });
}

function fmt(s){
  var d=Math.floor(s/86400),h=Math.floor((s%86400)/3600),m=Math.floor((s%3600)/60),sec=s%60;
  var r='';
  if(d)r+=d+'д ';
  if(h||d)r+=h+'ч ';
  if(m||h||d)r+=m+'м ';
  r+=sec+'с';
  return r;
}

// Панель CSI-сенсора. Важно: значение 0 — это корректное число («0 кадров»),
// а не «нет данных». Поэтому проверяем null/undefined, а не falsy-значение.
// Раньше здесь стояло d.csi_frames||'—', из-за чего 0 превращался в «—».
function updateCsiPanel(d){
  var st=d.csi_state;
  var actEl=document.getElementById('iCsi');
  var frEl=document.getElementById('iCsiFrames');
  var rxEl=document.getElementById('iCsiRx');
  if(!actEl||!frEl) return;

  var rx=(d.csi_rx===undefined||d.csi_rx===null)?null:d.csi_rx;
  var sent=(d.csi_frames===undefined||d.csi_frames===null)?null:d.csi_frames;

  function setRx(v){
    if(rxEl) rxEl.textContent=(v===null)?'—':v;
  }

  // Если сервер не прислал ни одного CSI-поля (старая прошивка) — честно
  // сообщаем, что состояние неизвестно, а не рисуем ложное «выключено».
  if(st===undefined || st===null){
    actEl.textContent='нет данных';
    actEl.style.color='#78909c';
    frEl.textContent=(sent===null)?'—':sent;
    setRx(null);
    return;
  }

  if(st==='active'){
    // CSI включён. Если с эфира ещё не пришло ни одного кадра — это
    // «включён, но трафика нет», а не «сломано».
    if((rx===0||rx===null) && (sent===0||sent===null)){
      actEl.textContent='активен (ожидание трафика)';
      actEl.style.color='#ffb74d';
    }else{
      actEl.textContent='активен';
      actEl.style.color='#4caf50';
    }
    frEl.textContent=(sent===null)?'—':sent;
    frEl.style.color='#e0e0e0';
    setRx(rx);
  }else if(st==='wifi-down'){
    actEl.textContent='нет Wi-Fi';
    actEl.style.color='#f44336';
    frEl.textContent='—';
    frEl.style.color='#78909c';
    setRx(rx);
  }else if(st==='error'){
    actEl.textContent='ошибка включения ('+(d.csi_err||0)+')';
    actEl.style.color='#f44336';
    frEl.textContent='—';
    frEl.style.color='#78909c';
    setRx(rx);
  }else{
    actEl.textContent='выключен';
    actEl.style.color='#78909c';
    frEl.textContent=(sent===null)?'—':sent;
    frEl.style.color='#e0e0e0';
    setRx(rx);
  }
}


function poll(){
  fetch('/api/status').then(function(r){return r.json()}).then(function(d){
    document.getElementById('connStatus').innerHTML='<span class="conn-ok">&#9679; Подключено</span>';
    document.getElementById('sPower').textContent=d.power;
    document.getElementById('sState').textContent=d.power>0?'ВКЛ':'ВЫКЛ';
    document.getElementById('sState').style.color=d.power>0?'#4caf50':'#f44336';
    document.getElementById('sTemp').textContent=d.temperature;
    document.getElementById('sFreq').textContent=d.frequency;
    document.getElementById('iIp').textContent=d.ip;
    document.getElementById('iBssid').textContent=d.bssid;
    document.getElementById('iUp').textContent=fmt(d.uptime);
    document.getElementById('iRestart').textContent=d.restartCount;
    var zcEl=document.getElementById('iZc');
    if(d.zc_lost){
      zcEl.textContent='⚠ ПОТЕРЯ! (событий: '+d.zc_lost_cnt+', аварийных: '+(d.zc_rescue||0)+')';
      zcEl.style.color='#f44336';
    }else{
      zcEl.textContent='ok (потерь: '+d.zc_lost_cnt+', аварийных: '+(d.zc_rescue||0)+')';
      zcEl.style.color='#4caf50';
    }
    document.getElementById('iHeap').textContent=Math.round(d.heap/1024)+' КБ';
    document.getElementById('iChip').textContent=d.chip;
    document.getElementById('iBuild').textContent=d.build||'— (старая прошивка без маркера)';
    document.getElementById('iOta').textContent=(d.part||'--')+' / '+(d.ota||'--');
    updateCsiPanel(d);
    if(!updating){
      updating=true;
      slider.value=d.power;
      slVal.textContent=d.power;
      updating=false;
    }
  }).catch(function(){
    document.getElementById('connStatus').innerHTML='<span class="conn-err">&#9679; Нет связи</span>';
  });
}

fetch('/api/status').then(function(r){return r.json()}).then(function(d){
  document.getElementById('dimMin').value=d.dimMin;
  document.getElementById('dimMax').value=d.dimMax;
});
poll();
setInterval(poll,2000);

// ─── Перезагрузка ───
function rebootDevice(){
  if(!confirm('Перезагрузить ESP32? Устройство будет недоступно ~30 секунд.'))return;
  fetch('/api/reboot',{method:'POST'})
    .then(function(r){return r.json()})
    .then(function(d){
      alert('ESP32 перезагружается...');
    })
    .catch(function(){
      alert('ESP32 перезагружается...');
    });
}

// ─── OTA ───
var otaFile=document.getElementById('otaFile');
var otaFileName=document.getElementById('otaFileName');
var otaProgress=document.getElementById('otaProgress');
var otaBar=document.getElementById('otaBar');
var otaStatus=document.getElementById('otaStatus');
var otaBtn=document.getElementById('otaBtn');
var otaBox=document.getElementById('otaBox');

otaFile.onchange=function(){
  if(this.files.length>0){
    otaFileName.textContent=this.files[0].name+' ('+Math.round(this.files[0].size/1024)+' КБ)';
    otaBtn.disabled=false;
    otaStatus.textContent='';
    otaProgress.style.display='none';
  }
};

otaBox.ondragover=function(e){e.preventDefault();this.classList.add('dragover')};
otaBox.ondragleave=function(){this.classList.remove('dragover')};
otaBox.ondrop=function(e){
  e.preventDefault();this.classList.remove('dragover');
  if(e.dataTransfer.files.length>0){
    otaFile.files=e.dataTransfer.files;
    otaFile.onchange();
  }
};

function startOTA(){
  var file=otaFile.files[0];
  if(!file)return;

  if(!confirm('Загрузить новую прошивку?\nУстройство перезагрузится после завершения.'))return;

  otaBtn.disabled=true;
  otaProgress.style.display='block';
  otaBar.style.width='0%';
  otaStatus.className='ota-wait';
  otaStatus.textContent='Загрузка...';

  var fd=new FormData();
  fd.append('firmware',file);

  var xhr=new XMLHttpRequest();
  xhr.open('POST','/api/ota',true);

  xhr.upload.onprogress=function(e){
    if(e.lengthComputable){
      var pct=Math.round(e.loaded/e.total*100);
      otaBar.style.width=pct+'%';
      otaStatus.textContent='Загрузка: '+pct+'%';
    }
  };

  xhr.onload=function(){
    if(xhr.status===200){
      otaStatus.className='ota-ok';
      otaStatus.textContent='Готово! Перезагрузка...';
      otaBar.style.width='100%';
      setTimeout(function(){location.reload()},8000);
    }else{
      otaStatus.className='ota-err';
      var resp='';
      try{resp=JSON.parse(xhr.responseText);resp=resp.error}catch(e){resp='Ошибка'}
      otaStatus.textContent='Ошибка: '+resp;
      otaBtn.disabled=false;
    }
  };

  xhr.onerror=function(){
    otaStatus.className='ota-err';
    otaStatus.textContent='Ошибка сети';
    otaBtn.disabled=false;
  };

  xhr.send(fd);
}
</script>
</body>
</html>
)rawliteral";

// ─── Обработчики HTTP ───

void handleRoot() {
  server.send_P(200, "text/html", PAGE_HTML);
}

void handleStatus() {
  String json = "{";
  json += "\"power\":" + String(targetPower) + ",";
  json += "\"temperature\":\"" + String(chipTemperature, 1) + "\",";
  json += "\"temp_ext\":";
  json += ds1821Valid() ? String(ds1821Celsius(), 1) : String("null");
  json += ",";
  json += "\"frequency\":\"" + String(networkFrequency, 1) + "\",";
  json += "\"dimMin\":" + String(dimMin) + ",";
  json += "\"dimMax\":" + String(dimMax) + ",";
  json += "\"uptime\":" + String(millis() / 1000) + ",";
  json += "\"restartCount\":" + String(restartCount) + ",";
  json += "\"zc_lost\":" + String(zcLost ? 1 : 0) + ",";
  json += "\"zc_lost_cnt\":" + String(zcLostCount) + ",";
  json += "\"zc_rescue\":" + String(zcRescueCount) + ",";
  json += "\"arm_fail\":" + String(triacArmFailures) + ",";
  json += "\"heap\":" + String(ESP.getFreeHeap()) + ",";
  json += "\"rst\":" + String(bootResetReason) + ",";
  json += "\"build\":\"" FIRMWARE_VERSION " | " __DATE__ " " __TIME__ "\",";
  json += "\"part\":\"" + otaPartitionLabel + "\",";
  json += "\"ota\":\"" + otaImageState + "\",";
  json += "\"ip\":\"" + WiFi.localIP().toString() + "\",\"bssid\":\"" + WiFi.BSSIDstr() + "\",";
  #if defined(ESP32)
    json += "\"chip\":\"" + String(ESP.getChipModel()) + " Rev." + String(ESP.getChipRevision()) + "\"";
  #else
    json += "\"chip\":\"N/A\"";
  #endif
  #if ENABLE_CSI
    json += ",\"csi_active\":" + String(csiSensorActive() ? 1 : 0);
    json += ",\"csi_frames\":" + String(csiSensorFramesSent());
    json += ",\"csi_rx\":" + String(csiSensorFramesReceived());
    json += ",\"csi_state\":\"" + String(csiSensorStateName()) + "\"";
    json += ",\"csi_err\":" + String(csiSensorLastError());
  #else
    // CSI выключен в этой прошивке — отдаём явное состояние, чтобы панель
    // не показывала «—» (неизвестно) вместо «выключено».
    json += ",\"csi_active\":0";
    json += ",\"csi_frames\":0";
    json += ",\"csi_rx\":0";
    json += ",\"csi_state\":\"off\"";
    json += ",\"csi_err\":0";
  #endif
  json += "}";
  server.send(200, "application/json", json);
}

void handleSetPower() {
  if (server.hasArg("plain") == false) {
    server.send(400, "application/json", "{\"error\":\"No body\"}");
    return;
  }

  String body = server.arg("plain");
  int idx = body.indexOf("\"power\"");
  if (idx < 0) {
    server.send(400, "application/json", "{\"error\":\"Missing power field\"}");
    return;
  }
  idx = body.indexOf(":", idx);
  if (idx < 0) {
    server.send(400, "application/json", "{\"error\":\"Parse error\"}");
    return;
  }
  int power = body.substring(idx + 1).toInt();
  if (power < 0 || power > 100) {
    server.send(400, "application/json", "{\"error\":\"Power must be 0-100\"}");
    return;
  }

  if (power > 0) {
    lastNonZeroPower = power;
  }

  targetPower = power;
  encoder.setCount(0);
  encoder.clearCount();
  lastEncoderPos = 0;
  recalculateDimValue();

  preferences.begin("dimmer", false);
  preferences.putInt("power", targetPower);
  preferences.end();

  // ЛОГ: установка мощности из веб-интерфейса
  log_add('W', targetPower, networkFrequency, chipTemperature, 0, 0, 0, dimValue);

  sendStateToHA();
  updateDisplay();

  server.send(200, "application/json", "{\"ok\":true,\"power\":" + String(targetPower) + "}");
}

void handleSetCalibration() {
  if (server.hasArg("plain") == false) {
    server.send(400, "application/json", "{\"error\":\"No body\"}");
    return;
  }

  String body = server.arg("plain");
  bool changed = false;
  
  Serial.printf("[CAL] Received body: %s\n", body.c_str());

  int idxMin = body.indexOf("\"dimMin\":");
  if (idxMin >= 0) {
    int start = idxMin + 9;
    while (start < body.length() && body.charAt(start) == ' ') start++;
    int end = start;
    while (end < body.length() && (body.charAt(end) >= '0' && body.charAt(end) <= '9')) end++;
    int v = body.substring(start, end).toInt();
    Serial.printf("[CAL] dimMin: idx=%d start=%d end=%d value=%d\n", idxMin, start, end, v);
    if (v >= 4000 && v <= 9500) {
      dimMin = v;
      changed = true;
    }
  }

  int idxMax = body.indexOf("\"dimMax\":");
  if (idxMax >= 0) {
    int start = idxMax + 9;
    while (start < body.length() && body.charAt(start) == ' ') start++;
    int end = start;
    while (end < body.length() && (body.charAt(end) >= '0' && body.charAt(end) <= '9')) end++;
    int v = body.substring(start, end).toInt();
    Serial.printf("[CAL] dimMax: idx=%d start=%d end=%d value=%d\n", idxMax, start, end, v);
    if (v >= 500 && v <= 4000) {
      dimMax = v;
      changed = true;
    }
  }

  Serial.printf("[CAL] changed=%d\n", changed);

  if (changed) {
    recalculateDimValue();
    preferences.begin("dimmer", false);
    preferences.putInt("dimMin", dimMin);
    preferences.putInt("dimMax", dimMax);
    preferences.end();
    sendStateToHA();
    server.send(200, "application/json",
      "{\"ok\":true,\"dimMin\":" + String(dimMin) + ",\"dimMax\":" + String(dimMax) + "}");
  } else {
    server.send(400, "application/json", "{\"error\":\"Invalid values\"}");
  }
}

// ─── OTA-загрузка через веб ───

void handleOtaUpload() {
  HTTPUpload &upload = server.upload();

  if (upload.status == UPLOAD_FILE_START) {
    Serial.printf("[OTA WEB] Start: %s\n", upload.filename.c_str());
    otaUploadSize = 0;

    // Отключаем watchdog на время OTA — запись может быть долгой
    esp_task_wdt_delete(NULL);
    Serial.println(F("[OTA WEB] Watchdog disabled for OTA"));

    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
      Update.printError(Serial);
    }
  }
  else if (upload.status == UPLOAD_FILE_WRITE) {
    if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
      Update.printError(Serial);
    }
    otaUploadSize += upload.currentSize;
    // Прогресс раз в 10% чтобы не спамить
    static int lastPct = -1;
    int pct = (otaUploadSize * 100) / 1137293; // приблизительный размер прошивки
    if (pct != lastPct) {
      Serial.printf("[OTA WEB] Progress: %u bytes (%d%%)\n", otaUploadSize, pct);
      lastPct = pct;
    }
  }
  else if (upload.status == UPLOAD_FILE_END) {
    if (Update.end(true)) {
      Serial.printf("\n[OTA WEB] Done! Total: %u bytes\n", otaUploadSize);
    } else {
      Update.printError(Serial);
    }
  }
  yield();
}

void handleOtaEnd() {
  if (Update.hasError()) {
    Serial.printf("[OTA WEB] Error: ");
    Update.printError(Serial);
    server.send(500, "application/json", "{\"error\":\"Update failed\"}");
  } else {
    server.send(200, "application/json", "{\"ok\":true,\"message\":\"Update complete, rebooting\"}");
    delay(500);
    ESP.restart();
  }
}

// ─── Лог ───
// Отдаётся потоком (sendContent) маленькими порциями: раньше вся страница
// собиралась в одну строку ~36 КБ в куче — фрагментация и риск падений.

static void logSendStart(const char* contentType, const char* firstChunk) {
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, contentType, "");
  if (firstChunk && firstChunk[0]) server.sendContent(firstChunk);
}

static void logSendChunk(const String &chunk) {
  if (chunk.length()) server.sendContent(chunk);
}

static void logSendEnd() {
  server.sendContent(""); // конец chunked-ответа
}

void handleLog() {
  String fmt = server.arg("format");
  int n = log_get_count();

  if (fmt == "csv") {
    logSendStart("text/csv",
      "ts,event,power,freq,temp,delta,zcAcc,zcRej,dimVal,uptime,lost,lostCnt,armFail,rescue,fw,csi\n");
    String buf;
    for (int i = 0; i < n; i++) {
      LogEntry e = log_get(i);
      buf += String(e.timestamp) + "," + String(e.event) + "," +
             String(e.power) + "," + String(e.freq, 1) + "," +
             String(e.temp, 1) + "," + String(e.delta) + "," +
             String(e.zcAcc) + "," + String(e.zcRej) + "," +
              String(e.dimVal) + "," + String(e.timestamp / 1000) + "," +
              String(e.zcLostFlag) + "," + String(e.zcLostCnt) + "," +
              String(e.armFailCnt) + "," + String(e.rescueCnt) + "," +
              String(e.fwVer) + "," + String(e.csi) + "\n";
      if (buf.length() > 1024) { logSendChunk(buf); buf = ""; }
    }
    logSendChunk(buf);
    logSendEnd();
    return;
  }

  if (fmt == "json") {
    logSendStart("application/json", "[");
    String buf;
    for (int i = 0; i < n; i++) {
      LogEntry e = log_get(i);
      if (i > 0) buf += ",";
      buf += "{\"ts\":" + String(e.timestamp) +
             ",\"ev\":\"" + String(e.event) + "\"" +
             ",\"p\":" + String(e.power) +
             ",\"f\":" + String(e.freq, 1) +
             ",\"t\":" + String(e.temp, 1) +
             ",\"d\":" + String(e.delta) +
             ",\"za\":" + String(e.zcAcc) +
             ",\"zr\":" + String(e.zcRej) +
             ",\"dv\":" + String(e.dimVal) + "}";
      if (buf.length() > 1024) { logSendChunk(buf); buf = ""; }
    }
    buf += "]";
    logSendChunk(buf);
    logSendEnd();
    return;
  }

  // По умолчанию HTML-страница с логом
  logSendStart("text/html; charset=utf-8",
    "<!DOCTYPE html><html><head><meta charset='UTF-8'>"
    "<title>Лог диммера</title>"
    "<style>body{font-family:monospace;background:#0f1923;color:#e0e0e0;padding:16px}"
    "table{width:100%;border-collapse:collapse;font-size:12px}"
    "th{background:#1a2733;padding:6px;text-align:left;color:#4fc3f7;position:sticky;top:0}"
    "td{padding:4px 6px;border-bottom:1px solid #263545}"
    "tr:hover{background:#1a2733}"
    ".evJ{color:#ff9800;font-weight:bold} .evP{color:#4caf50} .evE{color:#ffb74d} .evD{color:#78909c}"
    ".evZ{color:#f44336;font-weight:bold} .evR{color:#4caf50;font-weight:bold} .evM{color:#64b5f6} .evW{color:#ba68c8}"
    ".btn{display:inline-block;padding:8px 16px;margin:8px 4px;border-radius:6px;text-decoration:none;font-size:14px}"
    ".btn-dl{background:#ff9800;color:#fff} .btn-cl{background:#f44336;color:#fff} .btn-rf{background:#4fc3f7;color:#0f1923}"
    "h2{color:#4fc3f7}</style></head><body>"
    "<h2>📊 Лог работы диммера</h2>"
    "<div style='margin:8px 0'>"
    "<a href='/api/log?format=csv' class='btn btn-dl'>⬇ Скачать CSV</a> "
    "<a href='/api/log?format=json' class='btn btn-rf'>📋 JSON</a> "
    "<button class='btn btn-cl' onclick=\"fetch('/api/log',{method:'DELETE'}).then(()=>location.reload())\">🗑 Очистить</button>"
    "<button class='btn btn-rf' onclick='location.reload()'>🔄 Обновить</button>"
    "</div>"
    "<div style='font-size:12px;margin-bottom:8px;color:#78909c'>"
    "События: <span class='evZ'>Z=потеря нуля сети!</span> "
    "<span class='evR'>R=ZC восстановился</span> "
    "<span class='evJ'>J=скачок частоты</span> "
    "<span class='evP'>P=изм. мощности</span> "
    "<span class='evE'>E=энкодер</span> "
    "<span class='evM'>M=MQTT</span> "
    "<span class='evW'>W=веб</span> "
    "<span class='evD'>D=диагностика</span></div>"
    "<div style='overflow-x:auto'><table><tr>"
    "<th>#</th><th>Время,с</th><th>Событие</th><th>Мощн.%</th><th>Частота</th><th>Темп,C</th><th>Delta</th><th>ZC_acc</th><th>ZC_rej</th><th>dimVal</th><th>CSI</th>"
    "</tr>");

  String buf;
  for (int i = n-1; i >= 0; i--) { // от новых к старым
    LogEntry e = log_get(i);
    buf += "<tr><td>" + String(i) + "</td>" +
           "<td>" + String(e.timestamp / 1000) + "</td>" +
           "<td class='ev" + String(e.event) + "'>" + String(e.event) + "</td>" +
           "<td>" + String(e.power) + "</td>" +
           "<td>" + String(e.freq, 1) + "</td>" +
           "<td>" + String(e.temp, 1) + "</td>" +
           "<td>" + String(e.delta) + "</td>" +
           "<td>" + String(e.zcAcc) + "</td>" +
           "<td>" + String(e.zcRej) + "</td>" +
           "<td>" + String(e.dimVal) + "</td>" +
           "<td>" + String(e.csi) + "</td></tr>";
    if (buf.length() > 1024) { logSendChunk(buf); buf = ""; }
  }
  logSendChunk(buf);
  logSendChunk("</table></div></body></html>");
  logSendEnd();
}

void handleLogClear() {
  log_clear();
  server.send(200, "application/json", "{\"ok\":true}");
}

// ─── Обработчик перезагрузки ───

void handleReboot() {
  server.send(200, "application/json", "{\"ok\":true,\"message\":\"Rebooting...\"}");
  delay(100);
  reboot_esp32();
}

// Диагностика zero-cross «на месте»: уровень на пине, фактическое число фронтов
// за 1 секунду (опрос 10 кГц), счётчики ISR и состояние потери нуля.
// Позволяет без осциллографа понять, приходит ли сигнал вообще.
void handleZcDiag() {
  int level = digitalRead(ZC_PIN);
  uint32_t edges = 0;
  int prev = level;
  unsigned long t0 = millis();
  while (millis() - t0 < 1000) {
    int v = digitalRead(ZC_PIN);
    if (v != prev) {
      edges++;
      prev = v;
    }
    delayMicroseconds(100);
  }
  String json = "{";
  json += "\"pin\":" + String(ZC_PIN) + ",";
  json += "\"level\":" + String(level) + ",";
  json += "\"edges_1s\":" + String(edges) + ",";
  json += "\"isr_raw\":" + String(zeroCrossRawCount) + ",";
  json += "\"isr_acc\":" + String(zcAccepted) + ",";
  json += "\"lost\":" + String(zcLost ? 1 : 0) + ",";
  json += "\"rescue\":" + String(zcRescueCount) + ",";
  json += "\"freq\":" + String(networkFrequency, 1) + ",";

  // Поиск сигнала 100 Гц на других выводах (если Z-C воткнут не в тот разъём).
  // Пины читаем как есть, НЕ меняя pinMode: 0/1 — энкодер (pull-up), 2 — кнопка,
  // 5 — DS1821, 7/8/9/20/21 — свободные. Так ничего не ломаем.
  static const uint8_t scanPins[] = {0, 1, 2, 5, 7, 8, 9, 20, 21};
  json += "\"scan\":{";
  for (uint8_t i = 0; i < sizeof(scanPins); i++) {
    uint8_t p = scanPins[i];
    int pv = digitalRead(p);
    uint32_t e = 0;
    unsigned long s0 = millis();
    while (millis() - s0 < 300) {
      int v = digitalRead(p);
      if (v != pv) {
        e++;
        pv = v;
      }
      delayMicroseconds(100);
    }
    if (i) json += ",";
    json += "\"" + String(p) + "\":" + String(e);
  }
  json += "}";
  json += "}";
  server.send(200, "application/json", json);
}

// ─── Публичные функции модуля ───

void web_server_init() {
  server.on("/", HTTP_GET, handleRoot);
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/power", HTTP_POST, handleSetPower);
  server.on("/api/calibration", HTTP_POST, handleSetCalibration);
  server.on("/api/reboot", HTTP_POST, handleReboot);
  server.on("/api/zc", HTTP_GET, handleZcDiag);
  server.on("/api/log", HTTP_GET, handleLog);
  server.on("/api/log", HTTP_DELETE, handleLogClear);
  server.on("/api/ota", HTTP_POST, handleOtaEnd, handleOtaUpload);

  server.begin();
  Serial.println(F("[WEB] HTTP server started on port 80"));
}

void web_server_tick() {
  server.handleClient();
}
