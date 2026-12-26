// Smart room controller for the ESP32: occupancy detection on the chip, with a web page.
// Final-year project, De Montfort University, 2025/26. Mariusz Swistak.

#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <DHT.h>
#include <driver/i2s.h>
#include <Smart_Room_Controller_ESP32_inferencing.h>
#include "dashboard.h"
#include "secrets.h"  // copy secrets.example.h and fill in your network

// Pins
#define DHTPIN      4
#define DHTTYPE     DHT11
#define PIR_PIN     5
#define LDR_PIN     32
#define LIGHT_LED   18
#define FAN_LED     19
#define HEATER_LED  21
#define I2S_WS      25
#define I2S_SD      22
#define I2S_SCK     26
#define BUFFER_SIZE 512        // 512-sample I²S DMA buffer

// LEDC PWM channels
#define LEDC_LIGHT_CH  0
#define LEDC_FAN_CH    1
#define LEDC_HEATER_CH 2
#define LEDC_FREQ      5000
#define LEDC_RES       8       // 8-bit: duty 0–255

// Objects
DHT       dht(DHTPIN, DHTTYPE);
WebServer server(80);

// Shared data: core 1 writes, core 0 reads.
// Aligned 32-bit reads and writes are atomic on the ESP32, but the values are not
// updated together, so a reader can see a mix of old and new ones for one cycle.
// stateIdx: 0=unknown 1=empty 2=idle 3=sleeping 4=active
volatile float g_temp      = 20.0f;
volatile float g_hum       = 50.0f;
volatile int   g_motion    = 0;
volatile int   g_sound     = 0;
volatile int   g_ldr       = 0;
volatile int   g_stateIdx  = 0;
volatile bool  g_light     = false;
volatile bool  g_fan       = false;
volatile bool  g_heater    = false;
volatile long  g_lightRem  = 0;
volatile long  g_fanRem    = 0;
volatile long  g_heaterRem = 0;

static const char* STATE_LABELS[] = {
  "unknown", "empty", "idle", "sleeping", "active"
};

static int labelToIdx(const char* lbl) {
  if (strcmp(lbl, "empty")    == 0) return 1;
  if (strcmp(lbl, "idle")     == 0) return 2;
  if (strcmp(lbl, "sleeping") == 0) return 3;
  if (strcmp(lbl, "active")   == 0) return 4;
  return 0;
}

// Core-1 private variables
static int32_t       i2sBuf[BUFFER_SIZE];
static float         temperature  = 20.0f;
static float         humidity     = 50.0f;
static int           motion       = 0;
static int           soundLevel   = 0;
static int           ldrVal       = 0;
static bool          lightState   = false;
static bool          fanState     = false;
static bool          heaterState  = false;
static unsigned long lightTimer   = 0;
static unsigned long fanTimer     = 0;
static unsigned long heaterTimer  = 0;
static unsigned long lastMotionMs = 0;
static int           stateIdx     = 0;

// PIR hold, keep motion=1 for 5 s after last trigger so ML
// has time to see it
#define MOTION_HOLD_MS 5000

// Anti-flicker hold timer, 30 seconds:
static const unsigned long HOLD_TIME = 30000UL;

// Confidence threshold, 0.6:
static const float CONFIDENCE_THRESHOLD = 0.6f;

// 30-second state-transition hysteresis
// The room must look like a new state for 30 continuous seconds
// before the controller commits to it.
static int           pendingState   = 0;   // candidate new state
static unsigned long pendingStartMs = 0;   // when candidate first appeared
static const unsigned long STATE_HOLD_MS = 30000UL;  // 30 s

// PWM duty last applied (held during hold period)
static uint8_t lastLightDuty  = 255;
static uint8_t lastFanDuty    = 255;
static uint8_t lastHeaterDuty = 255;

// DHT11 low-pass filter
// Smooths DHT11 drift; 0.3 = moderate smoothing
static const float DHT_LP_ALPHA = 0.3f;

