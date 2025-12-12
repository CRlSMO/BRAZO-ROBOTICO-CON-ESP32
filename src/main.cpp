#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <ESPAsyncWebServer.h>
#include <ESP32Servo.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

// ---------- CONFIG ----------
const char *ap_ssid = "Yo";
const char *ap_pass = "123987";
const char* http_user = "Yo";
const char* http_pass = "123987";
const uint8_t POT_MAC[6] = { 0xF4,0x65,0x0B,0x45,0x7F,0xD0 };

// ---------- HARDWARE ----------
const int servoPins[6] = { 26, 25, 18, 5, 19, 27 };

// OLED
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
#define OLED_RESET    -1
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);
bool oledOk = false;

// Buttons: only 3
const int BTN_UP_PIN    = 12;
const int BTN_DOWN_PIN  = 13;
const int BTN_ENTER_PIN = 14;

// ---------- NETWORK / SERVER ----------
AsyncWebServer server(80);
AsyncWebSocket ws("/ws");

// ---------- SERVOS ----------
Servo servos[6];
int lastAngles[6] = {90,90,90,90,90,90};
bool controlWeb = true;

// ---------- STEPS storage ----------
const int MAX_STEPS = 20;
int steps[MAX_STEPS][6];
int stepsCount = 0;
bool runningRoutine = false;

// ---------- MENU / STATE ----------
int menuIndex = 0;
const char* menuItems[] = { "Servos", "IP", "MODO", "About" };
const int MENU_COUNT = sizeof(menuItems) / sizeof(menuItems[0]);
bool inSubMenu = false;
int submenuType = 0; // 0..3

// ---------- redraw control ----------
volatile bool needRedraw = true; // true al inicio para dibujar menu

// ---------- debounce ----------
unsigned long lastDebounceTimeUp = 0, lastDebounceTimeDown = 0;
unsigned long lastDebounceTimeEnter = 0;
const unsigned long DEBOUNCE_MS = 100; // valor conservador

// ---------- ENTER state machine globals ----------
enum BtnState { IDLE=0, DB_PRESS, PRESSED, DB_RELEASE };
BtnState enterSM = IDLE;
unsigned long enterTs = 0;
const unsigned long ENTER_DEBOUNCE_MS = 40;
const unsigned long ENTER_MIN_HOLD_MS = 20;
const unsigned long ENTER_COOLDOWN_MS = 120; // protección corta
unsigned long lastEnterActionMs = 0;

// ---------- helpers (ESP-NOW) ----------
void sendESPNowMessageToPeer(const uint8_t *peer_mac, const String &jsonStr) {
  esp_err_t res = esp_now_send(peer_mac, (uint8_t *)jsonStr.c_str(), jsonStr.length() + 1);
  if (res != ESP_OK) {
    Serial.printf("ESP-NOW send err: %d\n", res);
  }
}

// notifyAllClients now includes steps array
void notifyAllClients() {
  DynamicJsonDocument doc(2048);
  JsonArray arr = doc.createNestedArray("angles");
  for (int i = 0; i < 6; ++i) arr.add(lastAngles[i]);
  doc["mode"] = controlWeb ? "web" : "pot";

  // steps array: array of arrays (only as many as stepsCount)
  JsonArray stepsArr = doc.createNestedArray("steps");
  for (int s = 0; s < stepsCount; ++s) {
    JsonArray step = stepsArr.createNestedArray();
    for (int j = 0; j < 6; ++j) step.add(steps[s][j]);
  }

  String msg;
  serializeJson(doc, msg);

  // Send to web clients
  ws.textAll(msg);

  // Send to POT (ESP-NOW)
  sendESPNowMessageToPeer(POT_MAC, msg);
}

// ---------- Movement helper: smooth move ----------
void moveServosSmooth(const int target[6], unsigned long durationMs = 500) {
  const unsigned long dt = 20; // ms per interpolation step
  int stepsN = max(1, (int)(durationMs / dt));
  float inc[6];
  float curr[6];
  for (int i=0;i<6;i++) {
    curr[i] = servos[i].read();
    inc[i] = (target[i] - curr[i]) / (float)stepsN;
  }
  for (int k=1;k<=stepsN;k++) {
    for (int i=0;i<6;i++) {
      float v = curr[i] + inc[i] * k;
      int vi = constrain((int)round(v), 0, 180);
      servos[i].write(vi);
      lastAngles[i] = vi;
    }
    // update display only when in servos view maybe
    if (inSubMenu && submenuType==0) needRedraw = true;
    delay(dt);
  }
  // ensure final exact values
  for (int i=0;i<6;i++) { servos[i].write(target[i]); lastAngles[i]=target[i]; }
  if (inSubMenu && submenuType==0) needRedraw = true;
}

