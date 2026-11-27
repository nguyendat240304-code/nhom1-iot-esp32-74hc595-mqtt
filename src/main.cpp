/**
 * ESP32 + 2x 74HC595 + MQTT — Điều khiển 16 kênh LED / Relay
 *
 * Cấu trúc chương trình theo sơ đồ bản đồ hàm trên slide:
 *   1. include/config.h          -> Khai báo Wi-Fi, MQTT Broker, chân GPIO
 *   2. writeShift / setLed / ... -> Điều khiển thanh ghi dịch 74HC595 (16-bit)
 *   3. connectWifi()             -> Kết nối mạng Wi-Fi
 *   4. connectMqtt()             -> Đăng ký MQTT Broker, subscribe lệnh & báo status
 *   5. setup()                   -> Khởi tạo GPIO, Serial, callback MQTT
 *   6. loop()                    -> Giữ kết nối MQTT + xử lý nhấp nháy không chặn luồng
 *   7. handleMqtt()              -> Parse JSON & thực thi action (on/off/toggle/blink/clear/set/setMany)
 */

#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include "config.h"

// ============================================================================
// Biến toàn cục & Đối tượng mạng
// ============================================================================
WiFiClient wifiClient;
PubSubClient mqtt(wifiClient);

uint16_t ledMask = 0x0000;  // Trạng thái 16 kênh (bit 0 = LED0 ... bit 15 = LED15)

// Trạng thái nhấp nháy không chặn luồng (non-blocking blink)
struct BlinkState {
  bool active = false;
  int channel = -1;
  bool currentLevel = false;
  unsigned long stopAtMs = 0;
  unsigned long lastToggleMs = 0;
  unsigned long halfPeriodMs = 250;
} blinkState;

unsigned long lastWifiRetryMs = 0;
unsigned long lastMqttRetryMs = 0;

String topicLight;
String topicStatus;

// Khai báo nguyên mẫu hàm
void handleMqtt(char* topic, byte* payload, unsigned int length);
void publishStatus(const char* lastAction = "init");

// ============================================================================
// ② Điều khiển 74HC595 — writeShift / setLed / toggleLed / clearAll / startBlink
// ============================================================================

/**
 * Đẩy 16-bit trạng thái ra 2 chip 74HC595 mắc nối tiếp (daisy-chain).
 * - Byte cao (bit 15..8) đi vào trước -> tràn qua Q7S sang SR2 (LED8..LED15).
 * - Byte thấp (bit 7..0) đi vào sau   -> nằm lại ở SR1 (LED0..LED7).
 */
void writeShift(uint16_t mask) {
  digitalWrite(PIN_RCLK, LOW);
  shiftOut(PIN_SER, PIN_SRCLK, MSBFIRST, (mask >> 8) & 0xFF);  // Chip 2 (SR2)
  shiftOut(PIN_SER, PIN_SRCLK, MSBFIRST, mask & 0xFF);         // Chip 1 (SR1)
  digitalWrite(PIN_RCLK, HIGH);
}

bool isValidChannel(int index) {
  return index >= 0 && index < TOTAL_CHANNELS;
}

void stopBlinkIfChannel(int index) {
  if (blinkState.active && blinkState.channel == index) {
    blinkState.active = false;
    blinkState.channel = -1;
  }
}

void setLed(uint8_t index, bool on) {
  if (!isValidChannel(index)) return;
  if (on) {
    ledMask |= (1u << index);
  } else {
    ledMask &= ~(1u << index);
  }
  writeShift(ledMask);
}

void toggleLed(uint8_t index) {
  if (!isValidChannel(index)) return;
  ledMask ^= (1u << index);
  writeShift(ledMask);
}

void clearAll() {
  blinkState.active = false;
  blinkState.channel = -1;
  ledMask = 0x0000;
  writeShift(ledMask);
}

void startBlink(int index, unsigned long durationMs, float blinkHz) {
  if (!isValidChannel(index)) return;
  if (blinkHz <= 0.1f) blinkHz = 2.0f;
  if (blinkHz > 20.0f) blinkHz = 20.0f;
  if (durationMs == 0) durationMs = 5000UL;

  unsigned long now = millis();
  blinkState.active = true;
  blinkState.channel = index;
  blinkState.currentLevel = true;
  blinkState.halfPeriodMs = (unsigned long)(500.0f / blinkHz);
  if (blinkState.halfPeriodMs < 25UL) blinkState.halfPeriodMs = 25UL;
  blinkState.lastToggleMs = now;
  blinkState.stopAtMs = now + durationMs;

  setLed((uint8_t)index, true);
}

