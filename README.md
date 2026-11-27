# Điều khiển 16 kênh LED / Relay bằng ESP32 + 2× 74HC595 + MQTT

Dự án firmware trên nền **PlatformIO (Arduino framework)** kết hợp mô phỏng **Wokwi Simulator**, minh họa cách mở rộng **3 chân GPIO của ESP32** thành **16 ngõ ra số** thông qua **2 IC thanh ghi dịch `74HC595` mắc nối tiếp (daisy-chain)** và điều khiển từ xa theo thời gian thực qua giao thức **MQTT + JSON**.

---

## 1. Kiến trúc hệ thống

```mermaid
flowchart LR
    A["App / CLI / Python Script"] -- "MQTT Publish (JSON)\nwarehouse/node-A/light" --> B["MQTT Broker\n(broker.emqx.io:1883)"]
    B -- "Wi-Fi Subscribe\n(QoS 1)" --> C["ESP32 DevKit V1\n(D14, D12, D13)"]
    C -- "MQTT Publish\nwarehouse/node-A/status" --> B
    C -- "DS / SHCP / STCP" --> D["74HC595 #1 (SR1)\nBit 0..7 → LED 0..7"]
    D -- "Q7S → DS\n(Daisy-chain)" --> E["74HC595 #2 (SR2)\nBit 8..15 → LED 8..15"]
```

---

## 2. Cấu trúc thư mục & Giải thích mã nguồn

```text
.
├── include/
│   └── config.h                        # ① Cấu hình Wi-Fi, MQTT Broker, DEVICE_ID, chân GPIO
├── src/
│   └── main.cpp                        # ②–⑦ Toàn bộ logic điều khiển 74HC595 & MQTT
├── scripts/
│   ├── test_mqtt.py                    # Công cụ bắn lệnh MQTT & kịch bản demo tự động
│   └── schedule_demo.py                # Kịch bản điều khiển thiết bị theo lịch trình sáng/chiều/tối
├── docs/
│   └── slides/
│       └── esp32-74hc595-mqtt.html     # Bộ slide bài giảng HTML tương tác
├── diagram.json                        # Sơ đồ mạch Wokwi (ESP32 + 2×74HC595 + 16 LED)
├── wokwi.toml                          # Cấu hình Wokwi trỏ tới firmware.bin & firmware.elf
├── platformio.ini                      # Cấu hình build PlatformIO & thư viện phụ thuộc
├── requirements.txt                    # Thư viện Python cho script kiểm thử MQTT
└── README.md                           # Tài liệu hướng dẫn cấu trúc code & demo Wokwi
```

### Bản đồ các phần trong mã nguồn (`include/config.h` & `src/main.cpp`)

Mã nguồn được tách rõ thành **7 khối chức năng** bám sát sơ đồ hướng dẫn trong slide:

1. **`include/config.h` — Cấu hình hằng số phần cứng & mạng**
   - Khai báo `WIFI_SSID` (`"Wokwi-GUEST"`), `MQTT_HOST` (`"broker.emqx.io"`), `MQTT_PORT` (`1883`), `DEVICE_ID` (`"node-A"`).
   - Định nghĩa 3 chân giao tiếp `74HC595`: `PIN_SER = 14` (`DS`), `PIN_SRCLK = 12` (`SHCP`), `PIN_RCLK = 13` (`STCP`) và quy mô `TOTAL_CHANNELS = 16`.
