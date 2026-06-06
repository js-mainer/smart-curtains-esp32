#include <WiFi.h>
#include <WebServer.h>
#include <WebSocketsServer.h>
#include <ArduinoJson.h>
#include <Bonezegei_DHT22.h>
#include <EEPROM.h>
#include <vector>

// ========== ПИНЫ ==========
#define STEP_PIN     13
#define DIR_PIN      14
#define ENABLE_PIN   27
#define PHOTO_PIN    34
#define DHT_PIN      15

// ========== WI-FI ==========
const char* ssid     = "Telplus46";
const char* password = "27846300";

// ========== НАСТРОЙКИ ==========
const int STEP_DELAY_US = 2000;
const int STEPS_MAX = 5000;
const int EEPROM_SIZE = 4096;
const int SCENARIO_START_ADDR = 100;
const int POSITION_SAVE_ADDR = 50;   // <-- была пропущена эта константа

// ========== СТРУКТУРА СЦЕНАРИЯ ==========
struct Scenario {
    bool enabled;
    String triggerType;    // "light", "time", "temperature", "humidity"
    String condition;      // "dark", "light", "bright", ">", "<", "=="
    int value;             // пороговое значение
    String action;         // "open", "close", "stop", "move_to"
    int actionValue;       // для move_to (0-100)
    int triggerHour;       // для time
    int triggerMinute;     // для time
    unsigned long lastTrigger; // для кулдауна
};

std::vector<Scenario> scenarios;

// ========== ХРАНЕНИЕ СЦЕНАРИЕВ ==========
class ScenarioStorage {
public:
    void saveScenarios() {
        EEPROM.begin(EEPROM_SIZE);
        int addr = SCENARIO_START_ADDR;
        EEPROM.write(addr, scenarios.size());
        addr++;
        
        for (auto& s : scenarios) {
            EEPROM.write(addr, s.enabled ? 1 : 0); addr++;
            
            for (int i = 0; i < s.triggerType.length(); i++) {
                EEPROM.write(addr, s.triggerType[i]); addr++;
            }
            EEPROM.write(addr, 0); addr++;
            
            for (int i = 0; i < s.condition.length(); i++) {
                EEPROM.write(addr, s.condition[i]); addr++;
            }
            EEPROM.write(addr, 0); addr++;
            
            EEPROM.write(addr, s.value >> 8); addr++;
            EEPROM.write(addr, s.value & 0xFF); addr++;
            
            for (int i = 0; i < s.action.length(); i++) {
                EEPROM.write(addr, s.action[i]); addr++;
            }
            EEPROM.write(addr, 0); addr++;
            
            EEPROM.write(addr, s.actionValue >> 8); addr++;
            EEPROM.write(addr, s.actionValue & 0xFF); addr++;
            
            EEPROM.write(addr, s.triggerHour); addr++;
            EEPROM.write(addr, s.triggerMinute); addr++;
            EEPROM.write(addr, (s.lastTrigger >> 24) & 0xFF); addr++;
            EEPROM.write(addr, (s.lastTrigger >> 16) & 0xFF); addr++;
            EEPROM.write(addr, (s.lastTrigger >> 8) & 0xFF); addr++;
            EEPROM.write(addr, s.lastTrigger & 0xFF); addr++;
        }
        EEPROM.commit();
        EEPROM.end();
    }
    
    void loadScenarios() {
        scenarios.clear();
        EEPROM.begin(EEPROM_SIZE);
        int addr = SCENARIO_START_ADDR;
        int count = EEPROM.read(addr);
        addr++;
        
        for (int i = 0; i < count && i < 20; i++) {
            Scenario s;
            s.enabled = (EEPROM.read(addr) == 1); addr++;
            
            s.triggerType = "";
            while (true) {
                char c = EEPROM.read(addr); addr++;
                if (c == 0) break;
                s.triggerType += c;
            }
            
            s.condition = "";
            while (true) {
                char c = EEPROM.read(addr); addr++;
                if (c == 0) break;
                s.condition += c;
            }
            
            s.value = (EEPROM.read(addr) << 8) | EEPROM.read(addr+1);
            addr += 2;
            
            s.action = "";
            while (true) {
                char c = EEPROM.read(addr); addr++;
                if (c == 0) break;
                s.action += c;
            }
            
            s.actionValue = (EEPROM.read(addr) << 8) | EEPROM.read(addr+1);
            addr += 2;
            
            s.triggerHour = EEPROM.read(addr); addr++;
            s.triggerMinute = EEPROM.read(addr); addr++;
            
            s.lastTrigger = ((unsigned long)EEPROM.read(addr) << 24) |
                           ((unsigned long)EEPROM.read(addr+1) << 16) |
                           ((unsigned long)EEPROM.read(addr+2) << 8) |
                           EEPROM.read(addr+3);
            addr += 4;
            
            scenarios.push_back(s);
        }
        EEPROM.end();
    }
};

