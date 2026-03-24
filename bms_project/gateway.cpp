#include <iostream>
#include <cstring>
#include <sstream>
#include <iomanip>
#include <unistd.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <linux/can.h>
#include <linux/can/raw.h>
// sudo apt install libmosquitto-dev
#include <mosquitto.h>

// ===================================================
// 协议解析器：CAN Raw Bytes → 工程物理量
// ===================================================
struct BmsData {
    float soc;      // %
    float voltage;  // V
    float current;  // A
    uint8_t status; // 运行状态字节
};

class CanDecoder {
public:
    // 静态工厂方法：把 8-byte CAN payload 解码回物理量
    static BmsData decode(const struct can_frame& frame) {
        BmsData data;
        uint16_t raw_soc = ((uint16_t)frame.data[0] << 8) | frame.data[1];
        uint16_t raw_vol = ((uint16_t)frame.data[2] << 8) | frame.data[3];
        uint16_t raw_cur = ((uint16_t)frame.data[4] << 8) | frame.data[5];

        data.soc     = raw_soc / 100.0f;
        data.voltage  = raw_vol / 100.0f;
        data.current  = (raw_cur / 100.0f) - 10.0f; // 配合單體 Offset
        data.status   = frame.data[6];
        return data;
    }

    // 格式化为标准 JSON 字符串（不引入 nlohmann 等三方库）
    static std::string to_json(const BmsData& d, uint32_t can_id) {
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(1);
        oss << "{"
            << "\"can_id\":\"0x" << std::hex << can_id << "\","
            << std::dec
            << "\"soc\":"     << d.soc     << ","
            << "\"voltage\":" << d.voltage << ","
            << "\"current\":" << d.current << ","
            << "\"status\":"  << (int)d.status
            << "}";
        return oss.str();
    }
};

// ===================================================
// MQTT 发布器：把 JSON 射出去
// ===================================================
class MqttPublisher {
private:
    struct mosquitto* mosq;
    std::string host;
    int port;
    std::string topic;

public:
    MqttPublisher(const std::string& h, int p, const std::string& t)
        : mosq(nullptr), host(h), port(p), topic(t) {}

    ~MqttPublisher() {
        if (mosq) {
            mosquitto_disconnect(mosq);
            mosquitto_destroy(mosq);
        }
        mosquitto_lib_cleanup();
    }

    bool init() {
        mosquitto_lib_init();
        mosq = mosquitto_new("bms_gateway", true, nullptr);
        if (!mosq) {
            std::cerr << "MQTT 客户端创建失败" << std::endl;
            return false;
        }
        if (mosquitto_connect(mosq, host.c_str(), port, 60) != MOSQ_ERR_SUCCESS) {
            std::cerr << "連接 MQTT Broker 失敗: " << host << ":" << port << std::endl;
            return false;
        }
        mosquitto_loop_start(mosq); // 啟動後台網路循環
        std::cout << "📡 MQTT 已連接並啟動循環 → " << host << ":" << port << std::endl;
        return true;
    }

    bool publish(const std::string& payload) {
        int rc = mosquitto_publish(mosq, nullptr, topic.c_str(),
                                   payload.size(), payload.c_str(), 1, false);
        return rc == MOSQ_ERR_SUCCESS;
    }
};

// ===================================================
// 核心网关：整合 CAN 监听 + 协议翻译 + MQTT 发布
// ===================================================
class Gateway {
private:
    int can_socket;
    std::string can_iface;
    MqttPublisher publisher;
    bool is_running;

public:
    Gateway(const std::string& iface, const std::string& mqtt_host, int mqtt_port, const std::string& topic)
        : can_socket(-1), can_iface(iface), publisher(mqtt_host, mqtt_port, topic), is_running(false) {}

    ~Gateway() { stop(); }

    bool init() {
        // 初始化 CAN 接收套接字
        struct sockaddr_can addr;
        struct ifreq ifr;

        if ((can_socket = socket(PF_CAN, SOCK_RAW, CAN_RAW)) < 0) {
            perror("CAN Socket 创建失败");
            return false;
        }

        strcpy(ifr.ifr_name, can_iface.c_str());
        if (ioctl(can_socket, SIOCGIFINDEX, &ifr) < 0) {
            perror("CAN 接口不存在");
            return false;
        }

        memset(&addr, 0, sizeof(addr));
        addr.can_family = AF_CAN;
        addr.can_ifindex = ifr.ifr_ifindex;

        if (bind(can_socket, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
            perror("CAN Bind 失败");
            return false;
        }

        std::cout << "🔌 已监听 CAN 总线: " << can_iface << std::endl;

        // 初始化 MQTT
        return publisher.init();
    }

    void start() {
        is_running = true;
        std::cout << "🌉 网关已启动，正在翻译并转发数据...\n" << std::endl;

        struct can_frame frame;
        while (is_running) {
            int nbytes = read(can_socket, &frame, sizeof(struct can_frame));
            if (nbytes < 0) {
                perror("CAN 读取失败");
                break;
            }
            if (nbytes < (int)sizeof(struct can_frame)) continue;

            // 【协议转换核心：Hex → JSON】
            BmsData data = CanDecoder::decode(frame);
            std::string json = CanDecoder::to_json(data, frame.can_id);

            if (publisher.publish(json)) {
                printf("[转发成功] CAN_ID=0x%X → MQTT | %s\n", frame.can_id, json.c_str());
            } else {
                std::cerr << "MQTT 发布失败，可能 Broker 断线" << std::endl;
            }
        }
    }

    void stop() {
        is_running = false;
        if (can_socket >= 0) {
            close(can_socket);
            can_socket = -1;
        }
    }
};

// ===================================================
// main：只负责参数配置和生命周期管控
// ===================================================
int main() {
    // 参数注入
    const std::string CAN_IFACE   = "vcan0";
    const std::string MQTT_HOST   = "127.0.0.1";
    const int         MQTT_PORT   = 1883;
    const std::string MQTT_TOPIC  = "bms/data";

    Gateway gateway(CAN_IFACE, MQTT_HOST, MQTT_PORT, MQTT_TOPIC);

    if (!gateway.init()) {
        std::cerr << "网关初始化失败，退出。" << std::endl;
        return 1;
    }

    gateway.start();
    return 0;
}
