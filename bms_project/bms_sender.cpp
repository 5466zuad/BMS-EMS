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
    bool is_cutoff; 
    std::chrono::steady_clock::time_point last_heartbeat_time; // 【新增】：記錄最後一次收到心跳的時間

public:
    BmsSimulator(const std::string& iface, float init_soc, float init_vol, float init_cur, uint32_t id)
        : can_socket(-1), interface_name(iface), soc(init_soc), voltage(init_vol), current(init_cur), can_id(id), is_running(false), is_cutoff(false) {
            last_heartbeat_time = std::chrono::steady_clock::now();
        }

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

        std::cout << "🚀 " << interface_name << " 已就緒！ (監聽 & 看門狗啟動)" << std::endl;
        return true;
    }

    void start() {
        if (can_socket < 0) return;
        is_running = true;

        std::thread listener(&BmsSimulator::listen_for_control, this);
        listener.detach();

        std::cout << "🔋 [單體模式] 開始發送數據...\n" << std::endl;

        while (is_running) {
            check_watchdog(); // 【核心】：每一循環檢查通訊是否大斷線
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
    // 【核心邏輯】：看門狗檢查
    void check_watchdog() {
        auto now = std::chrono::steady_clock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - last_heartbeat_time).count();
        
        if (elapsed > 3) { // 超過 3 秒沒收到網關心跳，自動切斷
            if (!is_cutoff) {
                std::cout << "\n⚠️  [看門狗報警] 失去網關通訊 (Timeout > 3s)！自動進入安全切斷狀態..." << std::endl;
                is_cutoff = true;
            }
        }
    }

    void listen_for_control() {
        struct can_frame frame;
        while (is_running) {
            int nbytes = read(can_socket, &frame, sizeof(struct can_frame));
            if (nbytes > 0) {
                if (frame.can_id == 0x201) {
                    last_heartbeat_time = std::chrono::steady_clock::now(); // 刷新心跳
                } else if (frame.can_id == 0x200) {
                    if (frame.data[0] == 0x01) {
                        std::cout << "\n🚨 [BMS 硬件] 收到緊急切斷指令！" << std::endl;
                        is_cutoff = true;
                    } else if (frame.data[0] == 0x00) {
                        std::cout << "\n✅ [BMS 硬件] 恢復繼電器閉合。" << std::endl;
                        is_cutoff = false;
                        last_heartbeat_time = std::chrono::steady_clock::now(); // 重置時間
                    }
                }
            }
        }
    }

    void update_physical_model() {
        if (is_cutoff) return; 

        if (soc > 0.0f) {
            soc -= 0.1f; 
            voltage = 3.0f + (soc / 100.0f) * 1.2f;
        } else {
            soc = 100.0f; 
        }
    }

    void send_can_frame() {
        struct can_frame frame;
        frame.can_id  = can_id;  
        frame.can_dlc = 8;      

        uint16_t pack_soc = static_cast<uint16_t>(soc * 100);
        uint16_t pack_vol = static_cast<uint16_t>(voltage * 100);
        uint16_t pack_cur = static_cast<uint16_t>((current + 10) * 100); 

        frame.data[0] = (pack_soc >> 8) & 0xFF; 
        frame.data[1] = pack_soc & 0xFF;        
        frame.data[2] = (pack_vol >> 8) & 0xFF; 
        frame.data[3] = pack_vol & 0xFF;        
        frame.data[4] = (pack_cur >> 8) & 0xFF; 
        frame.data[5] = pack_cur & 0xFF;        
        frame.data[6] = is_cutoff ? 0x00 : 0x01;  // Status Byte: 0x01=閉合, 0x00=切斷
        frame.data[7] = 0x00;  

        if (write(can_socket, &frame, sizeof(struct can_frame)) != sizeof(struct can_frame)) {
            is_running = false;
            return;
        }

        if (is_cutoff) {
            printf("[靜態] RELAY=OFF | SOC=%.2f%%, V=%.2fV\n", soc, voltage);
        } else {
            printf("[動態] RELAY=ON  | SOC=%.2f%%, V=%.2fV\n", soc, voltage);
        }
    }
};

int main() {
    // 初始化：vcan0, 100%電量, 4.2V初始電壓, -1.5A放電電流, ID 0x1A6
    BmsSimulator simulator("vcan0", 100.0f, 4.2f, -1.5f, 0x1A6);
    if (!simulator.init()) return 1;
    simulator.start();
    return 0;
}