// Run routine sequentially
void runRoutine(unsigned long stepDurationMs = 600, unsigned long pauseMs = 200) {
  if (runningRoutine || stepsCount==0) return;
  runningRoutine = true;
  Serial.println("[ROUTINE] starting");
  for (int s=0; s<stepsCount && runningRoutine; ++s) {
    moveServosSmooth(steps[s], stepDurationMs);
    notifyAllClients(); // update web / POT
    delay(pauseMs);
  }
  runningRoutine = false;
  Serial.println("[ROUTINE] finished");
}

// ---------- websocket handlers ----------
void handleWebSocketMessage(void * arg, uint8_t *data, size_t len) {
  String msg = String((char*)data).substring(0, len);
  DynamicJsonDocument doc(2048);
  DeserializationError error = deserializeJson(doc, msg);
  if (error) {
    Serial.println("⚠ JSON ERROR (WS)");
    return;
  }

  // MODE change
  if (doc.containsKey("mode")) {
    String mode = doc["mode"].as<String>();
    bool newControlWeb = (mode == "web");
    if (newControlWeb != controlWeb) {
      controlWeb = newControlWeb;
      Serial.printf("[WS] modo cambiado a: %s\n", controlWeb ? "WEB" : "POT");
    }
    // always notify to propagate mode to POT (esp-now)
    notifyAllClients();
  }

  // ANGLES from web (manual control)
  if (doc.containsKey("angles") && controlWeb) {
    JsonArray arr = doc["angles"].as<JsonArray>();
    int count = min((size_t)6, arr.size());
    for (int i = 0; i < count; ++i) {
      int angle = arr[i].as<int>();
      angle = constrain(angle, 0, 180);
      servos[i].write(angle);
      lastAngles[i] = angle;
    }
    needRedraw = true;
    notifyAllClients();
    Serial.print("[WS] Angulos desde web: ");
    for (int i=0;i<6;i++) Serial.printf("%d ", lastAngles[i]);
    Serial.println();
  }

  // NEW: handle cmd actions from web: save, clear, run, goto
  if (doc.containsKey("cmd")) {
    String cmd = doc["cmd"].as<String>();
    if (cmd == "save") {
      // expects angles array
      if (doc.containsKey("angles")) {
        if (stepsCount < MAX_STEPS) {
          JsonArray arr = doc["angles"].as<JsonArray>();
          int c = min((size_t)6, arr.size());
          for (int i=0;i<6;i++) {
            int v = (i < c) ? constrain((int)arr[i],0,180) : 90;
            steps[stepsCount][i] = v;
          }
          stepsCount++;
          Serial.printf("[WS] Saved step %d\n", stepsCount);
          notifyAllClients();
        } else {
          Serial.println("[WS] Steps full, clear first");
        }
      }
    } else if (cmd == "clear") {
      stepsCount = 0;
      Serial.println("[WS] Cleared steps");
      notifyAllClients();
    } else if (cmd == "run") {
      if (!runningRoutine && stepsCount>0) {
        // run in detached way (not blocking websocket handling) - simple approach: run here (blocking)
        runRoutine(600, 200);
        notifyAllClients();
      }
    } else if (cmd == "goto") {
      if (doc.containsKey("step")) {
        int s = doc["step"].as<int>();
        if (s >= 1 && s <= stepsCount) {
          Serial.printf("[WS] GOTO step %d\n", s);
          moveServosSmooth(steps[s-1], 600);
          notifyAllClients();
        }
      }
    }
  }
}

void onEvent(AsyncWebSocket *serverPtr, AsyncWebSocketClient *client,
             AwsEventType type, void *arg, uint8_t *data, size_t len) {
  switch (type) {
    case WS_EVT_CONNECT:
      Serial.printf("[WS] Cliente conectado: %u\n", client->id());
      notifyAllClients(); // send initial state + steps
      break;
    case WS_EVT_DISCONNECT:
      Serial.printf("[WS] Cliente desconectado: %u\n", client->id());
      break;
    case WS_EVT_DATA:
      handleWebSocketMessage(arg, data, len);
      break;
    default:
      break;
  }
}

