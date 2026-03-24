CXX      = g++
CXXFLAGS = -std=c++11 -O2 -Wall
LDFLAGS  = -lmosquitto

.PHONY: all clean setup run-bms run-gateway run-bridge

all: bms_sender gateway

# 编译 1F：虚拟 BMS 发送器
bms_sender: bms_sender.cpp
	$(CXX) $(CXXFLAGS) -o $@ $< -lpthread

# 编译 2F：边缘网关（需要 libmosquitto）
gateway: gateway.cpp
	$(CXX) $(CXXFLAGS) -o $@ $< $(LDFLAGS)

# 初始化环境（只需首次运行一次）
setup:
	sudo modprobe vcan
	sudo ip link add dev vcan0 type vcan 2>/dev/null || true
	sudo ip link set up vcan0
	@echo "✅ vcan0 已启动"
	sudo apt-get install -y mosquitto mosquitto-clients libmosquitto-dev
	pip3 install paho-mqtt influxdb-client
	@echo "✅ 依赖安装完成"

# 启动 1F（新终端中使用）
run-bms: bms_sender
	./bms_sender

# 启动 2F（新终端中使用）
run-gateway: gateway
	./gateway

# 启动 4F Python 搬磚工（新终端中使用）
run-bridge:
	python3 mqtt_to_influx.py

clean:
	rm -f bms_sender gateway