// ========== DHT22 ==========
class DHT22Sensor {
    Bonezegei_DHT22 dht;
    float temp = 20.0, hum = 50.0;
    unsigned long lastRead = 0;
public:
    DHT22Sensor(uint8_t pin) : dht(pin) {}
    void begin() { dht.begin(); }
    void update() {
        if (millis() - lastRead >= 2000 && dht.getData()) {
            temp = dht.getTemperature();
            hum = dht.getHumidity();
            lastRead = millis();
        }
    }
    float getTemp() { return temp; }
    float getHum() { return hum; }
};

// ========== ДАТЧИК СВЕТА ==========
class LightSensor {
private:
    int readings[10];
    int idx = 0, total = 0;
    bool init = false;
    
    int readRaw() {
        uint32_t sum = 0;
        for (int i = 0; i < 16; i++) sum += analogRead(PHOTO_PIN);
        return sum / 16;
    }
    
public:
    int getValue() {
        int raw = readRaw();
        if (!init) {
            for (int i = 0; i < 10; i++) readings[i] = raw;
            total = raw * 10;
            init = true;
        }
        total -= readings[idx];
        readings[idx] = raw;
        total += readings[idx];
        idx = (idx + 1) % 10;
        return total / 10;
    }
    
    String getCondition() {
        int v = getValue();
        if (v < 1500) return "dark";
        if (v > 3500) return "bright";
        if (v > 2200) return "light";
        return "normal";
    }
};

// ========== ШТОРЫ ==========
class Curtains {
private:
    int stepCount = 0;
    int targetPosition = 0;
    bool isMoving = false;
    bool isClosing = false;
    unsigned long lastStepTime = 0;
    const int totalSteps = STEPS_MAX;
    
    void savePosition() {
        EEPROM.begin(EEPROM_SIZE);
        EEPROM.write(POSITION_SAVE_ADDR, stepCount & 0xFF);
        EEPROM.write(POSITION_SAVE_ADDR + 1, (stepCount >> 8) & 0xFF);
        EEPROM.commit();
        EEPROM.end();
    }
    
    void loadPosition() {
        EEPROM.begin(EEPROM_SIZE);
        int savedPos = EEPROM.read(POSITION_SAVE_ADDR);
        savedPos |= EEPROM.read(POSITION_SAVE_ADDR + 1) << 8;
        stepCount = (savedPos >= 0 && savedPos <= totalSteps) ? savedPos : totalSteps;
        EEPROM.end();
    }
    
public:
    Curtains() {
        pinMode(STEP_PIN, OUTPUT);
        pinMode(DIR_PIN, OUTPUT);
        pinMode(ENABLE_PIN, OUTPUT);
        digitalWrite(STEP_PIN, LOW);
        digitalWrite(ENABLE_PIN, HIGH);
        loadPosition();
    }
    
    void enable() { digitalWrite(ENABLE_PIN, LOW); }
    void disable() { digitalWrite(ENABLE_PIN, HIGH); isMoving = false; }
    
    void open() {
        if (getPosition() == 100) return;
        startMovement(100);
    }
    
    void close() {
        if (getPosition() == 0) return;
        startMovement(0);
    }
    
    void stop() {
        if (isMoving) {
            isMoving = false;
            disable();
            savePosition();
        }
    }
    
    void moveTo(int percent) {
        if (isMoving) stop();
        startMovement(percent);
    }
    
    void startMovement(int targetPercent) {
        if (isMoving) stop();
        targetPercent = constrain(targetPercent, 0, 100);
        int currentPercent = getPosition();
        if (currentPercent == targetPercent) return;
        
        targetPosition = targetPercent;
        isMoving = true;
        isClosing = (targetPercent < currentPercent);
        digitalWrite(DIR_PIN, isClosing ? LOW : HIGH);
        enable();
        lastStepTime = micros();
    }
    
