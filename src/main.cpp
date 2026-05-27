#include <Arduino.h>
#include <Ticker.h>                     //Ticker Library
#include <time.h>                       // time() ctime()
#include <sys/time.h>                   // struct timeval
#include <ESPNtpClient.h>
#include <WiFiClient.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <WiFiUdp.h>
#include <ArduinoOTA.h>
#include <ESPAsyncWebServer.h>
#include <ArduinoJson.h>
#include <Wire.h>
#include <SPIFFSEditor.h>
#include <FS.h>
#include "SPIFFS.h"
#include <Adafruit_SH1106.h>
//#include <Adafruit_SSD1306.h>
#include "Button2.h"
#include "config.h"

enum class State {OFF = -2, DELAYED_START = -1, PREMIX = 0, MIX1 = 1, RISE1 = 2, MIX2 = 3, RISE2 = 4, BAKE = 5, DONE = 6};

// Current target temperature and the latest thermistor reading.
// Heating uses a hand-rolled proportional duty cycle in loop(), not a PID.
double Setpoint, Input;

int progNo = 0;
int WindowSize = 4000;
unsigned long windowStartTime;
boolean running = false;
boolean previousHeatValue = false;
boolean run_pid_calc = false;
boolean wifi_init = false;
boolean update_display = false;
unsigned long startTime;
unsigned long stateTime;
unsigned long motorStart;
unsigned long totalRemaining;
unsigned long dutyCycle;
unsigned long delayedStart = 0;
int rollover = 0;
State currentState = State::OFF;
AsyncWebServer server(HTTP_PORT);
Ticker tickUpdate;
Ticker displayUpdate;
boolean temp_scale;

#define SCREEN_WIDTH 128 // OLED display width, in pixels
#define SCREEN_HEIGHT 64 // OLED display height, in pixels

// Declaration for an SSD1306 display connected to I2C (SDA, SCL pins)
#define OLED_RESET     -1 // Reset pin # (or -1 if sharing Arduino reset pin)
//U8GLIB_SH1106_128X64 display(U8G_I2C_OPT_NO_ACK);
Adafruit_SH1106 display(-1, -1);
//Adafruit_SSD1306 display = Adafruit_SSD1306(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire);

struct PROG {
  String name;
  int stateTimes[6];
  int stateTemps[6];
};
std::vector<PROG> programs;
PROG selectedProgram;
PROG runningProgram;
Button2 start, stop, inc, dec, quick;

// Duration of the current state in seconds (-1 once we're past BAKE).
// Pure: safe to call from the async web-server task.
int getStateDuration() {
  int index = static_cast<int>(currentState);
  return index >= 0 && index < 6 ? runningProgram.stateTimes[index] * 60 : -1;
}

// Advances state setpoint as a side effect; only call from loop().
int getStateEnd() {
  int index = static_cast<int>(currentState);
  Setpoint = index >= 0 && index < 6 ? runningProgram.stateTemps[index] : 4096;
  return getStateDuration();
}

void digitalClockDisplay(){
  time_t now = time(nullptr);
  // digital clock display of the time
  //Serial.print(asctime(gmtime(&now)));
  Serial.println(NTP.getTimeDateStringUs ());
}

void toggle_pid_check() {
  run_pid_calc = true;
}

void toggle_display() {
  update_display = true;
}

void time_is_set_scheduled() {
  // everything is allowed in this function
  log_d("Time updated.");
}

void resetTimeRemaining() {
  int total = 0;
  for (int i=0; i<6; ++i)
  {
    total += running ? runningProgram.stateTimes[i] * 60 : 
      selectedProgram.stateTimes[i] * 60;
  }
  totalRemaining = total;
}

