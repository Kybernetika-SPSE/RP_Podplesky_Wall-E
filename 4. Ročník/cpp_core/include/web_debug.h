#pragma once

#include <atomic>
#include <chrono>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

struct TelemetrySnapshot {
    std::string mode = "NONE";
    bool dry_run = false;
    bool controls_enabled = true;
    bool watchdog_tripped = false;
    std::string watchdog_reason;
    bool cruise_active = false;
    float cruise_speed = 0.0f;

    // Pohon a enkodéry
    int left_pwm = 0;
    int right_pwm = 0;
    long long enc_left = 0;
    long long enc_right = 0;
    float left_rpm = 0.0f;
    float right_rpm = 0.0f;
    float left_speed_cms = 0.0f;
    float right_speed_cms = 0.0f;
    float dist_left_m = 0.0f;
    float dist_right_m = 0.0f;

    // Baterie (INA219 @ 0x41)
    bool battery_ok = false;
    float battery_voltage = 0.0f;
    int battery_percent = 0;

    // Health check HW bloků + smyčka
    bool hw_pca_ok = false;
    bool hw_oe_ok = false;
    bool hw_ina_ok = false;
    bool hw_enc_l_ok = false;
    bool hw_enc_r_ok = false;
    float loop_hz = 0.0f;
    double uptime_s = 0.0;

    // Metriky Jetson / Linux
    bool cpu_temp_ok = false;
    float cpu_temp_c = 0.0f;
    bool gpu_temp_ok = false;
    float gpu_temp_c = 0.0f;
    float cpu_load_pct = 0.0f;
    int ram_used_mb = 0;
    int ram_total_mb = 0;
    float ram_pct = 0.0f;
    bool wifi_ok = false;
    int wifi_dbm = 0;

    // Live tuning, PID & Web control stav
    int speed_limit_pct = 100;
    float motor_accel = 510.0f;
    int motor_deadband = 15;
    bool pid_enabled = true;
    bool pid_enc_fault = false;
    std::string pid_fault_side;
    float target_rpm_l = 0.0f;
    float target_rpm_r = 0.0f;
    float pid_kp = 2.20f;
    float pid_ki = 5.50f;
    float pid_kd = 0.05f;
    float pid_ksync = 1.20f;
    float pid_max_rpm = 95.0f;
    bool web_control_enabled = false;
    bool jog_active = false;

    // DualSense vstupy
    float lx = 0.0f;
    float ly = 0.0f;
    float rx = 0.0f;
    float ry = 0.0f;
    float l2 = 0.0f;
    float r2 = 0.0f;
    bool dpad_up = false;
    bool dpad_down = false;
    bool dpad_left = false;
    bool dpad_right = false;
    bool r1 = false;

    // Superstrike vstupy
    int ss_left_raw = 0;
    int ss_right_raw = 0;
    int ss_dir = 1;
};

struct WebDebugCallbacks {
    std::function<void()> on_estop_toggle;
    std::function<void()> on_enc_reset;
    std::function<void(int speed_limit_pct, float accel, int deadband)> on_tuning;
    std::function<void(int enabled, float kp, float ki, float kd, float ksync, float max_rpm)> on_pid;
    std::function<void(bool enabled)> on_web_mode;
    std::function<void(float left, float right, bool is_jog)> on_web_drive;
};

class WebDebugServer {
private:
    struct LogEntry {
        std::uint64_t seq = 0;
        double ts_s = 0.0;
        std::string level;
        std::string text;
    };

    int port = 8080;
    int listen_fd = -1;
    std::string admin_pin;
    std::atomic<bool> running{false};
    std::atomic<int> active_workers{0};
    std::thread server_thread;
    std::chrono::steady_clock::time_point start_time;

    mutable std::mutex state_mutex;
    TelemetrySnapshot snapshot;
    std::deque<LogEntry> logs;
    std::uint64_t next_log_seq = 1;

    WebDebugCallbacks callbacks;

    void serverLoop();
    void handleClient(int client_fd);
    std::string buildJson() const;

public:
    WebDebugServer(int listen_port, WebDebugCallbacks cbs, std::string pin = "walle2026");
    ~WebDebugServer();

    WebDebugServer(const WebDebugServer&) = delete;
    WebDebugServer& operator=(const WebDebugServer&) = delete;

    bool start();
    void stop();
    void updateTelemetry(const TelemetrySnapshot& next);
    void pushLog(const std::string& level, const std::string& message);
};