    void update() {
        if (!isMoving) return;
        
        if (micros() - lastStepTime >= STEP_DELAY_US) {
            digitalWrite(STEP_PIN, HIGH);
            delayMicroseconds(10);
            digitalWrite(STEP_PIN, LOW);
            
            if (isClosing) stepCount--;
            else stepCount++;
            stepCount = constrain(stepCount, 0, totalSteps);
            lastStepTime = micros();
        }
        
        int currentPercent = getPosition();
        if ((isClosing && currentPercent <= targetPosition) ||
            (!isClosing && currentPercent >= targetPosition)) {
            stop();
        }
    }
    
    int getPosition() { return (stepCount * 100) / totalSteps; }
    bool isMovingNow() { return isMoving; }
    
    String getStatus() {
        if (isMoving) return isClosing ? "CLOSING" : "OPENING";
        char buf[16]; sprintf(buf, "%d%%", getPosition());
        return String(buf);
    }
    
    String getIcon() {
        int pos = getPosition();
        if (pos > 80) return "Window|Sun";
        if (pos < 20) return "Window|Moon";
        return "Window|Cloud";
    }
};

// ========== ДВИЖОК СЦЕНАРИЕВ ==========
class ScenarioEngine {
private:
    LightSensor* light;
    DHT22Sensor* dht;
    Curtains* curtains;
    unsigned long lastCheck = 0;
    
    bool checkCondition(Scenario& s, int lightValue, float temp, float hum, int hour, int minute) {
        if (s.triggerType == "light") {
            String cond = light->getCondition();
            if (s.condition == "dark" && cond == "dark") return true;
            if (s.condition == "light" && cond == "light") return true;
            if (s.condition == "bright" && cond == "bright") return true;
        }
        else if (s.triggerType == "temperature") {
            if (s.condition == ">" && temp > s.value) return true;
            if (s.condition == "<" && temp < s.value) return true;
            if (s.condition == "==" && abs(temp - s.value) < 1) return true;
        }
        else if (s.triggerType == "humidity") {
            if (s.condition == ">" && hum > s.value) return true;
            if (s.condition == "<" && hum < s.value) return true;
        }
        else if (s.triggerType == "time") {
            if (hour == s.triggerHour && minute == s.triggerMinute) return true;
        }
        return false;
    }
    
    void executeAction(Scenario& s) {
        if (s.action == "open") curtains->open();
        else if (s.action == "close") curtains->close();
        else if (s.action == "stop") curtains->stop();
        else if (s.action == "move_to") curtains->moveTo(s.actionValue);
        s.lastTrigger = millis();
    }
    
public:
    ScenarioEngine(LightSensor* l, DHT22Sensor* d, Curtains* c) 
        : light(l), dht(d), curtains(c) {}
    
    void update() {
        if (millis() - lastCheck < 1000) return;
        lastCheck = millis();
        
        int lightValue = light->getValue();
        float temp = dht->getTemp();
        float hum = dht->getHum();
        
        // Для времени нужен NTP, пока заглушка
        static int hour = 12, minute = 0;
        
        for (auto& s : scenarios) {
            if (!s.enabled) continue;
            if (millis() - s.lastTrigger < 30000) continue;
            
            if (checkCondition(s, lightValue, temp, hum, hour, minute)) {
                executeAction(s);
            }
        }
    }
};

// ========== ГЛОБАЛЬНЫЕ ОБЪЕКТЫ ==========
LightSensor lightSensor;
Curtains curtains;
DHT22Sensor dhtSensor(DHT_PIN);
ScenarioStorage storage;
ScenarioEngine engine(&lightSensor, &dhtSensor, &curtains);

WebServer server(80);
WebSocketsServer webSocket(81);
String webIp;

// ========== ОБРАБОТЧИКИ API ==========
void handleScenarios() {
    String json = "[";
    for (size_t i = 0; i < scenarios.size(); i++) {
        if (i > 0) json += ",";
        json += "{";
        json += "\"id\":" + String(i) + ",";
        json += "\"enabled\":" + String(scenarios[i].enabled ? "true" : "false") + ",";
        json += "\"triggerType\":\"" + scenarios[i].triggerType + "\",";
        json += "\"condition\":\"" + scenarios[i].condition + "\",";
        json += "\"value\":" + String(scenarios[i].value) + ",";
        json += "\"action\":\"" + scenarios[i].action + "\",";
        json += "\"actionValue\":" + String(scenarios[i].actionValue) + ",";
        json += "\"triggerHour\":" + String(scenarios[i].triggerHour) + ",";
        json += "\"triggerMinute\":" + String(scenarios[i].triggerMinute);
        json += "}";
    }
    json += "]";
    server.send(200, "application/json", json);
}