String getContentType(String filename) {
  if (filename.endsWith(".htm")) {
    return "text/html";
  } else if (filename.endsWith(".html")) {
    return "text/html";
  } else if (filename.endsWith(".css")) {
    return "text/css";
  } else if (filename.endsWith(".js")) {
    return "application/javascript";
  } else if (filename.endsWith(".png")) {
    return "image/png";
  } else if (filename.endsWith(".gif")) {
    return "image/gif";
  } else if (filename.endsWith(".jpg")) {
    return "image/jpeg";
  } else if (filename.endsWith(".ico")) {
    return "image/x-icon";
  } else if (filename.endsWith(".xml")) {
    return "text/xml";
  } else if (filename.endsWith(".pdf")) {
    return "application/x-pdf";
  } else if (filename.endsWith(".zip")) {
    return "application/x-zip";
  } else if (filename.endsWith(".gz")) {
    return "application/x-gzip";
  }
  return "text/plain";
}

bool handleFileRead(AsyncWebServerRequest *request) {
  String path = request->url();
  if (path.endsWith("/")) {
    path += "index.html";
  }
  String contentType = getContentType(path);
  String pathWithGz = path + ".gz";
  if (SPIFFS.exists(pathWithGz) || SPIFFS.exists(path)) {
    if (SPIFFS.exists(pathWithGz)) {
      path += ".gz";
    }
    request->send(SPIFFS, path, contentType);
    return true;
  }
  return false;
}

bool readConfig() {
  if (SPIFFS.exists("/programs.json")) {
    File f = SPIFFS.open("/programs.json", "r");
    if (f) {
      DynamicJsonDocument doc(4096);
      DeserializationError err = deserializeJson(doc, f);
      f.close();
      if (!err) {
        for (int i = 0; i < doc.size(); ++i) {
          PROG entry;
          JsonObject prog = doc[i];
          entry.name = prog["name"].as<String>();
          JsonArray times = prog["times"];
          for (int s = 0; s < 6; ++s) {
            entry.stateTimes[s] = times[s].as<int>();
          }
          JsonArray temps = prog["temps"];
          for (int s = 0; s < 6; ++s) {
            entry.stateTemps[s] = temps[s].as<int>();
          }
          programs.push_back(entry);
        }
        return true;
      }
      Serial.printf("programs.json parse failed: %s\n", err.c_str());
    }
  }

  if (programs.size() == 0) {
    PROG entry;
    int times[6] = {1,5,10,5,30,40};
    int temps[6] = {850,850,845,845,840,420};
    entry.name = "Quick White";
    for (int i=0; i<6; ++i) {
      entry.stateTimes[i] = times[i];
      entry.stateTemps[i] = temps[i];
    }
    programs.push_back(entry);
  }
  return false;
}

void setProgram(String name, boolean running) {
  for (int i = 0; i < programs.size(); ++i) {
    if (programs[i].name.equals(name)) {
      if (running) {
        runningProgram = programs[i];
        Setpoint = runningProgram.stateTemps[0];
      } else {
        selectedProgram = programs[i];
        Setpoint = selectedProgram.stateTemps[0];
      }
      resetTimeRemaining();
    }
  }
}

void start_handler(Button2& btn) {
  if (!running) {
    runningProgram = selectedProgram;
    running = true;
  }
}

void stop_handler(Button2& btn) {
  running = false;
}

void inc_handler(Button2& btn) {
  if (!running) {
    progNo = (progNo + 1) % programs.size();
    selectedProgram = programs[progNo];
    Setpoint = selectedProgram.stateTemps[0];
  }
}

void dec_handler(Button2& btn) {
  if (!running) {
    progNo = progNo - 1;
    if (progNo < 0) progNo = programs.size() - 1;
    selectedProgram = programs[progNo];
    Setpoint = selectedProgram.stateTemps[0];
  }
}

void beep() {
  tone(BUZZ_PIN, 2000, 80);
  delay(100);
  noTone(BUZZ_PIN);
}

