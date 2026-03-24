#!/bin/bash
# BMS Project 一鍵啟動腳本



# 1. 清理舊進程
pkill bms_sender || true
pkill gateway || true
pkill -f mqtt_to_influx.py || true

# 2. 啟動 1F 虛擬電池
nohup ./bms_sender > sender.log 2>&1 &
echo "🔋 [1F] BmsSender 已啟動 (PID: $!)"

# 3. 啟動 2F 邊緣網關
nohup ./gateway > gateway.log 2>&1 &
echo "🌉 [2F] Gateway 已啟動 (PID: $!)"

# 4. 啟動 4F 持久化橋接器
nohup python3 mqtt_to_influx.py > bridge.log 2>&1 &
echo "🗄️ [4F] Bridge 已啟動 (PID: $!)"

echo "✨ 數據鏈路全線打通！請查看 *.log 文件獲取實時日誌。"
