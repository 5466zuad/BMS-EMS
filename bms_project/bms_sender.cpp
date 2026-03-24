#include <iostream>
#include <cstring>
#include <unistd.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <linux/can.h>
#include <linux/can/raw.h>
#include <thread>
#include <chrono>

// 【類封裝：BMS 虛擬模擬器 - 單體電池版】
class BmsSimulator {
private:
    int can_socket;
    std::string interface_name;
    
    // 物理模型參數
    float soc;
    float voltage;
    float current;
    uint32_t can_id;
    
    bool is_running;

public:
    BmsSimulator(const std::string& iface, float init_soc, float init_vol, float init_cur, uint32_t id)
        : can_socket(-1), interface_name(iface), soc(init_soc), voltage(init_vol), current(init_cur), can_id(id), is_running(false) {}

    ~BmsSimulator() {
        stop();
    }

    bool init() {
        struct sockaddr_can addr;
        struct ifreq ifr;

        if ((can_socket = socket(PF_CAN, SOCK_RAW, CAN_RAW)) < 0) {
            perror("Socket 端口創建失敗");
            return false;
        }

        strcpy(ifr.ifr_name, interface_name.c_str());
        if (ioctl(can_socket, SIOCGIFINDEX, &ifr) < 0) {
            perror("找不到 vcan0 接口");
            return false;
        }

        memset(&addr, 0, sizeof(addr));
        addr.can_family = AF_CAN;
        addr.can_ifindex = ifr.ifr_ifindex;

        if (bind(can_socket, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
            perror("Bind 失敗");
            return false;
        }

        std::cout << "🚀 " << interface_name << " 已就緒！" << std::endl;
        return true;
    }

    void start() {
        if (can_socket < 0) return;
        is_running = true;
        std::cout << "🔋 [單體模式] 開始發送 3.0V-4.2V 動態數據...\n" << std::endl;

        while (is_running) {
            update_physical_model();
            send_can_frame();
            std::this_thread::sleep_for(std::chrono::milliseconds(1000));
        }
    }

    void stop() {
        is_running = false;
        if (can_socket >= 0) {
            close(can_socket);
            can_socket = -1;
        }
    }

private:
    void update_physical_model() {
        if (soc > 0.0f) {
            soc -= 0.1f; 
            // 電壓隨 SOC 線性下降：100%->4.2V, 0%->3.0V
            voltage = 3.0f + (soc / 100.0f) * 1.2f;
        } else {
            soc = 100.0f; // 循環模擬
        }
    }

    void send_can_frame() {
        struct can_frame frame;
        frame.can_id  = can_id;  
        frame.can_dlc = 8;      

        // 放大 100 倍以保留兩位小數
        uint16_t pack_soc = static_cast<uint16_t>(soc * 100);
        uint16_t pack_vol = static_cast<uint16_t>(voltage * 100);
        uint16_t pack_cur = static_cast<uint16_t>((current + 10) * 100); 

        frame.data[0] = (pack_soc >> 8) & 0xFF; 
        frame.data[1] = pack_soc & 0xFF;        
        frame.data[2] = (pack_vol >> 8) & 0xFF; 
        frame.data[3] = pack_vol & 0xFF;        
        frame.data[4] = (pack_cur >> 8) & 0xFF; 
        frame.data[5] = pack_cur & 0xFF;        
        frame.data[6] = 0x01;  
        frame.data[7] = 0x00;  

        if (write(can_socket, &frame, sizeof(struct can_frame)) != sizeof(struct can_frame)) {
            is_running = false;
            return;
        }

        printf("[CAN發送] SOC=%.2f%%, V=%.2fV (ID: 0x%X)\n", soc, voltage, can_id);
    }
};

int main() {
    // 初始化：vcan0, 100%電量, 4.2V初始電壓, -1.5A放電電流, ID 0x1A6
    BmsSimulator simulator("vcan0", 100.0f, 4.2f, -1.5f, 0x1A6);
    if (!simulator.init()) return 1;
    simulator.start();
    return 0;
}