void setup() {
  //start serial connection
  Serial.begin(9600);
  windowStartTime = millis();

  display.begin(SH1106_SWITCHCAPVCC, 0x3C);
  //display.begin(SSD1306_SWITCHCAPVCC, 0x3C, false);
  delay(200);
  display.setRotation(2);
  display.setTextColor(WHITE);
  display.clearDisplay();
  display.setCursor(0,0);
  display.display();

  beep();

  //initialize the variables we're linked to
  SPIFFS.begin();
  readConfig();
  progNo = 0;
  selectedProgram = programs[progNo];
  Setpoint = selectedProgram.stateTemps[progNo];

  // Set pin modes
  pinMode(HEAT_PIN, OUTPUT);
  pinMode(MOTO_PIN, OUTPUT);
  pinMode(PWR_LED, OUTPUT);
  pinMode(RUN_LED, OUTPUT);

  // Set initial pins
  digitalWrite(HEAT_PIN, LOW);
  digitalWrite(MOTO_PIN, LOW);
  digitalWrite(PWR_LED, HIGH);
  digitalWrite(RUN_LED, LOW);

  start.begin(START_PIN, INPUT_PULLUP, true);
  start.setClickHandler(start_handler);

  stop.begin(STOP_PIN, INPUT_PULLUP, true);
  stop.setClickHandler(stop_handler);

  inc.begin(INC_PIN, INPUT_PULLUP, true);
  inc.setClickHandler(inc_handler);

  dec.begin(DEC_PIN, INPUT_PULLUP, true);
  dec.setClickHandler(dec_handler);

  Serial.println("Got to AOT");

  tickUpdate.attach(10, toggle_pid_check);
  displayUpdate.attach(1, toggle_display);

  resetTimeRemaining();
  currentState = State::OFF;

  beep();

  // start network
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.begin(STASSID, STAPSK);
  // Wait up to ~15s for a connection, but don't block forever: the
  // breadmaker must still run from the physical buttons if WiFi is down.
  unsigned long wifiStart = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - wifiStart < 15000) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();
  wifi_init = (WiFi.status() == WL_CONNECTED);
  if (!wifi_init) {
    Serial.println("WiFi not connected; running offline.");
    return;
  }
  Serial.println(WiFi.localIP());

  NTP.setTimeZone (MYTZ);
  NTP.begin ();

  ArduinoOTA
    .onStart([]() {
      String type;
      if (ArduinoOTA.getCommand() == U_FLASH)
        type = "sketch";
      else // U_SPIFFS
        type = "filesystem";

      // NOTE: if updating SPIFFS this would be the place to unmount SPIFFS using SPIFFS.end()
      Serial.println("Start updating " + type);
    })
    .onEnd([]() {
      Serial.println("\nEnd");
    })
    .onProgress([](unsigned int progress, unsigned int total) {
      Serial.printf("Progress: %u%%\r", (progress / (total / 100)));
    })
    .onError([](ota_error_t error) {
      Serial.printf("Error[%u]: ", error);
      if (error == OTA_AUTH_ERROR) Serial.println("Auth Failed");
      else if (error == OTA_BEGIN_ERROR) Serial.println("Begin Failed");
      else if (error == OTA_CONNECT_ERROR) Serial.println("Connect Failed");
      else if (error == OTA_RECEIVE_ERROR) Serial.println("Receive Failed");
      else if (error == OTA_END_ERROR) Serial.println("End Failed");
    });

  ArduinoOTA.begin();

  server.addHandler(new SPIFFSEditor(SPIFFS, EDITOR_USER, EDITOR_PASS));
  server.on("/", HTTP_GET, [](AsyncWebServerRequest *request){
    request->send(SPIFFS, "/index.html", "text/html");
  });
  server.on("/ui/status", HTTP_GET, [](AsyncWebServerRequest *request) {
    StaticJsonDocument<400> doc;
    JsonObject root = doc.to<JsonObject>();
    root["programName"] = running ? runningProgram.name : selectedProgram.name;
    root["temp"] = Input;
    root["heat"] = digitalRead(HEAT_PIN);
    root["moto"] = digitalRead(MOTO_PIN);
    root["setPoint"] = Setpoint;
    root["delayedStart"] = delayedStart;
    root["startTime"] = running ? startTime : 0;
    root["stateTime"] = running ? stateTime : 0;
    root["dutyCycle"] = dutyCycle;
    root["currentState"] = static_cast<int>(currentState);
    root["running"] = running;
    int runtime = running ? (millis() - stateTime) / 1000 : 0;
    int totalRuntime = running ? (millis() - startTime) / 1000 : 0;
    root["runtime"] = runtime;
    root["remaining"] = running ? getStateDuration() - runtime : 0;
    root["totalTime"] = totalRuntime;
    root["totalRemaining"] = totalRemaining - totalRuntime;
    char output[300];
    serializeJson(doc, output);
    request->send(200, "text/json", output);
  });
  server.on("/ui/programs", HTTP_GET, [](AsyncWebServerRequest *request) {
    StaticJsonDocument<300> doc;
    JsonArray root = doc.to<JsonArray>();
    for (int i = 0; i < programs.size(); ++i) {
      root.add(programs[i].name);
    }
    char output[300];
    serializeJson(doc, output);
    request->send(200, "text/json", output);
  });
  server.on("/ui/program", HTTP_POST, [](AsyncWebServerRequest *request){
  }, NULL, [](AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index, size_t total){
    String name = String((const char*)data, len);
    setProgram(name, false);
    request->send(200, "text/json", name);
  });
  server.on("/ui/restart", HTTP_GET, [](AsyncWebServerRequest *request) {
    currentState = State::OFF;
    running = true;
    request->send(200, "text/json", "Ok");
  });
  server.on("/ui/start",HTTP_POST, [](AsyncWebServerRequest *request){
  }, NULL, [](AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index, size_t total){
    StaticJsonDocument<200> doc;
    deserializeJson(doc, (const char*)data);
    JsonObject object = doc.as<JsonObject>();
    String name = object["program"];
    boolean delayed = object["delayed"];
    long targetTime = object["targetTime"];
    if (delayed && object["delayedStart"])
    {
      delayedStart = object["targetTime"];
    }
    runningProgram = selectedProgram;
    running = true;
    request->send(200, "text/json", "Ok");
  });
  server.on("/ui/pause", HTTP_GET, [](AsyncWebServerRequest *request) {
    running = false;
    request->send(200, "text/json", "Ok");
  });
  server.on("/ui/stop", HTTP_GET, [](AsyncWebServerRequest *request) {
    running = false;
    currentState = State::OFF;
    request->send(200, "text/json", "Ok");
  });
  server.on("/ui/reset", HTTP_GET, [](AsyncWebServerRequest *request) {
    programs.clear();
    readConfig();
    selectedProgram = programs[0];
    Setpoint = selectedProgram.stateTemps[0];
    request->send(200, "text/plain", "Ok");
  });
  server.onNotFound([&](AsyncWebServerRequest *request) {
    if (!handleFileRead(request)) {
      request->send(404, "text/plain", "FileNotFound");
    }
  });
  server.begin();
}