void handleSaveScenario() {
    if (!server.hasArg("plain")) {
        server.send(400, "text/plain", "No data");
        return;
    }
    
    StaticJsonDocument<512> doc;
    DeserializationError error = deserializeJson(doc, server.arg("plain"));
    if (error) {
        server.send(400, "text/plain", "JSON error");
        return;
    }
    
    int id = doc["id"];
    Scenario s;
    s.enabled = doc["enabled"];
    s.triggerType = doc["triggerType"].as<String>();
    s.condition = doc["condition"].as<String>();
    s.value = doc["value"];
    s.action = doc["action"].as<String>();
    s.actionValue = doc["actionValue"];
    s.triggerHour = doc["triggerHour"];
    s.triggerMinute = doc["triggerMinute"];
    s.lastTrigger = 0;
    
    if (id >= 0 && id < (int)scenarios.size()) {
        scenarios[id] = s;
    } else {
        scenarios.push_back(s);
    }
    
    storage.saveScenarios();
    server.send(200, "text/plain", "OK");
}

void handleDeleteScenario() {
    if (server.hasArg("id")) {
        int id = server.arg("id").toInt();
        if (id >= 0 && id < (int)scenarios.size()) {
            scenarios.erase(scenarios.begin() + id);
            storage.saveScenarios();
        }
    }
    server.send(200, "text/plain", "OK");
}

void handleState() {
    StaticJsonDocument<512> doc;
    doc["position"] = curtains.getPosition();
    doc["moving"] = curtains.isMovingNow();
    doc["light"] = lightSensor.getValue();
    doc["temp"] = dhtSensor.getTemp();
    doc["hum"] = dhtSensor.getHum();
    doc["status"] = curtains.getStatus();
    doc["icon"] = curtains.getIcon();
    doc["ip"] = webIp;
    String out; serializeJson(doc, out);
    server.send(200, "application/json", out);
}

void broadcastData() {
    dhtSensor.update();
    StaticJsonDocument<1024> doc;
    doc["position"] = curtains.getPosition();
    doc["moving"] = curtains.isMovingNow();
    doc["light"] = lightSensor.getValue();
    doc["temp"] = dhtSensor.getTemp();
    doc["hum"] = dhtSensor.getHum();
    doc["status"] = curtains.getStatus();
    doc["icon"] = curtains.getIcon();
    doc["ip"] = webIp;
    String out; serializeJson(doc, out);
    webSocket.broadcastTXT(out);
}