// ---------- ESP-NOW receive (from POT) ----------
void OnDataRecvESP(const uint8_t * mac_addr, const uint8_t *incomingData, int len) {
  // we forward to existing handler for ESP-NOW messages from pots
  String payload = String((char*)incomingData);
  DynamicJsonDocument doc(1024);
  DeserializationError err = deserializeJson(doc, payload);
  if (err) {
    Serial.println("⚠ JSON ERROR (ESP-NOW rx)");
    return;
  }

  if (doc.containsKey("mode")) {
    String mode = doc["mode"].as<String>();
    bool newControlWeb = (mode == "web");
    if (newControlWeb != controlWeb) {
      controlWeb = newControlWeb;
      Serial.printf("[ESP-NOW] modo cambiado a: %s\n", controlWeb ? "WEB" : "POT");
      needRedraw = true;
    }
  }

  if (doc.containsKey("anglesPot")) {
    JsonArray arr = doc["anglesPot"].as<JsonArray>();
    if (!controlWeb) {
      int count = min((size_t)6, arr.size());
      for (int i = 0; i < count; ++i) {
        int angle = arr[i].as<int>();
        angle = constrain(angle, 0, 180);
        servos[i].write(angle);
        lastAngles[i] = angle;
      }
      needRedraw = true;
      notifyAllClients();
      Serial.print("[ESP-NOW] Angulos desde POT: ");
      for (int i=0;i<6;i++) Serial.printf("%d ", lastAngles[i]);
      Serial.println();
    } else {
      notifyAllClients();
      Serial.println("[ESP-NOW] Angulos POT recibidos pero ignorados (modo WEB)");
    }
  }
}

// ---------- OLED & Buttons ----------
void setupOLEDAndButtons() {
  pinMode(BTN_UP_PIN, INPUT_PULLUP);
  pinMode(BTN_DOWN_PIN, INPUT_PULLUP);
  pinMode(BTN_ENTER_PIN, INPUT_PULLUP);

  for (int i=0;i<6;i++){
    servos[i].attach(servoPins[i], 600, 2500);
    servos[i].write(lastAngles[i]);
  }

  if (!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
    Serial.println("SSD1306 allocation failed");
    oledOk = false;
  } else {
    oledOk = true;
    display.clearDisplay();
    display.setTextSize(1);
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(0,0);
    display.println("OLED listo");
    display.display();
    delay(150);
  }

  // init enter state machine
  enterSM = IDLE;
  enterTs = 0;
  lastEnterActionMs = 0;
  needRedraw = true;
}

// drawing helpers (unchanged)
void drawMenu() {
  if (!oledOk) return;
  display.clearDisplay();
  display.setTextSize(2);
  display.setCursor(0,0);
  display.println("MENU");
  display.drawFastHLine(0, 18, SCREEN_WIDTH, SSD1306_WHITE);
  display.setTextSize(1);
  int y = 22;
  for (int i=0;i<MENU_COUNT;i++){
    if (i==menuIndex){
      display.setTextSize(2);
      display.setCursor(0,y);
      display.print("> ");
      display.print(menuItems[i]);
      y += 14;
      display.setTextSize(1);
    } else {
      display.setCursor(6,y);
      display.print(menuItems[i]);
      y += 10;
    }
  }
  display.setTextSize(1);
  display.setCursor(0, SCREEN_HEIGHT - 10);
  display.print("Modo: ");
  display.print(controlWeb ? "Automatico" : "Potenciometros");
  display.display();
}

void drawServosView() {
  if (!oledOk) return;
  display.clearDisplay();
  display.setTextSize(2); display.setCursor(0,0); display.println("Servos");
  display.setTextSize(1); display.drawFastHLine(0, 18, SCREEN_WIDTH, SSD1306_WHITE);
  int y = 22;
  for (int i=0;i<6;i++){
    char line[32]; snprintf(line,sizeof(line),"S%d: %3d deg", i+1, lastAngles[i]);
    display.setCursor(0,y); display.print(line); y += 9;
  }
  display.display();
}

void drawIPView() {
  if (!oledOk) return;
  display.clearDisplay();
  display.setTextSize(2); display.setCursor(0,0); display.println("IP");
  display.setTextSize(1); display.drawFastHLine(0, 18, SCREEN_WIDTH, SSD1306_WHITE);
  IPAddress ip = WiFi.softAPIP();
  char buf[32]; snprintf(buf,sizeof(buf),"%s", ip.toString().c_str());
  display.setCursor(0,26); display.setTextSize(2); display.print(buf); display.display();
}

void drawModeView() {
  if (!oledOk) return;
  display.clearDisplay();
  display.setTextSize(2); display.setCursor(0,0); display.println("MODO");
  display.setTextSize(1); display.drawFastHLine(0, 18, SCREEN_WIDTH, SSD1306_WHITE);
  display.setCursor(0,26); display.setTextSize(2);
  if (controlWeb) display.print("Automatico"); else display.print("Potenciometros");
  display.display();
}

void drawAboutView() {
  if (!oledOk) return;
  display.clearDisplay();
  display.setTextSize(1); display.setCursor(0,0);
  display.println("ESP32 Servo Controller");
  display.println("6 servos + OLED");
  display.println("Buttons: UP/DOWN/ENT");
  display.display();
}