void updateDisplay()
{
  update_display = false;
  time_t now = time(nullptr);
  struct tm * timeinfo;
  timeinfo = localtime(&now);
  int totalRuntime = running ? (millis() - startTime) / 1000 : 0;
  int remaining = running ? totalRemaining - totalRuntime : 0;
  int hours = remaining / (60 * 60);
  int mins = remaining / (60);
  int secs = remaining;
  display.clearDisplay();
  display.setCursor(0,0);
  display.setTextSize(1);
  display.println(selectedProgram.name);
  display.setCursor(0,15);
  display.printf("%02d:%02d", timeinfo->tm_hour, timeinfo->tm_min);
  display.setCursor(16,26);
  display.setTextSize(2);
  display.printf("%02d:%02d:%02d", hours, mins % 60, secs % 60);
  display.setTextSize(1);
  display.setCursor(0, 54);
  if (currentState == State::DELAYED_START)
    display.println("Delayed Start");
  else if (currentState == State::PREMIX)
    display.println("Pre-Mix");
  else if (currentState == State::MIX1)
    display.println("Mix #1");
  else if (currentState == State::RISE1)
    display.println("Rest #1");
  else if (currentState == State::MIX2)
    display.println("Mix #2");
  else if (currentState == State::RISE2)
    display.println("Rest #2");
  else if (currentState == State::BAKE)
    display.println("Bake");
  else if (currentState == State::DONE)
    display.println("Done");

  display.setCursor(88, 54);
  display.printf("%d%%", dutyCycle * 10);
  if (digitalRead(HEAT_PIN) == HIGH) {
    display.setCursor(110, 54);
    display.println("H");
  }
  if (digitalRead(MOTO_PIN) == HIGH) {
    display.setCursor(120, 54);
    display.println("M");
  }
  display.display(); 

}

