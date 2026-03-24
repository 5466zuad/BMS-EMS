#!/usr/bin/env python3
"""
🚨 報警防禦系統 (Alerter)
24小時監聽 MQTT，當電壓低於 3.2V 時觸發紅色警報！
"""
import json
import paho.mqtt.client as mqtt
import time

# 顏色代碼，讓終端機輸出更炫酷
RED = "\033[91m"
GREEN = "\033[92m"
YELLOW = "\033[93m"
RESET = "\033[0m"

def on_connect(client, userdata, flags, rc):
    print(f"{YELLOW}🤖 [Alerter] 報警防禦系統已啟動，正在嚴密監視 MQTT 總線...{RESET}")
    client.subscribe("bms/data")

def on_message(client, userdata, msg):
    try:
        data = json.loads(msg.payload.decode())
        voltage = float(data.get("voltage", 0))
        soc = float(data.get("soc", 0))
        
        # 核心報警邏輯
        if voltage <= 3.2:
            print(f"\n{RED}{'='*60}{RESET}")
            print(f"{RED}🚨 [緊急報警] 檢測到電池欠壓危險！{RESET}")
            print(f"{RED}   👉 當前電壓: {voltage}V (極限閾值: 3.2V){RESET}")
            print(f"{RED}   👉 當前電量: {soc}%{RESET}")
            print(f"{RED}   [自動防禦] 系統正在下發「緊急切斷」指令至硬件端！{RESET}")
            print(f"{RED}{'='*60}{RESET}\n")
            
            # 【自動化控制核心】：檢測到異常，主動下發切斷
            client.publish("ems/bms/control", json.dumps({"command": "cut_off"}))
            
            time.sleep(1) # 防止日誌刷太快，這裡稍微節流
        elif voltage >= 4.1:
            print(f"{YELLOW}⚡ [預警] 電壓處於高位: {voltage}V，接近滿充狀態。{RESET}")
        else:
            print(f"{GREEN}✅ [健康] 電池工作在安全區間: {voltage}V (SOC: {soc}%){RESET}")
            
    except Exception as e:
        pass

if __name__ == "__main__":
    client = mqtt.Client(client_id="bms_alerter")
    client.on_connect = on_connect
    client.on_message = on_message

    try:
        client.connect("127.0.0.1", 1883, 60)
        client.loop_forever()
    except KeyboardInterrupt:
        print(f"\n{YELLOW}🛑 報警系統手動關閉。{RESET}")