// ---------- Menu / botones: lógica ----------
void handleButtonsAndMenu() {
  unsigned long now = millis();

  int upState = digitalRead(BTN_UP_PIN);
  int downState = digitalRead(BTN_DOWN_PIN);
  int enterRaw = digitalRead(BTN_ENTER_PIN);

  // UP / DOWN debounce and actions
  if (upState == LOW && now - lastDebounceTimeUp > DEBOUNCE_MS) {
    lastDebounceTimeUp = now;
    if (!inSubMenu) {
      menuIndex = (menuIndex - 1 + MENU_COUNT) % MENU_COUNT;
      needRedraw = true;
      Serial.println("[INPUT] UP pressed");
    }
  }
  if (downState == LOW && now - lastDebounceTimeDown > DEBOUNCE_MS) {
    lastDebounceTimeDown = now;
    if (!inSubMenu) {
      menuIndex = (menuIndex + 1) % MENU_COUNT;
      needRedraw = true;
      Serial.println("[INPUT] DOWN pressed");
    }
  }

  // ENTER state machine with light cooldown
  switch (enterSM) {
    case IDLE:
      if (enterRaw == LOW) {
        enterSM = DB_PRESS; enterTs = now;
      }
      break;

    case DB_PRESS:
      if (enterRaw == LOW) {
        if (now - enterTs >= ENTER_DEBOUNCE_MS) {
          enterSM = PRESSED; enterTs = now;
          Serial.printf("[ENTER] confirmed PRESSED at %lu\n", now);
        }
      } else {
        enterSM = IDLE;
      }
      break;

    case PRESSED:
      if (enterRaw == HIGH) {
        enterSM = DB_RELEASE; enterTs = now;
      }
      break;

    case DB_RELEASE:
      if (enterRaw == HIGH) {
        if (now - enterTs >= ENTER_DEBOUNCE_MS) {
          if (now - lastEnterActionMs > ENTER_COOLDOWN_MS) {
            Serial.printf("[ENTER] confirmed RELEASE at %lu -> executing action\n", now);
            // ACTION: toggle submenu / enter view
            if (!inSubMenu) {
              inSubMenu = true;
              submenuType = menuIndex;
              switch (submenuType) {
                case 0: drawServosView(); break;
                case 1: drawIPView(); break;
                case 2: drawModeView(); break;
                case 3: drawAboutView(); break;
                default: drawMenu(); break;
              }
              needRedraw = false;
              Serial.println("[MENU] Entered submenu/view");
            } else {
              inSubMenu = false;
              needRedraw = true;
              Serial.println("[MENU] Exited submenu -> back to main menu");
            }
            lastEnterActionMs = now;
          } else {
            Serial.printf("[ENTER] release ignored due cooldown (%lums)\n", now - lastEnterActionMs);
          }
          enterSM = IDLE;
        }
      } else {
        enterSM = PRESSED;
      }
      break;
  } // switch
}

// ---------- SETUP ----------
void setup() {
  Serial.begin(115200);
  delay(50);
  Serial.println("\n--- Receptor START (optimizado + steps) ---");

  if (!LittleFS.begin()) Serial.println("LittleFS mount failed");

  setupOLEDAndButtons();

  drawMenu(); // initial draw

  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(ap_ssid, ap_pass);
  IPAddress ip = WiFi.softAPIP();
  Serial.printf("[WIFI] AP started. SSID: %s  PASS: %s  IP: %s\n", ap_ssid, ap_pass, ip.toString().c_str());

  if (esp_now_init() != ESP_OK) {
    Serial.println("[ESP-NOW] init error");
  } else {
    esp_now_register_recv_cb(OnDataRecvESP);
    esp_now_peer_info_t peerInfo; memset(&peerInfo,0,sizeof(peerInfo));
    memcpy(peerInfo.peer_addr, POT_MAC, 6);
    peerInfo.channel = 0; peerInfo.encrypt = false;
    if (!esp_now_is_peer_exist(POT_MAC)) {
      if (esp_now_add_peer(&peerInfo) != ESP_OK) Serial.println("[ESP-NOW] failed add peer");
      else Serial.println("[ESP-NOW] peer added");
    } else Serial.println("[ESP-NOW] peer existed");
  }

  ws.onEvent(onEvent);
  server.addHandler(&ws);
  server.on("/", HTTP_GET, [](AsyncWebServerRequest *request){
    if (!request->authenticate(http_user, http_pass)) return request->requestAuthentication();
    request->send(LittleFS, "/index.html", "text/html");
  });
  server.serveStatic("/", LittleFS, "/");
  server.begin();
  Serial.println("[SERVER] Web server started");
}

// ---------- LOOP ----------
void loop() {
  handleButtonsAndMenu();

  // redraw only if needed
  if (needRedraw) {
    if (!inSubMenu) drawMenu();
    else {
      // if in sub menu, ensure correct view is drawn
      switch (submenuType) {
        case 0: drawServosView(); break;
        case 1: drawIPView(); break;
        case 2: drawModeView(); break;
        case 3: drawAboutView(); break;
      }
    }
    needRedraw = false;
  }

  // small non-blocking-ish delay
  delay(8);
}