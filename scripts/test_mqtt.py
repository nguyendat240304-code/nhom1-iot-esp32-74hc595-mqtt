#!/usr/bin/env python3
"""
Công cụ kiểm thử & kịch bản Demo MQTT cho dự án ESP32 + 2x 74HC595 (16 kênh LED/Relay).
Tương thích với cả paho-mqtt v1.x và v2.x.

Ví dụ chạy kịch bản demo tự động (quan sát trực tiếp trên Wokwi):
  python scripts/test_mqtt.py --demo

Ví dụ gửi từng lệnh lẻ:
  python scripts/test_mqtt.py --action on --index 7
  python scripts/test_mqtt.py --action toggle --index 7
  python scripts/test_mqtt.py --action blink --index 3 --duration 4000 --hz 3
  python scripts/test_mqtt.py --action set --mask 255
  python scripts/test_mqtt.py --action setMany --channels 0,3,7,12 --state true
  python scripts/test_mqtt.py --action clear
"""

import argparse
import json
import sys
import time

try:
    import paho.mqtt.client as mqtt
except ImportError:
    print("Thiếu thư viện paho-mqtt. Cài đặt bằng lệnh: pip install -r requirements.txt")
    sys.exit(1)


def create_mqtt_client() -> "mqtt.Client":
    if hasattr(mqtt, "CallbackAPIVersion"):
        return mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
    return mqtt.Client()


def send_payload(client: "mqtt.Client", topic: str, payload: dict) -> None:
    raw = json.dumps(payload, ensure_ascii=False)
    print(f"\n[PUB -> {topic}] {raw}")
    info = client.publish(topic, raw, qos=1)
    info.wait_for_publish(timeout=5)


def run_demo_sequence(client: "mqtt.Client", topic_light: str) -> None:
    steps = [
        ("1. Xóa toàn bộ kênh về trạng thái tắt", {"action": "clear"}, 1.5),
        ("2. Bật đơn kênh LED 0 (SR1:Q0)", {"action": "on", "ledIndex": 0}, 1.8),
        ("3. Bật đơn kênh LED 8 (SR2:Q0 - kiểm tra daisy-chain)", {"action": "on", "ledIndex": 8}, 1.8),
        ("4. Đảo trạng thái (toggle) LED 0 -> tắt", {"action": "toggle", "ledIndex": 0}, 1.8),
        ("5. Ghi bitmask 16-bit (mask=255 -> bật 8 kênh đầu 0..7)", {"action": "set", "mask": 255}, 2.2),
        ("6. Ghi bitmask xen kẽ 16 kênh (0xAAAA = 43690)", {"action": "set", "mask": 0xAAAA}, 2.2),
        ("7. Xóa tất cả trước khi bật theo danh sách", {"action": "clear"}, 1.2),
        (
            "8. Bật đồng thời 4 kênh [0, 3, 7, 12] bằng 1 gói tin setMany",
            {"action": "setMany", "channels": [0, 3, 7, 12], "state": True},
            2.5,
        ),
        (
            "9. Tắt riêng 2 kênh [3, 7] bằng setMany (giữ nguyên 0 và 12)",
            {"action": "setMany", "channels": [3, 7], "state": False},
            2.2,
        ),
        (
            "10. Nhấp nháy (blink) kênh 15 trong 3.5 giây ở tần số 3 Hz",
            {"action": "blink", "ledIndex": 15, "durationMs": 3500, "blinkHz": 3},
            4.5,
        ),
        ("11. Kết thúc demo — tắt toàn bộ 16 kênh", {"action": "clear"}, 1.5),
    ]

    print("=" * 64)
    print("  BẮT ĐẦU KỊCH BẢN DEMO TỰ ĐỘNG ESP32 + 2x 74HC595 + MQTT")
    print("=" * 64)
    for title, payload, wait_sec in steps:
        print(f"\n>>> {title}")
        send_payload(client, topic_light, payload)
        time.sleep(wait_sec)
    print("\nHoàn tất kịch bản demo!")


def parse_bool(val: str) -> bool:
    return val.strip().lower() in ("1", "true", "yes", "on")


def main() -> None:
    parser = argparse.ArgumentParser(description="MQTT Test & Demo cho ESP32 + 74HC595")
    parser.add_argument("--host", default="broker.emqx.io", help="MQTT broker host")
    parser.add_argument("--port", type=int, default=1883, help="MQTT broker port")
    parser.add_argument("--device-id", default="node-A", help="DEVICE_ID cấu hình trong config.h")
    parser.add_argument("--demo", action="store_true", help="Chạy chuỗi demo tự động tất cả tính năng")
    parser.add_argument(
        "--action",
        choices=["on", "off", "toggle", "blink", "clear", "set", "setMany"],
        help="Lệnh đơn lẻ cần gửi",
    )
    parser.add_argument("--index", type=int, default=0, help="Chỉ số kênh LED (0..15)")
    parser.add_argument("--mask", type=lambda x: int(x, 0), default=255, help="Bitmask 16-bit (hỗ trợ thập phân hoặc 0xHEX)")
    parser.add_argument("--channels", default="0,1,2,3", help="Danh sách kênh cách nhau bởi dấu phẩy cho setMany")
    parser.add_argument("--state", default="true", help="Trạng thái true/false cho setMany")
    parser.add_argument("--duration", type=int, default=5000, help="Thời lượng blink (ms)")
    parser.add_argument("--hz", type=float, default=2.0, help="Tần số blink (Hz)")

    args = parser.parse_args()
    if not args.demo and not args.action:
        parser.print_help()
        print("\nGợi ý: thêm cờ --demo để chạy kịch bản kiểm thử toàn bộ tính năng.")
        sys.exit(0)

    topic_light = f"warehouse/{args.device_id}/light"
    topic_status = f"warehouse/{args.device_id}/status"

    client = create_mqtt_client()

    def on_connect(cli, userdata, flags, rc, *extra):
        print(f"[MQTT] Đã kết nối tới {args.host}:{args.port} (rc={rc})")
        cli.subscribe(topic_status, qos=1)
        print(f"[MQTT] Đang lắng nghe phản hồi trạng thái tại: {topic_status}")

    def on_message(cli, userdata, msg):
        text = msg.payload.decode("utf-8", errors="replace")
        print(f"  [STATUS <- {msg.topic}] {text}")

    client.on_connect = on_connect
    client.on_message = on_message

    client.connect(args.host, args.port, keepalive=60)
    client.loop_start()
    time.sleep(1.0)

    try:
        if args.demo:
            run_demo_sequence(client, topic_light)
        else:
            if args.action in ("on", "off", "toggle"):
                payload = {"action": args.action, "ledIndex": args.index}
            elif args.action == "blink":
                payload = {
                    "action": "blink",
                    "ledIndex": args.index,
                    "durationMs": args.duration,
                    "blinkHz": args.hz,
                }
            elif args.action == "clear":
                payload = {"action": "clear"}
            elif args.action == "set":
                payload = {"action": "set", "mask": args.mask}
            elif args.action == "setMany":
                ch_list = [int(x.strip()) for x in args.channels.split(",") if x.strip()]
                payload = {
                    "action": "setMany",
                    "channels": ch_list,
                    "state": parse_bool(args.state),
                }
            send_payload(client, topic_light, payload)
            time.sleep(1.2)
    finally:
        client.loop_stop()
        client.disconnect()


if __name__ == "__main__":
    main()