// I2S microphone: DMA fills the buffer, no CPU work per sample
static void setupI2S() {
  i2s_config_t cfg = {
    .mode                 = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX),
    .sample_rate          = 16000,
    .bits_per_sample      = I2S_BITS_PER_SAMPLE_32BIT, // INMP441: 24-bit in 32-bit frame
    .channel_format       = I2S_CHANNEL_FMT_ONLY_LEFT,  // L/R pin → GND
    .communication_format = I2S_COMM_FORMAT_I2S,
    .intr_alloc_flags     = ESP_INTR_FLAG_LEVEL1,
    .dma_buf_count        = 8,
    .dma_buf_len          = 64,
    .use_apll             = false
  };
  i2s_pin_config_t pin = {
    .bck_io_num   = I2S_SCK,
    .ws_io_num    = I2S_WS,
    .data_out_num = I2S_PIN_NO_CHANGE,
    .data_in_num  = I2S_SD
  };
  i2s_driver_install(I2S_NUM_0, &cfg, 0, NULL);
  i2s_set_pin(I2S_NUM_0, &pin);
  i2s_zero_dma_buffer(I2S_NUM_0);
}

// Sensors (core 1 only)
static void readSensors() {
  // DHT11, validate range + low-pass filter
  float t = dht.readTemperature();
  float h = dht.readHumidity();
  if (!isnan(t) && t > 1.0f && t < 60.0f)
    temperature = temperature + DHT_LP_ALPHA * (t - temperature);
  if (!isnan(h) && h > 1.0f && h < 99.0f)
    humidity    = humidity    + DHT_LP_ALPHA * (h - humidity);

  // PIR, hold HIGH for 5 s after last trigger
  if (digitalRead(PIR_PIN)) lastMotionMs = millis();
  motion = (millis() - lastMotionMs < MOTION_HOLD_MS) ? 1 : 0;

  // LDR, binary: 1 = dark, 0 = light
  ldrVal = digitalRead(LDR_PIN);

  // I2S, INMP441 24-bit in 32-bit frame
  // DC removal + RMS computation
  size_t bytes = 0;
  i2s_read(I2S_NUM_0, i2sBuf, sizeof(i2sBuf), &bytes, portMAX_DELAY);
  int n = (int)(bytes / sizeof(int32_t));
  if (n > 0) {
    // DC removal
    int64_t sum = 0;
    for (int i = 0; i < n; i++) sum += (i2sBuf[i] >> 11);
    int32_t mean = (int32_t)(sum / n);
    // RMS
    int64_t ssq = 0;
    for (int i = 0; i < n; i++) {
      int64_t s = (int64_t)(i2sBuf[i] >> 11) - mean;
      ssq += s * s;
    }
    soundLevel = (int)sqrt((double)ssq / n);
  }
}

// Inference (core 1 only). A new state needs 0.6 confidence and 30 s of agreement
static void runML() {
  float feat[EI_CLASSIFIER_DSP_INPUT_FRAME_SIZE];
  feat[0] = temperature;
  feat[1] = humidity;
  feat[2] = (float)motion;
  feat[3] = (float)soundLevel;
  feat[4] = (float)ldrVal;

  signal_t sig;
  numpy::signal_from_buffer(feat, EI_CLASSIFIER_DSP_INPUT_FRAME_SIZE, &sig);

  ei_impulse_result_t res;
  if (run_classifier(&sig, &res, false) != EI_IMPULSE_OK) return;

  // Find highest-confidence class
  float best = 0.0f;
  int   best_i = -1;
  for (size_t i = 0; i < EI_CLASSIFIER_LABEL_COUNT; i++) {
    if (res.classification[i].value > best) {
      best   = res.classification[i].value;
      best_i = (int)i;
    }
  }

  // Apply confidence threshold
  if (best >= CONFIDENCE_THRESHOLD && best_i >= 0) {
    int newState = labelToIdx(res.classification[best_i].label);

    // 30-second anti-flicker hysteresis:
    // The model must consistently classify the SAME new state
    // for 30 continuous seconds before the controller commits.
    if (newState != stateIdx) {
      // Model wants a different state than current
      if (newState == pendingState) {
        // Same candidate, check if 30 s have elapsed
        if (millis() - pendingStartMs >= STATE_HOLD_MS) {
          stateIdx = pendingState;  // Commit to new state
        }
      } else {
        // New candidate, reset the 30 s timer
        pendingState   = newState;
        pendingStartMs = millis();
      }
    } else {
      // Model agrees with current state, clear any pending
      pendingState   = stateIdx;
      pendingStartMs = millis();
    }
  }
}

