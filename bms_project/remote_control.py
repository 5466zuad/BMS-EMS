#!/usr/bin/env python3
import paho.mqtt.client as mqtt
import sys
import json

def send_command(command):
    client = mqtt.Client(client_id="bms_remote_op")
    try:
        client.connect("127.0.0.1", 1883, 60)
        topic = "ems/bms/control"
        payload = json.dumps({"command": command})
        
        client.publish(topic, payload)
        print(f"🚀 [遠程控制] 已下發指令: {command} -> {topic}")
        client.disconnect()
    except Exception as e:
        print(f"❌ 發送失敗: {e}")

if __name__ == "__main__":
    if len(sys.argv) < 2:
        print("用法: python3 remote_control.py [cut_off|restore]")
        sys.exit(1)
    
    cmd = sys.argv[1]
    if cmd not in ["cut_off", "restore"]:
        print("無效指令，請使用 cut_off 或 restore")
        sys.exit(1)
        
    send_command(cmd)