void updateBlink() {
  if (!blinkState.active) return;

  unsigned long now = millis();
  if ((long)(now - blinkState.stopAtMs) >= 0) {
    int finishedChannel = blinkState.channel;
    blinkState.active = false;
    blinkState.channel = -1;
    setLed((uint8_t)finishedChannel, false);
    Serial.printf("[BLINK] Finished on channel %d\n", finishedChannel);
    publishStatus("blink_done");
    return;
  }

  if (now - blinkState.lastToggleMs >= blinkState.halfPeriodMs) {
    blinkState.lastToggleMs = now;
    blinkState.currentLevel = !blinkState.currentLevel;
    setLed((uint8_t)blinkState.channel, blinkState.currentLevel);
  }
}

// ============================================================================
// ③ connectWifi() — Kết nối Wi-Fi Station
// ============================================================================

void connectWifi() {
  Serial.printf("[WiFi] Connecting to \"%s\"", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD, 6);  // Kênh 6 của Wokwi-GUEST giúp kết nối tức thì

  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - start) < WIFI_TIMEOUT_MS) {
    delay(250);
    Serial.print(".");
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("[WiFi] OK | IP: %s\n", WiFi.localIP().toString().c_str());
  } else {
    Serial.println("[WiFi] FAIL (timeout, will retry in loop)");
  }
}

// ============================================================================
// ④ connectMqtt() & publishStatus() — Đăng ký Broker, Subscribe & Telemetry
// ============================================================================

/**
 * Báo trạng thái hiện tại (online + bitmask 16-bit + các kênh đang bật)
 * lên topic warehouse/<DEVICE_ID>/status.
 */
void publishStatus(const char* lastAction) {
  if (!mqtt.connected()) return;

  JsonDocument doc;
  doc["online"] = true;
  doc["deviceId"] = DEVICE_ID;
  doc["action"] = lastAction;
  doc["mask"] = ledMask;

  JsonArray active = doc["activeChannels"].to<JsonArray>();
  for (int i = 0; i < TOTAL_CHANNELS; i++) {
    if (ledMask & (1u << i)) {
      active.add(i);
    }
  }

  char buffer[256];
  size_t len = serializeJson(doc, buffer, sizeof(buffer));
  mqtt.publish(topicStatus.c_str(), (const uint8_t*)buffer, len, false);
}

void connectMqtt() {
  if (WiFi.status() != WL_CONNECTED || mqtt.connected()) return;

  uint32_t chipId = (uint32_t)(ESP.getEfuseMac() & 0xFFFFFFFFULL);
  String clientId = String("shelf-") + DEVICE_ID + "-" + String(chipId, HEX);

  Serial.printf("[MQTT] Connecting to %s:%d as %s ...\n",
                MQTT_HOST, MQTT_PORT, clientId.c_str());

  if (mqtt.connect(clientId.c_str())) {
    mqtt.subscribe(topicLight.c_str(), 1);
    publishStatus("online");
    Serial.printf("[MQTT] OK -> Subscribed: %s\n", topicLight.c_str());
    Serial.printf("[MQTT] Status topic   : %s\n", topicStatus.c_str());
  } else {
    Serial.printf("[MQTT] FAIL rc=%d\n", mqtt.state());
  }
}

// ============================================================================
// ⑦ handleMqtt() — Nhận gói tin MQTT, Parse JSON & Rẽ nhánh theo action
// ============================================================================

