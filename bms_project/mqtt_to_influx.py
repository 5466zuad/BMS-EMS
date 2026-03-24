#!/usr/bin/env python3
"""
4F 持久存储层 - MQTT to InfluxDB 搬磚工
订阅 MQTT 的 BMS 数据，解析 JSON 后写入 InfluxDB 时序数据库

依赖安装:
    pip install paho-mqtt influxdb-client
"""

import json
import logging
import signal
import sys
from datetime import datetime

import paho.mqtt.client as mqtt
from influxdb_client import InfluxDBClient, Point, WritePrecision
from influxdb_client.client.write_api import SYNCHRONOUS

# =====================================================
# 配置区（生产环境建议改用环境变量或配置文件）
# =====================================================
MQTT_HOST    = "127.0.0.1"
MQTT_PORT    = 1883
MQTT_TOPIC   = "bms/data"

INFLUX_URL    = "http://localhost:8086"
INFLUX_TOKEN  = "U0WeltL6FSMe4uFgiSDPZh9DqSS9dHfipErGXPN3_XyCJGue-k8WbTO47BlyhK1dw0UY3E4oJVH_EGQSONX6HQ=="   # 与 docker-compose.yml 一致
INFLUX_ORG    = "ESS_Project"
INFLUX_BUCKET = "BMS_Data"

logging.basicConfig(
    level=logging.INFO,
    format="%(asctime)s [%(levelname)s] %(message)s"
)
logger = logging.getLogger(__name__)


# =====================================================
# InfluxDB 写入器：封装所有存储逻辑
# =====================================================
class InfluxWriter:
    def __init__(self, url, token, org, bucket):
        self.bucket = bucket
        self.org = org
        self.client = InfluxDBClient(url=url, token=token, org=org)
        self.write_api = self.client.write_api(write_options=SYNCHRONOUS)
        logger.info(f"🗄️  InfluxDB 连接: {url} → 桶: {bucket}")

    def write_bms(self, payload: dict):
        """将一条 BMS JSON 载荷写入 InfluxDB"""
        try:
            point = (
                Point("bms_metrics")
                .tag("can_id", payload.get("can_id", "unknown"))
                .field("soc",     float(payload["soc"]))
                .field("voltage", float(payload["voltage"]))
                .field("current", float(payload["current"]))
                .field("status",  int(payload["status"]))
                .time(datetime.utcnow(), WritePrecision.S)
            )
            self.write_api.write(bucket=self.bucket, org=self.org, record=point)
            logger.info(f"✅ 写入成功: SOC={payload['soc']}%, V={payload['voltage']}V")
        except Exception as e:
            logger.error(f"❌ InfluxDB 写入失败: {e}")

    def close(self):
        self.client.close()


# =====================================================
# MQTT 订阅器：封装监听与回调逻辑
# =====================================================
class MqttSubscriber:
    def __init__(self, host, port, topic, writer: InfluxWriter):
        self.topic = topic
        self.writer = writer
        self.client = mqtt.Client(client_id="bms_influx_bridge")
        self.client.on_connect    = self._on_connect
        self.client.on_message    = self._on_message
        self.client.on_disconnect = self._on_disconnect

        logger.info(f"📡 连接 MQTT Broker: {host}:{port}")
        self.client.connect(host, port, keepalive=60)

    def _on_connect(self, client, userdata, flags, rc):
        if rc == 0:
            client.subscribe(self.topic, qos=1)
            logger.info(f"🔔 已订阅 Topic: {self.topic}")
        else:
            logger.error(f"MQTT 连接失败，错误码: {rc}")

    def _on_message(self, client, userdata, msg):
        """每收到一条消息就触发：解析 JSON → 写 InfluxDB"""
        try:
            payload = json.loads(msg.payload.decode("utf-8"))
            logger.debug(f"收到消息: {payload}")
            self.writer.write_bms(payload)
        except json.JSONDecodeError as e:
            logger.warning(f"JSON 解析失败: {e} | 原始: {msg.payload}")

    def _on_disconnect(self, client, userdata, rc):
        logger.warning(f"MQTT 断线 (rc={rc})，等待重连...")

    def start_loop(self):
        """阻塞运行消息循环"""
        self.client.loop_forever()

    def stop(self):
        self.client.disconnect()


# =====================================================
# main：只负责组装和生命周期管理
# =====================================================
def main():
    # 初始化写入器
    writer = InfluxWriter(INFLUX_URL, INFLUX_TOKEN, INFLUX_ORG, INFLUX_BUCKET)

    # 初始化订阅器并注入写入器
    subscriber = MqttSubscriber(MQTT_HOST, MQTT_PORT, MQTT_TOPIC, writer)

    # 优雅退出钩子
    def shutdown(sig, frame):
        logger.info("🛑 收到停止信号，正在优雅退出...")
        subscriber.stop()
        writer.close()
        sys.exit(0)

    signal.signal(signal.SIGINT,  shutdown)
    signal.signal(signal.SIGTERM, shutdown)

    logger.info("🚀 搬磚工已启动，等待 MQTT 数据...")
    subscriber.start_loop()


if __name__ == "__main__":
    main()