void loop() {
  start.loop();
  stop.loop();
  inc.loop();
  dec.loop();
  if (wifi_init) ArduinoOTA.handle();
  if (running) {
    int runTime = currentState == State::OFF ? 0 : (millis() - stateTime) / 1000;
    if (currentState == State::OFF) {
      startTime = millis();
      resetTimeRemaining();
      currentState = State::DELAYED_START;
      stateTime = millis();
      Serial.println("Checking delayed start...");
      run_pid_calc = true;
    } else if (currentState == State::DELAYED_START) {
      time_t now = time(nullptr);
      Setpoint = 4096;
      if (delayedStart == 0 || now > delayedStart) {
        currentState = State::PREMIX;
        stateTime = millis();
        Serial.println("Starting mix...");
        motorStart = millis();
        run_pid_calc = true;
      }
    } else if (currentState == State::PREMIX) {
      if (runTime >= getStateEnd()) {
        currentState = State::MIX1;
        stateTime = millis();
        Serial.println("Starting mix...");
        motorStart = millis();
        run_pid_calc = true;
      } else {
        long ms = millis() % 2000;
        digitalWrite(MOTO_PIN, ms < 300 ? HIGH : LOW);
      }
    } else if (currentState == State::MIX1) {
      if (runTime >= getStateEnd()) {
        digitalWrite(MOTO_PIN, LOW);
        currentState = State::RISE1;
        stateTime = millis();
        Serial.println("Starting rise 1...");
        run_pid_calc = true;
      } else {
        // See how long the motor has been running for.
        // If more than 90 seconds then give the motor
        // a rest for 10 seconds, before continuing.
        int delta = (millis() - motorStart) / 1000;
        digitalWrite(MOTO_PIN, delta < 90);
        if (delta > 100) {
          motorStart = millis();
        }
      }
    } else if (currentState == State::RISE1) {
      int val = digitalRead(START_PIN);
      if (runTime >= getStateEnd()) {
        currentState = State::MIX2;
        stateTime = millis();
        Serial.println("Starting mix 2...");
        run_pid_calc = true;
      }
    } else if (currentState == State::MIX2) {
      if (runTime >= getStateEnd()) {
        digitalWrite(MOTO_PIN, LOW);
        currentState = State::RISE2;
        stateTime = millis();
        Serial.println("Starting rise 2...");
        run_pid_calc = true;
      } else {
        // See how long the motor has been running for.
        // If more than 90 seconds then give the motor
        // a rest for 10 seconds, before continuing.
        int delta = (millis() - motorStart) / 1000;
        digitalWrite(MOTO_PIN, delta < 90);
        if (delta > 100) {
          motorStart = millis();
        }
      }
    } else if (currentState == State::RISE2) {
      int val = digitalRead(START_PIN);
      if (runTime >= getStateEnd()) {
        currentState = State::BAKE;
        stateTime = millis();
        Serial.println("Starting bake...");
        run_pid_calc = true;
      }
    } else if (currentState == State::BAKE) {
      if (runTime >= getStateEnd()) {
        digitalWrite(MOTO_PIN, LOW);
        digitalWrite(HEAT_PIN, LOW);
        currentState = State::DONE;
        stateTime = millis();
        Serial.println("Done...");
        running = false;
      }
    }
  }

  Input = analogRead(RT1_PIN);
  //if (run_pid_calc && currentState != State::OFF) {
  if (run_pid_calc) {
    run_pid_calc = false;
    int value = (Input - Setpoint) / 50;
    dutyCycle = value > 0 ? min(value, 9) : 0;
  }

  if (currentState != State::OFF && currentState != State::DONE) {
    long seconds = (millis() / 1000) % 30;
    digitalWrite(HEAT_PIN, seconds < (dutyCycle * 3));
  } else {
    digitalWrite(HEAT_PIN, LOW);
    digitalWrite(MOTO_PIN, LOW);
    Setpoint = 4096;
  }

  if (update_display) updateDisplay();
}