void handleMqtt(char* topic, byte* payload, unsigned int length) {
  Serial.printf("[MQTT] In [%s] (%u bytes): ", topic, length);
  Serial.write(payload, length);
  Serial.println();

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, payload, length);
  if (err) {
    Serial.printf("[JSON] Parse error: %s\n", err.c_str());
    return;
  }

  String action = doc["action"] | "";
  int ledIndex = doc["ledIndex"] | -1;

  if (action == "on") {
    if (!isValidChannel(ledIndex)) {
      Serial.printf("[WARN] Invalid ledIndex=%d (expected 0..%d)\n", ledIndex, TOTAL_CHANNELS - 1);
      return;
    }
    stopBlinkIfChannel(ledIndex);
    setLed((uint8_t)ledIndex, true);
    Serial.printf("[LED] Channel %d -> ON (mask=0x%04X)\n", ledIndex, ledMask);
    publishStatus("on");
  }
  else if (action == "off") {
    if (!isValidChannel(ledIndex)) {
      Serial.printf("[WARN] Invalid ledIndex=%d (expected 0..%d)\n", ledIndex, TOTAL_CHANNELS - 1);
      return;
    }
    stopBlinkIfChannel(ledIndex);
    setLed((uint8_t)ledIndex, false);
    Serial.printf("[LED] Channel %d -> OFF (mask=0x%04X)\n", ledIndex, ledMask);
    publishStatus("off");
  }
  else if (action == "toggle") {
    if (!isValidChannel(ledIndex)) {
      Serial.printf("[WARN] Invalid ledIndex=%d (expected 0..%d)\n", ledIndex, TOTAL_CHANNELS - 1);
      return;
    }
    stopBlinkIfChannel(ledIndex);
    toggleLed((uint8_t)ledIndex);
    Serial.printf("[LED] Channel %d -> TOGGLE (mask=0x%04X)\n", ledIndex, ledMask);
    publishStatus("toggle");
  }
  else if (action == "blink") {
    if (!isValidChannel(ledIndex)) {
      Serial.printf("[WARN] Invalid ledIndex=%d (expected 0..%d)\n", ledIndex, TOTAL_CHANNELS - 1);
      return;
    }
    unsigned long durationMs = doc["durationMs"] | 5000UL;
    float blinkHz = doc["blinkHz"] | 2.0f;
    startBlink(ledIndex, durationMs, blinkHz);
    Serial.printf("[LED] Channel %d -> BLINK (%lu ms @ %.1f Hz)\n", ledIndex, durationMs, blinkHz);
    publishStatus("blink");
  }
  else if (action == "clear") {
    clearAll();
    Serial.println("[LED] CLEAR ALL (mask=0x0000)");
    publishStatus("clear");
  }
  else if (action == "set") {
    blinkState.active = false;
    blinkState.channel = -1;
    uint32_t rawMask = doc["mask"] | 0u;
    ledMask = (uint16_t)(rawMask & 0xFFFFu);
    writeShift(ledMask);
    Serial.printf("[LED] SET mask=0x%04X (%u)\n", ledMask, ledMask);
    publishStatus("set");
  }
  else if (action == "setMany") {
    bool state = doc["state"].is<bool>() ? doc["state"].as<bool>() : true;
    JsonArray channels = doc["channels"].as<JsonArray>();
    if (channels.isNull()) {
      Serial.println("[WARN] setMany missing 'channels' array");
      return;
    }
    for (JsonVariant v : channels) {
      int idx = v.as<int>();
      if (isValidChannel(idx)) {
        stopBlinkIfChannel(idx);
        if (state) {
          ledMask |= (1u << idx);
        } else {
          ledMask &= ~(1u << idx);
        }
      }
    }
    writeShift(ledMask);  // Chốt đồng loạt 1 lần cho toàn bộ danh sách kênh
    Serial.printf("[LED] SET_MANY state=%s -> mask=0x%04X\n",
                  state ? "true" : "false", ledMask);
    publishStatus("setMany");
  }
  else {
    Serial.printf("[WARN] Unknown action: \"%s\"\n", action.c_str());
  }
}

// ============================================================================
// ⑤ setup() — Khởi tạo phần cứng, mạng & callback MQTT
// ============================================================================

void setup() {
  pinMode(PIN_SER, OUTPUT);
  pinMode(PIN_SRCLK, OUTPUT);
  pinMode(PIN_RCLK, OUTPUT);
  digitalWrite(PIN_SER, LOW);
  digitalWrite(PIN_SRCLK, LOW);
  digitalWrite(PIN_RCLK, LOW);
  clearAll();

  Serial.begin(115200);
  delay(300);
  Serial.println("\n================================================");
  Serial.println("  ESP32 + 2x 74HC595 + MQTT (16 Channels Demo)");
  Serial.println("================================================");

  topicLight = String("warehouse/") + DEVICE_ID + "/light";
  topicStatus = String("warehouse/") + DEVICE_ID + "/status";

  connectWifi();

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setBufferSize(MQTT_BUFFER_SIZE);
  mqtt.setCallback(handleMqtt);
  connectMqtt();
}

// ============================================================================
// ⑥ loop() — Duy trì kết nối + nhận gói tin MQTT + cập nhật hiệu ứng nháy
// ============================================================================

void loop() {
  unsigned long now = millis();

  if (WiFi.status() != WL_CONNECTED) {
    if (now - lastWifiRetryMs >= 5000UL) {
      lastWifiRetryMs = now;
      connectWifi();
    }
  } else if (!mqtt.connected()) {
    if (now - lastMqttRetryMs >= 2500UL) {
      lastMqttRetryMs = now;
      connectMqtt();
    }
  }

  mqtt.loop();
  updateBlink();
}
