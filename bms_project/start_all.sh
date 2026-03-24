#!/bin/bash
# BMS Project 一鍵啟動腳本cd /home/pum/下载/TXTX/bms_project/
#./start_all.sh
#./alerter.py
## 1. 加載虛擬 CAN 內核模塊
#sudo modprobe vcan

# 2. 創建一個名為 vcan0 的虛擬設備
#sudo ip link add dev vcan0 type vcan

# 3. 啟動該設備
#sudo ip link set up vcan0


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