// Outputs (core 1 only). Everything is off in an empty room, dimmed when idle or asleep
static long remaining(unsigned long start, unsigned long now) {
  long r = (long)HOLD_TIME - (long)(now - start);
  return r > 0 ? r / 1000L : 0L;
}

static void controlDevices() {
  unsigned long now = millis();

  bool    lightNeed  = false;
  bool    fanNeed    = false;
  bool    heaterNeed = false;
  uint8_t lightDuty  = 0;
  uint8_t fanDuty    = 0;
  uint8_t heaterDuty = 0;

  switch (stateIdx) {
    case 1: // EMPTY, all off
      break;

    case 2: // IDLE, lights 60%, HVAC −20%
      lightNeed  = (ldrVal == 1);         // dark room
      fanNeed    = (temperature > 26.0f); // fan > 26°C
      heaterNeed = (!fanNeed && temperature < 22.0f); // heater < 22°C
      lightDuty  = 153;   // 60% of 255
      fanDuty    = 204;   // 80% of 255 (HVAC −20%)
      heaterDuty = 204;   // 80% of 255
      break;

    case 3: // SLEEPING, minimal light, quiet HVAC
      lightNeed  = false;                 // no light while sleeping
      fanNeed    = (temperature > 26.0f); // fan > 26°C
      heaterNeed = (!fanNeed && temperature < 22.0f); // heater < 22°C
      fanDuty    = 128;   // 50%, quiet operation
      heaterDuty = 128;   // 50%
      break;

    case 4: // ACTIVE, full power
      lightNeed  = (ldrVal == 1);         // dark room
      fanNeed    = (temperature > 26.0f); // fan > 26°C
      heaterNeed = (!fanNeed && temperature < 22.0f); // heater < 22°C
      lightDuty  = 255;   // 100%
      fanDuty    = 255;   // 100%
      heaterDuty = 255;   // 100%
      break;

    default: // unknown, treat as idle (safe default)
      lightNeed  = (ldrVal == 1);
      fanNeed    = (temperature > 26.0f);
      heaterNeed = (!fanNeed && temperature < 22.0f);
      lightDuty  = 153;
      fanDuty    = 204;
      heaterDuty = 204;
      break;
  }

  // Remember duty when device was last needed (for hold period)
  if (lightNeed)  lastLightDuty  = lightDuty;
  if (fanNeed)    lastFanDuty    = fanDuty;
  if (heaterNeed) lastHeaterDuty = heaterDuty;

  // Sliding 30-second device hold timer
  // Prevents rapid on/off cycling of actuators
  auto holdTimer = [&](bool& state, unsigned long& timer, bool need) {
    if (need)            { state = true; timer = now; }
    else if (state && (now - timer > HOLD_TIME)) state = false;
  };
  holdTimer(lightState,  lightTimer,  lightNeed);
  holdTimer(fanState,    fanTimer,    fanNeed);
  holdTimer(heaterState, heaterTimer, heaterNeed);

  // PWM output, duty depends on occupancy state
  // ESP32 Core 3.x: ledcWrite takes pin number, not channel
  ledcWrite(LIGHT_LED,  lightState  ? lastLightDuty  : 0);
  ledcWrite(FAN_LED,    fanState    ? lastFanDuty    : 0);
  ledcWrite(HEATER_LED, heaterState ? lastHeaterDuty : 0);

  // ── Publish to shared volatile globals (atomic 32-bit writes) ──
  g_temp      = temperature;
  g_hum       = humidity;
  g_motion    = motion;
  g_sound     = soundLevel;
  g_ldr       = ldrVal;
  g_stateIdx  = stateIdx;
  g_light     = lightState;
  g_fan       = fanState;
  g_heater    = heaterState;
  g_lightRem  = lightState  ? remaining(lightTimer,  now) : 0;
  g_fanRem    = fanState    ? remaining(fanTimer,    now) : 0;
  g_heaterRem = heaterState ? remaining(heaterTimer, now) : 0;

  // Serial diagnostics
  // At most one log block a second, so printing does not hold up the loop
  static unsigned long lastSerialPrint = 0;
  if (now - lastSerialPrint >= 1000) {
    lastSerialPrint = now;
    Serial.println("========================");
    Serial.printf("TEMP: %.1f C | HUM: %.1f %%\n", temperature, humidity);
    Serial.printf("MOTION: %d | SOUND: %d | LDR: %d\n", motion, soundLevel, ldrVal);
    Serial.printf("STATE: %s\n", STATE_LABELS[stateIdx]);
    Serial.printf("LIGHT: %d (%d%%) | FAN: %d (%d%%) | HEATER: %d (%d%%)\n",
      lightState?1:0,  lightState  ? lastLightDuty*100/255  : 0,
      fanState?1:0,    fanState    ? lastFanDuty*100/255    : 0,
      heaterState?1:0, heaterState ? lastHeaterDuty*100/255 : 0);
    Serial.println("========================\n");
  }
}

