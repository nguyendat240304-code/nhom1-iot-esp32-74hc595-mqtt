#ifndef CONFIG_H
#define CONFIG_H

// ============================================================================
// 1. Cấu hình Wi-Fi (Wokwi Simulator dùng SSID "Wokwi-GUEST", không mật khẩu)
// ============================================================================
#define WIFI_SSID           "Wokwi-GUEST"
#define WIFI_PASSWORD       ""
#define WIFI_TIMEOUT_MS     20000UL

// ============================================================================
// 2. Cấu hình MQTT Broker & Định danh thiết bị
// Lưu ý: Đổi DEVICE_ID (ví dụ "node-nguyendat") nếu muốn tách riêng topic nhóm
// ============================================================================
#define MQTT_HOST           "broker.emqx.io"
#define MQTT_PORT           1883
#define DEVICE_ID           "node-A"
#define MQTT_BUFFER_SIZE    512

// ============================================================================
// 3. Chân giao tiếp ESP32 -> 74HC595 (khớp diagram.json: D14, D12, D13)
// ============================================================================
#define PIN_SER             14    // GPIO14 (D14) -> DS   (Serial Data In)
#define PIN_SRCLK           12    // GPIO12 (D12) -> SHCP (Shift Register Clock)
#define PIN_RCLK            13    // GPIO13 (D13) -> STCP (Storage / Latch Clock)

// ============================================================================
// 4. Quy mô kênh mở rộng (2 chip 74HC595 nối daisy-chain = 16 kênh)
// ============================================================================
#define NUM_SHIFT_CHIPS     2
#define CHANNELS_PER_CHIP   8
#define TOTAL_CHANNELS      (NUM_SHIFT_CHIPS * CHANNELS_PER_CHIP)

#endif // CONFIG_H
