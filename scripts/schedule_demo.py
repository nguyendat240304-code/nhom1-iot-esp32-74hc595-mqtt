#!/usr/bin/env python3
"""
Minh họa điều khiển thiết bị đa kênh theo lịch trình (Bài tập ứng dụng - Slide 33):
- Chế độ --simulate: Tua nhanh 4 khung giờ trong ngày (mỗi khung 3 giây) để demo trực tiếp với Wokwi.
- Chế độ mặc định  : Kiểm tra giờ hệ thống thực tế mỗi 30 giây và gửi lệnh khi chuyển khung giờ.
"""

import argparse
import datetime as dt
import json
import sys
import time

try:
    import paho.mqtt.client as mqtt
except ImportError:
    print("Thiếu thư viện paho-mqtt. Cài đặt bằng lệnh: pip install -r requirements.txt")
    sys.exit(1)


SCHEDULE_SLOTS = [
    ("06:00 - Ca sáng (Bật cụm đèn khu vực 1: kênh 0..3)", {"action": "setMany", "channels": [0, 1, 2, 3], "state": True}),
    ("12:00 - Ca chiều (Bật thêm cụm khu vực 2: kênh 8..11)", {"action": "setMany", "channels": [8, 9, 10, 11], "state": True}),
    ("18:00 - Đèn trực tối (Chỉ giữ đèn hành lang 0, 7, 8, 15)", {"action": "set", "mask": (1 << 0) | (1 << 7) | (1 << 8) | (1 << 15)}),
    ("22:00 - Đóng kho (Tắt toàn bộ thiết bị)", {"action": "clear"}),
]


def create_mqtt_client() -> "mqtt.Client":
    if hasattr(mqtt, "CallbackAPIVersion"):
        return mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
    return mqtt.Client()


def slot_for_hour(hour: int) -> int:
    if 6 <= hour < 12:
        return 0
    if 12 <= hour < 18:
        return 1
    if 18 <= hour < 22:
        return 2
    return 3


def main() -> None:
    parser = argparse.ArgumentParser(description="Điều khiển cụm kênh 74HC595 theo lịch MQTT")
    parser.add_argument("--host", default="broker.emqx.io", help="MQTT broker host")
    parser.add_argument("--port", type=int, default=1883, help="MQTT broker port")
    parser.add_argument("--device-id", default="node-A", help="DEVICE_ID của ESP32")
    parser.add_argument("--simulate", action="store_true", help="Tua nhanh 4 khung giờ để demo trên lớp")
    args = parser.parse_args()

    topic_light = f"warehouse/{args.device_id}/light"
    client = create_mqtt_client()
    client.connect(args.host, args.port, keepalive=60)
    client.loop_start()
    time.sleep(0.8)

    try:
        if args.simulate:
            print(f"[SCHEDULE DEMO] Tua nhanh 4 khung giờ -> topic {topic_light}")
            client.publish(topic_light, json.dumps({"action": "clear"}), qos=1)
            time.sleep(1.0)
            for label, payload in SCHEDULE_SLOTS:
                print(f"\n[LỊCH] {label}")
                print(f"  -> Publish: {json.dumps(payload)}")
                client.publish(topic_light, json.dumps(payload), qos=1)
                time.sleep(3.0)
            print("\nHoàn tất mô phỏng lịch trình trong ngày!")
        else:
            print(f"[SCHEDULE LIVE] Đang chạy theo giờ hệ thống -> {topic_light} (Ctrl+C để dừng)")
            last_slot = None
            while True:
                now = dt.datetime.now()
                idx = slot_for_hour(now.hour)
                if idx != last_slot:
                    label, payload = SCHEDULE_SLOTS[idx]
                    print(f"[{now:%H:%M:%S}] Áp dụng khung giờ: {label}")
                    client.publish(topic_light, json.dumps(payload), qos=1)
                    last_slot = idx
                time.sleep(30)
    except KeyboardInterrupt:
        print("\nĐã dừng bộ lập lịch.")
    finally:
        client.loop_stop()
        client.disconnect()


if __name__ == "__main__":
    main()