2. **Nhóm hàm điều khiển `74HC595` (`writeShift`, `setLed`, `toggleLed`, `clearAll`, `startBlink`, `updateBlink`)**
   - Biến toàn cục `uint16_t ledMask` lưu trạng thái 16 kênh (`bit 0` → `LED0`, …, `bit 15` → `LED15`).
   - `writeShift(uint16_t mask)`: Hạ chân chốt `PIN_RCLK` xuống `LOW`, gọi `shiftOut(..., MSBFIRST, ...)` đẩy byte cao `(mask >> 8) & 0xFF` vào trước (tràn qua `Q7S` sang chip `SR2`) rồi đẩy byte thấp `mask & 0xFF` vào sau (nằm tại chip `SR1`), cuối cùng kéo `PIN_RCLK` lên `HIGH` để cập nhật đồng loạt cả 16 ngõ ra không gây nhấp nháy trung gian.
   - `startBlink()` & `updateBlink()`: Nhấp nháy kênh bất kỳ theo `durationMs` và tần số `blinkHz` bằng bộ đếm thời gian `millis()` **không chặn luồng (non-blocking)** để không làm gián đoạn `mqtt.loop()`.
3. **`connectWifi()` — Kết nối Wi-Fi**
   - Đặt ESP32 ở chế độ `WIFI_STA` và kết nối tới mạng Wi-Fi (trên Wokwi sử dụng mạng ảo `Wokwi-GUEST`).
4. **`connectMqtt()` & `publishStatus()` — Đăng ký MQTT Broker & Telemetry**
   - Sinh `clientId` duy nhất theo địa chỉ MAC của chip (`shelf-node-A-<chipId>`).
   - Subscribe topic nhận lệnh `warehouse/<DEVICE_ID>/light` với `QoS 1`.
   - Hàm `publishStatus()` gửi bản tin JSON phản hồi trạng thái hiện tại (`online`, `mask`, mảng `activeChannels`) lên topic `warehouse/<DEVICE_ID>/status` ngay khi kết nối và sau mỗi lần đổi trạng thái kênh.
5. **`setup()` — Khởi tạo hệ thống**
   - Cấu hình `OUTPUT` cho 3 chân GPIO, xóa trắng 16 kênh (`clearAll()`), mở `Serial` ở `115200 baud`, kết nối Wi-Fi, cấu hình `PubSubClient` (`bufferSize = 512`, gắn callback `handleMqtt`) và kết nối MQTT.
6. **`loop()` — Vòng lặp chính không chặn**
   - Tự động kết nối lại nếu rớt Wi-Fi/MQTT (kiểm tra theo chu kỳ bằng `millis()`), gọi `mqtt.loop()` liên tục để nhận gói tin từ broker và gọi `updateBlink()` để cập nhật hiệu ứng nháy.
7. **`handleMqtt()` — Giải mã JSON & Thực thi lệnh**
   - Dùng `ArduinoJson` đọc trường `action` và thực thi các chế độ điều khiển đơn kênh lẫn đa kênh (`on`, `off`, `toggle`, `blink`, `clear`, `set`, `setMany`).

---

## 3. Sơ đồ đấu nối phần cứng & Chuẩn chân Wokwi

Sơ đồ trong `diagram.json` tuân thủ đúng định nghĩa chân của linh kiện **`wokwi-esp32-devkit-v1`** (`D14`, `D12`, `D13`, `3V3`, `GND.1`, `GND.2`) và **`wokwi-74hc595`** (`DS`, `SHCP`, `STCP`, `Q7S`, `MR`, `OE`, `VCC`, `GND`, `Q0..Q7`):