// ========== HTML ==========
const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>Smart Curtains</title>
    <style>
        *{margin:0;padding:0;box-sizing:border-box;}
        body{background:#0f0f0f;color:#e4e4e4;font-family:'Segoe UI',system-ui,sans-serif;padding:2rem;}
        .container{max-width:800px;margin:0 auto;}
        .card{background:#1e1f24;border-radius:1.5rem;padding:1.5rem;margin-bottom:2rem;box-shadow:0 2px 8px rgba(0,0,0,0.4);}
        h1{font-size:1.8rem;margin-bottom:1rem;text-align:center;}
        .curtain-preview{text-align:center;padding:2rem;background:#141518;border-radius:1rem;margin-bottom:1.5rem;}
        .curtain-icon{font-size:4rem;}
        .curtain-status{font-size:1.5rem;margin:0.5rem 0;}
        .curtain-percent{font-size:3rem;font-weight:bold;color:#3390ec;}
        .buttons{display:grid;grid-template-columns:repeat(3,1fr);gap:1rem;margin:1.5rem 0;}
        button{padding:0.75rem;border:none;border-radius:2rem;font-weight:600;cursor:pointer;transition:0.2s;}
        .btn-open{background:#2b5278;color:white;}
        .btn-close{background:#5a2b2b;color:white;}
        .btn-stop{background:#8e5a2b;color:white;}
        .slider{width:100%;margin:1rem 0;}
        .sensors{display:grid;grid-template-columns:repeat(3,1fr);gap:1rem;margin:1.5rem 0;}
        .sensor-card{background:#141518;border-radius:1rem;padding:1rem;text-align:center;}
        .sensor-value{font-size:1.8rem;font-weight:bold;color:#2b8c5e;}
        .scenario-card{background:#141518;border-radius:1rem;padding:1rem;margin-bottom:1rem;}
        .scenario-header{display:flex;justify-content:space-between;align-items:center;margin-bottom:0.5rem;}
        .scenario-toggle{width:50px;height:26px;background:#2c2e35;border-radius:2rem;cursor:pointer;position:relative;transition:0.3s;}
        .scenario-toggle.active{background:#2b5278;}
        .scenario-toggle::after{content:'';width:22px;height:22px;background:white;border-radius:50%;position:absolute;top:2px;left:4px;transition:0.3s;}
        .scenario-toggle.active::after{left:24px;}
        .scenario-details{font-size:0.8rem;opacity:0.7;}
        .add-btn{width:100%;background:#2b5278;margin-top:1rem;padding:0.75rem;border-radius:2rem;color:white;}
        .modal{display:none;position:fixed;top:0;left:0;width:100%;height:100%;background:rgba(0,0,0,0.8);justify-content:center;align-items:center;z-index:1000;}
        .modal-content{background:#1e1f24;border-radius:1.5rem;padding:1.5rem;width:90%;max-width:400px;}
        select,input{width:100%;padding:0.75rem;margin:0.5rem 0;border-radius:1rem;border:1px solid #2c2e35;background:#141518;color:white;}
        .modal-buttons{display:flex;gap:1rem;margin-top:1rem;}
        .modal-buttons button{flex:1;}
        .footer{text-align:center;font-size:0.7rem;opacity:0.5;margin-top:2rem;}
    </style>
</head>
<body>
<div class="container">
    <div class="card">
        <h1>Smart Curtains</h1>
        <div class="curtain-preview" id="preview">
            <div class="curtain-icon" id="icon">Window|Cloud</div>
            <div class="curtain-status" id="status">IDLE</div>
            <div class="curtain-percent" id="percent">0%</div>
        </div>
        <input type="range" id="slider" min="0" max="100" class="slider">
        <div class="buttons">
            <button class="btn-open" onclick="sendCmd('OPEN')">OPEN</button>
            <button class="btn-stop" onclick="sendCmd('STOP')">STOP</button>
            <button class="btn-close" onclick="sendCmd('CLOSE')">CLOSE</button>
        </div>
    </div>

    <div class="card">
        <div class="sensors">
            <div class="sensor-card"><div class="sensor-value" id="lightVal">0</div><div>LIGHT</div></div>
            <div class="sensor-card"><div class="sensor-value" id="tempVal">0.0</div><div>TEMP C</div></div>
            <div class="sensor-card"><div class="sensor-value" id="humVal">0</div><div>HUMIDITY</div></div>
        </div>
    </div>

    <div class="card">
        <h2>Scenarios</h2>
        <div id="scenariosList"></div>
        <button class="add-btn" onclick="openModal()">ADD SCENARIO</button>
    </div>
    <div class="footer" id="ip">Connecting...</div>
</div>

<div id="modal" class="modal">
    <div class="modal-content">
        <h3 id="modalTitle">Add Scenario</h3>
        <select id="triggerType">
            <option value="light">Light</option>
            <option value="temperature">Temperature</option>
            <option value="humidity">Humidity</option>
            <option value="time">Time</option>
        </select>
        <select id="condition">
            <option value="dark">Dark</option>
            <option value="light">Light</option>
            <option value="bright">Bright</option>
        </select>
        <input type="number" id="value" placeholder="Value" style="display:none;">
        <div id="timeInputs" style="display:none;">
            <input type="number" id="hour" placeholder="Hour (0-23)">
            <input type="number" id="minute" placeholder="Minute (0-59)">
        </div>
        <select id="action">
            <option value="open">Open curtains</option>
            <option value="close">Close curtains</option>
            <option value="stop">Stop</option>
            <option value="move_to">Set position</option>
        </select>
        <input type="number" id="actionValue" placeholder="Position (0-100)" style="display:none;">
        <div class="modal-buttons">
            <button onclick="saveScenario()">SAVE</button>
            <button onclick="closeModal()">CANCEL</button>
        </div>
    </div>
</div>

<script>
let ws, editingId = -1;

function connect(){
    const protocol = location.protocol === 'https:' ? 'wss:' : 'ws:';
    ws = new WebSocket(`${protocol}//${location.hostname}:81`);
    ws.onopen = () => console.log('connected');
    ws.onclose = () => setTimeout(connect, 3000);
    ws.onmessage = (e) => {
        const d = JSON.parse(e.data);
        document.getElementById('slider').value = d.position;
        document.getElementById('percent').innerText = d.position + '%';
        document.getElementById('status').innerText = d.status;
        document.getElementById('icon').innerHTML = d.icon;
        document.getElementById('lightVal').innerText = Math.round(d.light);
        document.getElementById('tempVal').innerText = d.temp.toFixed(1);
        document.getElementById('humVal').innerText = Math.round(d.hum);
        document.getElementById('ip').innerHTML = d.ip;
    };
}

function sendCmd(cmd){
    if(ws) ws.send(JSON.stringify({action: 'command', cmd: cmd}));
}

document.getElementById('slider').addEventListener('input', (e) => {
    if(ws) ws.send(JSON.stringify({action: 'moveTo', position: e.target.value}));
});

async function loadScenarios(){
    const res = await fetch('/api/scenarios');
    const scenarios = await res.json();
    const container = document.getElementById('scenariosList');
    container.innerHTML = '';
    scenarios.forEach(s => {
        const div = document.createElement('div');
        div.className = 'scenario-card';
        div.innerHTML = `
            <div class="scenario-header">
                <strong>${getTriggerText(s)}</strong>
                <div class="scenario-toggle ${s.enabled ? 'active' : ''}" onclick="toggleScenario(${s.id}, ${!s.enabled})"></div>
            </div>
            <div class="scenario-details">
                Action: ${getActionText(s)}<br>
                Last trigger: ${s.lastTrigger ? new Date(s.lastTrigger).toLocaleTimeString() : 'never'}
            </div>
            <div style="margin-top:0.5rem;">
                <button onclick="editScenario(${s.id})" style="background:#2b5278;padding:0.25rem 0.5rem;font-size:0.7rem;">EDIT</button>
                <button onclick="deleteScenario(${s.id})" style="background:#5a2b2b;padding:0.25rem 0.5rem;font-size:0.7rem;">DELETE</button>
            </div>
        `;
        container.appendChild(div);
    });
}

function getTriggerText(s){
    if(s.triggerType === 'light') return `Light: ${s.condition === 'dark' ? 'Dark' : s.condition === 'light' ? 'Light' : 'Bright'}`;
    if(s.triggerType === 'temperature') return `Temperature ${s.condition} ${s.value} C`;
    if(s.triggerType === 'humidity') return `Humidity ${s.condition} ${s.value} %`;
    if(s.triggerType === 'time') return `Time: ${s.triggerHour.toString().padStart(2,'0')}:${s.triggerMinute.toString().padStart(2,'0')}`;
    return s.triggerType;
}

function getActionText(s){
    if(s.action === 'open') return 'Open curtains';
    if(s.action === 'close') return 'Close curtains';
    if(s.action === 'stop') return 'Stop';
    if(s.action === 'move_to') return `Set position ${s.actionValue}%`;
    return s.action;
}

function toggleScenario(id, enabled){
    fetch('/api/saveScenario', {
        method: 'POST',
        headers: {'Content-Type': 'application/json'},
        body: JSON.stringify({id: id, enabled: enabled})
    }).then(() => loadScenarios());
}

function deleteScenario(id){
    if(confirm('Delete scenario?')){
        fetch(`/api/deleteScenario?id=${id}`).then(() => loadScenarios());
    }
}

function openModal(){
    editingId = -1;
    document.getElementById('modalTitle').innerText = 'Add Scenario';
    document.getElementById('triggerType').value = 'light';
    document.getElementById('condition').value = 'dark';
    document.getElementById('value').style.display = 'none';
    document.getElementById('timeInputs').style.display = 'none';
    document.getElementById('actionValue').style.display = 'none';
    document.getElementById('action').value = 'open';
    document.getElementById('modal').style.display = 'flex';
}

function editScenario(id){
    editingId = id;
    document.getElementById('modalTitle').innerText = 'Edit Scenario';
    document.getElementById('modal').style.display = 'flex';
}

function closeModal(){
    document.getElementById('modal').style.display = 'none';
}

function saveScenario(){
    const scenario = {
        id: editingId,
        enabled: true,
        triggerType: document.getElementById('triggerType').value,
        condition: document.getElementById('condition').value,
        value: parseInt(document.getElementById('value').value) || 0,
        action: document.getElementById('action').value,
        actionValue: parseInt(document.getElementById('actionValue').value) || 0,
        triggerHour: parseInt(document.getElementById('hour').value) || 0,
        triggerMinute: parseInt(document.getElementById('minute').value) || 0
    };
    fetch('/api/saveScenario', {
        method: 'POST',
        headers: {'Content-Type': 'application/json'},
        body: JSON.stringify(scenario)
    }).then(() => {
        closeModal();
        loadScenarios();
    });
}

document.getElementById('triggerType').addEventListener('change', (e) => {
    const val = e.target.value;
    const isLight = val === 'light';
    const isTime = val === 'time';
    const isTemp = val === 'temperature';
    const isHum = val === 'humidity';
    document.getElementById('condition').style.display = isLight ? 'block' : 'none';
    document.getElementById('timeInputs').style.display = isTime ? 'block' : 'none';
    document.getElementById('value').style.display = (isTemp || isHum) ? 'block' : 'none';
    if(isLight){
        document.getElementById('condition').innerHTML = `
            <option value="dark">Dark</option>
            <option value="light">Light</option>
            <option value="bright">Bright</option>
        `;
    }
});

document.getElementById('action').addEventListener('change', (e) => {
    document.getElementById('actionValue').style.display = e.target.value === 'move_to' ? 'block' : 'none';
});

connect();
loadScenarios();
setInterval(loadScenarios, 5000);
</script>
</body>
</html>
)rawliteral";

// ========== SETUP & LOOP ==========
void setupWebServer() {
    WiFi.begin(ssid, password);
    int attempts = 0;
    Serial.print("WiFi");
    while (WiFi.status() != WL_CONNECTED && attempts < 40) {
        delay(500);
        Serial.print(".");
        attempts++;
    }
    
    if (WiFi.status() == WL_CONNECTED) {
        webIp = WiFi.localIP().toString();
        Serial.println("\nWiFi connected");
    } else {
        WiFi.softAP("SmartCurtains", "12345678");
        webIp = WiFi.softAPIP().toString();
        Serial.println("\nAP mode");
    }
    Serial.printf("IP: http://%s\n", webIp.c_str());
    
    server.on("/", []() { server.send_P(200, "text/html", INDEX_HTML); });
    server.on("/api/state", handleState);
    server.on("/api/scenarios", handleScenarios);
    server.on("/api/saveScenario", HTTP_POST, handleSaveScenario);
    server.on("/api/deleteScenario", handleDeleteScenario);
    server.on("/api/open", []() { curtains.open(); server.send(200, "text/plain", "OK"); });
    server.on("/api/close", []() { curtains.close(); server.send(200, "text/plain", "OK"); });
    server.on("/api/stop", []() { curtains.stop(); server.send(200, "text/plain", "OK"); });
    server.on("/api/position", []() { if (server.hasArg("pos")) curtains.moveTo(server.arg("pos").toInt()); server.send(200, "text/plain", "OK"); });
    
    server.begin();
    webSocket.begin();
    webSocket.onEvent([](uint8_t num, WStype_t type, uint8_t* payload, size_t len) {
        if (type == WStype_TEXT) {
            StaticJsonDocument<256> doc;
            if (deserializeJson(doc, payload)) return;
            const char* act = doc["action"];
            if (strcmp(act, "moveTo") == 0) curtains.moveTo(doc["position"]);
            else if (strcmp(act, "command") == 0) {
                const char* cmd = doc["cmd"];
                if (strcmp(cmd, "OPEN") == 0) curtains.open();
                else if (strcmp(cmd, "CLOSE") == 0) curtains.close();
                else if (strcmp(cmd, "STOP") == 0) curtains.stop();
            }
            broadcastData();
        }
    });
    Serial.println("Server started");
}

void setup() {
    Serial.begin(115200);
    delay(100);
    Serial.println("\nSmart Curtains v5.0");
    
    EEPROM.begin(EEPROM_SIZE);
    dhtSensor.begin();
    storage.loadScenarios();
    setupWebServer();
}

void loop() {
    server.handleClient();
    webSocket.loop();
    curtains.update();
    engine.update();
    
    static unsigned long lastBroadcast = 0;
    if (millis() - lastBroadcast > 500) {
        broadcastData();
        lastBroadcast = millis();
    }
    delay(10);
}