// HTTP handlers (core 0)
static void handleRoot() {
  server.send_P(200, "text/html", DASHBOARD_HTML);
}

static void handleData() {
  // Snapshot volatile globals, all 32-bit atomic reads
  float _temp  = g_temp;
  float _hum   = g_hum;
  int   _mot   = g_motion;
  int   _snd   = g_sound;
  int   _ldr   = g_ldr;
  int   _si    = g_stateIdx;
  bool  _li    = g_light;
  bool  _fa    = g_fan;
  bool  _he    = g_heater;
  long  _lr    = g_lightRem;
  long  _fr    = g_fanRem;
  long  _hr    = g_heaterRem;

  // Build JSON on Core 0, no heap shared with Core 1
  char buf[256];
  snprintf(buf, sizeof(buf),
    "{\"temperature\":%.1f,\"humidity\":%.1f,"
    "\"motion\":%d,\"sound\":%d,\"ldr\":%d,"
    "\"state\":\"%s\","
    "\"light\":%s,\"fan\":%s,\"heater\":%s,"
    "\"lightRemaining\":%ld,\"fanRemaining\":%ld,\"heaterRemaining\":%ld}",
    _temp, _hum, _mot, _snd, _ldr,
    STATE_LABELS[(_si >= 0 && _si <= 4) ? _si : 0],
    _li ? "true" : "false",
    _fa ? "true" : "false",
    _he ? "true" : "false",
    _lr, _fr, _hr
  );

  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", buf);
}

// Web server task, pinned to core 0
static void webTask(void*) {
  for (;;) {
    server.handleClient();
    vTaskDelay(1 / portTICK_PERIOD_MS);
  }
}

// Setup
void setup() {
  Serial.begin(115200);
  delay(500);

  dht.begin();
  pinMode(PIR_PIN, INPUT);
  pinMode(LDR_PIN, INPUT);

  // LEDC PWM setup for dimmable actuator control
  // ESP32 Core 3.x API: ledcAttach(pin, freq, resolution)
  ledcAttach(LIGHT_LED,  LEDC_FREQ, LEDC_RES);
  ledcAttach(FAN_LED,    LEDC_FREQ, LEDC_RES);
  ledcAttach(HEATER_LED, LEDC_FREQ, LEDC_RES);

  setupI2S();

  // WiFi, non-blocking with 10 s timeout
  // System works fully offline if WiFi unavailable
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("Connecting to WiFi");
  unsigned long wifiStart = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - wifiStart < 10000) {
    delay(300);
    Serial.print(".");
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("WiFi OK, http://%s\n", WiFi.localIP().toString().c_str());
    if (MDNS.begin("smartroom"))
      Serial.println("mDNS OK, http://smartroom.local");

    server.on("/",     handleRoot);
    server.on("/data", handleData);
    server.begin();
    Serial.println("HTTP server started\n");

    // Web server pinned to Core 0
    xTaskCreatePinnedToCore(webTask, "webTask", 8192, NULL, 1, NULL, 0);
  } else {
    Serial.println("WiFi FAILED, running in OFFLINE mode");
    Serial.println("Sensors, ML and device control active on Core 1\n");
  }
}

// Main loop (core 1): sensors, inference, outputs. The I2S read sets the pace
void loop() {
  readSensors();    // ~32 ms (I2S DMA read) + DHT11
  runML();          // ~4 ms
  controlDevices(); // ~1 ms
  // No delay() needed, I2S read + DHT11 already pace the loop
}