| Nguồn (ESP32 / IC trước) | Đích (74HC595 / Tải LED) | Màu dây Wokwi | Chức năng |
| :--- | :--- | :--- | :--- |
| `esp32:D14` (GPIO 14) | `sr1:DS` | Xanh lá (`green`) | Dữ liệu nối tiếp (Serial Data In) vào chip 1 |
| `esp32:D12` (GPIO 12) | `sr1:SHCP` + `sr2:SHCP` | Vàng (`yellow`) | Xung nhịp dịch bit (Shift Clock) chung 2 chip |
| `esp32:D13` (GPIO 13) | `sr1:STCP` + `sr2:STCP` | Cam (`orange`) | Xung chốt dữ liệu ra ngõ Q (Latch) chung 2 chip |
| `sr1:Q7S` | `sr2:DS` | Xanh dương (`blue`) | Nối tầng (Daisy-chain) đẩy bit 8..15 sang chip 2 |
| `esp32:3V3` | `sr1:VCC`, `sr1:MR`, `sr2:VCC`, `sr2:MR` | Đỏ (`red`) | Cấp nguồn 3.3V & giữ chân `MR` ( Master Reset) ở mức cao |
| `esp32:GND.1` | `sr1:GND`, `sr1:OE`, `sr2:GND`, `sr2:OE` | Đen (`black`) | Mass chung & kéo `OE` (Output Enable, tích cực mức thấp) xuống GND |
| `sr1:Q0` … `sr1:Q7` | `led0:A` … `led7:A` *(mạch thật nối tiếp trở `220 Ω`)* | Xanh lá (`green`) | 8 kênh đầu (`ledIndex` `0..7` / `bit 0..7`) |
| `sr2:Q0` … `sr2:Q7` | `led8:A` … `led15:A` *(mạch thật nối tiếp trở `220 Ω`)* | Xanh dương (`blue`) | 8 kênh sau (`ledIndex` `8..15` / `bit 8..15`) |
| `led0:C` … `led15:C` | `esp32:GND.1` / `esp32:GND.2` | Đen (`black`) | Cathode của 16 LED về Mass chung |

> **Lưu ý Wokwi vs Mạch thực tế:** Trên Wokwi Simulator, các chân `Q0..Q7` nối thẳng vào Anode LED để đảm bảo độ sáng hiển thị rõ trên mọi màu LED ở mức áp `3.3V`. Khi lắp trên breadboard thật, **bắt buộc mắc nối tiếp điện trở hạn dòng `220–330 Ω`** cho mỗi LED. Với tải Relay thực tế, không nối trực tiếp chân `Q0..Q7` vào cuộn hút relay mà phải qua module relay cách ly optocoupler/transistor đệm dùng nguồn `5V` (`JD-VCC`) riêng và nối chung `GND` với ESP32.

---

## 4. Đặc tả MQTT Topic & Payload JSON

- **Broker mặc định:** `broker.emqx.io` (cổng TCP `1883`)
- **Topic nhận lệnh (Subscribe):** `warehouse/node-A/light` *(thay `node-A` bằng `DEVICE_ID` trong `include/config.h` nếu đổi tên node)*
- **Topic phản hồi trạng thái (Publish):** `warehouse/node-A/status`

### Các định dạng Payload điều khiển (`warehouse/node-A/light`)

| Lệnh (`action`) | Payload JSON mẫu | Mô tả hoạt động |
| :--- | :--- | :--- |
| **`on`** | `{"action":"on","ledIndex":7}` | Bật kênh số `7` (giữ nguyên các kênh khác) |
| **`off`** | `{"action":"off","ledIndex":7}` | Tắt kênh số `7` |
| **`toggle`** | `{"action":"toggle","ledIndex":7}` | Đảo trạng thái kênh số `7` (`ON` ↔ `OFF`) |
| **`blink`** | `{"action":"blink","ledIndex":7,"durationMs":5000,"blinkHz":2}` | Nhấp nháy kênh `7` ở tần số `2 Hz` trong `5000 ms` (không chặn luồng) |
| **`clear`** | `{"action":"clear"}` | Tắt toàn bộ 16 kênh (`mask = 0`) và dừng nhấp nháy |
| **`set`** | `{"action":"set","mask":255}` | Ghi trực tiếp bitmask 16-bit (`255 = 0x00FF` → bật 8 LED đầu `0..7`) |
| **`setMany`** | `{"action":"setMany","channels":[0,3,7,12],"state":true}` | Bật (hoặc tắt với `"state":false`) nhiều kênh cùng lúc chỉ trong 1 lần chốt |

### Bản tin phản hồi trạng thái (`warehouse/node-A/status`)

