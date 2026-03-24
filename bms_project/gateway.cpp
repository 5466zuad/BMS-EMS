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
#include <thread>
#include <chrono>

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
// MQTT 发布器：增加對控制指令的訂閱
// ===================================================
class MqttPublisher {
private:
    struct mosquitto* mosq;
    std::string host;
    int port;
    std::string pub_topic;
    std::string sub_topic;
    int can_socket_ref; // 用於回發 CAN 指令

public:
    MqttPublisher(const std::string& h, int p, const std::string& pt, const std::string& st, int can_sk)
        : mosq(nullptr), host(h), port(p), pub_topic(pt), sub_topic(st), can_socket_ref(can_sk) {}

    ~MqttPublisher() {
        if (mosq) {
            mosquitto_disconnect(mosq);
            mosquitto_destroy(mosq);
        }
        mosquitto_lib_cleanup();
    }

    // 靜態回調函數
    static void message_callback(struct mosquitto *mosq, void *obj, const struct mosquitto_message *message) {
        MqttPublisher* publisher = (MqttPublisher*)obj;
        if (std::string((char*)message->topic) == publisher->sub_topic) {
            std::string payload((char*)message->payload);
            std::cout << "📥 [MQTT 接收] 控制指令: " << payload << std::endl;

            struct can_frame frame;
            frame.can_id = 0x200; // 控制指令 ID
            frame.can_dlc = 1;

            if (payload.find("cut_off") != std::string::npos) {
                frame.data[0] = 0x01; // 1 = 斷開
            } else if (payload.find("restore") != std::string::npos) {
                frame.data[0] = 0x00; // 0 = 恢復
            } else {
                return;
            }

            if (write(publisher->can_socket_ref, &frame, sizeof(struct can_frame)) != sizeof(struct can_frame)) {
                perror("CAN 指令發送失敗");
            } else {
                std::cout << "📤 [CAN 下發] 指令已轉發至 vcan0 (ID: 0x200)" << std::endl;
            }
        }
    }

    bool init() {
        mosquitto_lib_init();
        mosq = mosquitto_new("bms_gateway", true, this);
        if (!mosq) return false;

        mosquitto_message_callback_set(mosq, MqttPublisher::message_callback);

        if (mosquitto_connect(mosq, host.c_str(), port, 60) != MOSQ_ERR_SUCCESS) {
            return false;
        }

        mosquitto_subscribe(mosq, nullptr, sub_topic.c_str(), 1);
        mosquitto_loop_start(mosq);
        std::cout << "📡 MQTT 雙向通道已開啟 → Pub: " << pub_topic << " | Sub: " << sub_topic << std::endl;
        return true;
    }

    bool publish(const std::string& payload) {
        int rc = mosquitto_publish(mosq, nullptr, pub_topic.c_str(),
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
    MqttPublisher* publisher;
    bool is_running;

public:
    Gateway(const std::string& iface, const std::string& mqtt_host, int mqtt_port, const std::string& pub_t, const std::string& sub_t)
        : can_socket(-1), can_iface(iface), is_running(false) {
        
        // 先初始化 CAN Socket，以便傳給 Publisher
        init_can();
        publisher = new MqttPublisher(mqtt_host, mqtt_port, pub_t, sub_t, can_socket);
    }

    ~Gateway() { 
        stop(); 
        delete publisher;
    }

    bool init_can() {
        struct sockaddr_can addr;
        struct ifreq ifr;

        if ((can_socket = socket(PF_CAN, SOCK_RAW, CAN_RAW)) < 0) return false;

        strcpy(ifr.ifr_name, can_iface.c_str());
        if (ioctl(can_socket, SIOCGIFINDEX, &ifr) < 0) return false;

        memset(&addr, 0, sizeof(addr));
        addr.can_family = AF_CAN;
        addr.can_ifindex = ifr.ifr_ifindex;

        if (bind(can_socket, (struct sockaddr*)&addr, sizeof(addr)) < 0) return false;
        return true;
    }

    bool init() {
        if (can_socket < 0 && !init_can()) return false;
        std::cout << "🔌 已监听 CAN 总线: " << can_iface << std::endl;
        
        // 【新增】：啟動心跳發送線程（斷網保護基礎）
        std::thread hb_thread(&Gateway::send_heartbeat, this);
        hb_thread.detach();

        return publisher->init();
    }

    // 【新增】：每秒向總線廣播一個心跳
    void send_heartbeat() {
        struct can_frame hb_frame;
        hb_frame.can_id = 0x201; // 心跳 ID
        hb_frame.can_dlc = 1;
        hb_frame.data[0] = 0xFF; 

        while (true) {
            write(can_socket, &hb_frame, sizeof(struct can_frame));
            std::this_thread::sleep_for(std::chrono::milliseconds(1000));
        }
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

            if (publisher->publish(json)) {
                // printf("[轉發] CAN_ID=0x%X → MQTT\n", frame.can_id);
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
    const std::string PUB_TOPIC   = "bms/data";
    const std::string SUB_TOPIC   = "ems/bms/control";

    Gateway gateway(CAN_IFACE, MQTT_HOST, MQTT_PORT, PUB_TOPIC, SUB_TOPIC);

    if (!gateway.init()) {
        std::cerr << "网关初始化失败，退出。" << std::endl;
        return 1;
    }

    gateway.start();
    return 0;
}