Mỗi khi kết nối thành công hoặc sau khi thực thi bất kỳ lệnh nào, ESP32 tự động publish trạng thái hiện hành:

```json
{
  "online": true,
  "deviceId": "node-A",
  "action": "setMany",
  "mask": 4233,
  "activeChannels": [0, 3, 7, 12]
}
```

---

## 5. Hướng dẫn Build & Demo với Wokwi trên VS Code

### Bước 1: Cài đặt Extension trên VS Code
1. Mở thư mục dự án bằng **VS Code**.
2. Cài đặt 2 extension được gợi ý tự động (trong `.vscode/extensions.json`):
   - **PlatformIO IDE** (`platformio.platformio-ide`)
   - **Wokwi Simulator** (`wokwi.wokwi-vscode`) — kích hoạt license miễn phí của Wokwi nếu được hỏi.

### Bước 2: Biên dịch Firmware (`firmware.bin` & `firmware.elf`)
Chạy lệnh build trong terminal của PlatformIO:

```bash
pio run
```

Sau khi biên dịch thành công, hai file `.pio/build/esp32doit-devkit-v1/firmware.bin` và `firmware.elf` sẽ được tạo đúng đường dẫn cấu hình sẵn trong `wokwi.toml`.

### Bước 3: Khởi chạy mạch mô phỏng Wokwi
1. Nhấn `Ctrl + Shift + P` (hoặc `F1` trên Windows / `Cmd + Shift + P` trên macOS).
2. Chọn **`Wokwi: Start Simulator`**.
3. Quan sát cửa sổ Serial Monitor bên dưới mạch mô phỏng cho tới khi xuất hiện:
   ```text
   [WiFi] OK | IP: 10.13.37.2
   [MQTT] OK -> Subscribed: warehouse/node-A/light
   [MQTT] Status topic   : warehouse/node-A/status
   ```

### Bước 4: Bắn lệnh MQTT & Quan sát 16 LED trên Wokwi

#### Cách 1: Dùng script Python tự động (khuyên dùng khi demo)
Cài đặt thư viện `paho-mqtt` và chạy kịch bản tự động kiểm thử lần lượt cả 7 chế độ:

```bash
pip install -r requirements.txt

# Chạy chuỗi demo tự động toàn bộ tính năng (on, toggle, set mask, setMany, blink, clear)
python scripts/test_mqtt.py --demo

# Chạy thử kịch bản điều khiển thiết bị theo lịch sáng / chiều / tối (tua nhanh)
python scripts/schedule_demo.py --simulate
```

Hoặc gửi từng lệnh riêng lẻ từ terminal:

```bash
python scripts/test_mqtt.py --action set --mask 0x00FF
python scripts/test_mqtt.py --action setMany --channels 0,3,7,12 --state true
python scripts/test_mqtt.py --action blink --index 15 --duration 4000 --hz 3
python scripts/test_mqtt.py --action clear
```

#### Cách 2: Dùng `mosquitto_pub` hoặc ứng dụng MQTTX
Kết nối tới `broker.emqx.io:1883` và publish vào topic `warehouse/node-A/light`:

```bash
# Bật 8 LED hàng đầu (SR1)
mosquitto_pub -h broker.emqx.io -t warehouse/node-A/light -m '{"action":"set","mask":255}'

# Bật đồng thời 4 kênh 0, 3, 7, 12
mosquitto_pub -h broker.emqx.io -t warehouse/node-A/light -m '{"action":"setMany","channels":[0,3,7,12],"state":true}'

# Tắt toàn bộ
mosquitto_pub -h broker.emqx.io -t warehouse/node-A/light -m '{"action":"clear"}'
```

---

## 6. Tài liệu Slide đi kèm

Mở trực tiếp file `docs/slides/esp32-74hc595-mqtt.html` bằng trình duyệt bất kỳ để xem slide bài giảng (dùng phím `←` / `→` để chuyển trang, phím `F` để bật toàn màn hình).
