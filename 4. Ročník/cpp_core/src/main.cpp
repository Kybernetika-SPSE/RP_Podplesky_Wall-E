#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <hidapi/hidapi.h>
#include <linux/hidraw.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "encoder.h"
#include "ina219.h"
#include "motor.h"
#include "pca9685.h"
#include "pid_controller.h"
#include "pins.h"
#include "sys_metrics.h"
#include "web_debug.h"

namespace fs = std::filesystem;

namespace {

// --- Control & Tuning Constants (1:1 with WALL-E DRY-RUN GUI simulator) ---

constexpr int PWM_MAX = 255;
constexpr int MOTOR_DEADBAND = 15;
constexpr float STICK_DEADZONE = 0.08f;

constexpr int SUPERSTRIKE_RAW_MIN = 300;
constexpr int SUPERSTRIKE_RAW_MAX = 720;
constexpr float SUPERSTRIKE_DEADZONE = 0.12f;
constexpr float SUPERSTRIKE_GAMMA = 2.4f;
constexpr float SUPERSTRIKE_SMOOTHING = 0.35f;
constexpr float SUPERSTRIKE_RELEASE_SMOOTHING = 0.65f;

constexpr float WHEEL_STEP = 30.0f;
constexpr float WHEEL_DECAY_DELAY_S = 0.5f;
constexpr float WHEEL_DECAY_RATE_PWM_S = 250.0f;
constexpr float WHEEL_ACTIVE_THRESHOLD = 5.0f;

constexpr float DPAD_ACCELERATION = 170.0f;
constexpr float CRUISE_ADJUST_RATE = 120.0f;
constexpr float CRUISE_TRIGGER_CANCEL_THRESHOLD = 0.10f;
constexpr float CRUISE_TRIGGER_RELEASE_THRESHOLD = 0.05f;
constexpr float MOTOR_ACCELERATION = 510.0f;

// Softwarový watchdog (ochrana proti lagu vstupního vlákna a výpadku DualSense BT / Web streamu)
constexpr std::int64_t INPUT_THREAD_TIMEOUT_MS = 500;
constexpr std::int64_t DUALSENSE_BT_TIMEOUT_MS = 300;
constexpr std::int64_t WEB_CMD_TIMEOUT_MS = 250;
constexpr float WEB_JOG_MAX_FRAC = 0.40f;
constexpr float PI_F = 3.14159265f;

// Linux evdev button codes
constexpr unsigned int CODE_BTN_Z = 0x135;    // DualSense R1 in hid-generic
constexpr unsigned int CODE_BTN_TR = 0x137;   // DualSense R1 in hid-playstation
constexpr unsigned int CODE_BTN_TL2 = 0x138;  // DualSense Create in hid-generic
constexpr unsigned int CODE_BTN_TR2 = 0x139;  // DualSense Options in hid-generic

enum class InputMode { None, Mouse, DualSense };
enum class DualSenseProfile { HidGeneric, HidPlaystation };

struct InputDevice {
    std::string name;
    std::string event_path;
    unsigned int vendor = 0;
    unsigned int product = 0;
};

struct OpenInputDevice {
    int fd = -1;
    std::string path;
    DualSenseProfile ds_profile = DualSenseProfile::HidGeneric;
};

std::atomic<bool> g_running{true};

// Superstrike shared inputs
std::atomic<int> ss_left_raw{0};
std::atomic<int> ss_right_raw{0};
std::atomic<int> ss_direction_mode{1};
std::atomic<int> ss_pending_wheel_delta{0};

// DualSense shared inputs
std::atomic<float> ds_left_stick_x{0.0f};
std::atomic<float> ds_left_stick_y{0.0f};
std::atomic<float> ds_right_stick_x{0.0f};
std::atomic<float> ds_right_stick_y{0.0f};
std::atomic<float> ds_left_trigger{0.0f};
std::atomic<float> ds_right_trigger{0.0f};
std::atomic<bool> ds_dpad_up{false};
std::atomic<bool> ds_dpad_down{false};
std::atomic<bool> ds_dpad_left{false};
std::atomic<bool> ds_dpad_right{false};
std::atomic<bool> ds_r1_pressed{false};
std::atomic<bool> ds_create_pressed{false};
std::atomic<bool> ds_options_pressed{false};
std::atomic<bool> ds_stop_chord_active{false};

std::atomic<int> estop_toggle_seq{0};
std::atomic<int> cruise_toggle_seq{0};
std::atomic<InputMode> input_mode{InputMode::None};

// Watchdog časové značky (steady_clock v ms)
std::atomic<std::int64_t> input_thread_heartbeat_ms{0};
std::atomic<std::int64_t> ds_bt_last_rx_ms{0};
std::atomic<bool> ds_bt_stream_active{false};

// Live tuning, PID & Web Control / Jog stav (sdíleno s WebDebugServer)
std::atomic<int> live_speed_limit_pct{100};
std::atomic<float> live_motor_accel{MOTOR_ACCELERATION};
std::atomic<int> live_motor_deadband{MOTOR_DEADBAND};
std::atomic<bool> live_pid_enabled{true};
std::atomic<float> live_pid_kp{2.20f};
std::atomic<float> live_pid_ki{5.50f};
std::atomic<float> live_pid_kd{0.05f};
std::atomic<float> live_pid_ksync{1.20f};
std::atomic<float> live_pid_max_rpm{walle_pins::MOTOR_MAX_RPM_DEFAULT};
std::atomic<bool> pid_reset_requested{false};
std::atomic<bool> web_control_enabled{false};
std::atomic<float> web_cmd_l{0.0f};
std::atomic<float> web_cmd_r{0.0f};
std::atomic<bool> web_cmd_is_jog{false};
std::atomic<std::int64_t> web_cmd_last_ms{0};

std::int64_t steady_now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void handle_signal(int) {
    g_running.store(false);
}

void handle_fatal_signal(int sig) {
    Pca9685::emergencyStopFromSignal();
    const char msg[] = "\n[FATAL] Pád procesu — HW E-STOP (OE=HIGH) + PCA9685 ALL_OFF aktivovány!\n";
    (void)::write(STDERR_FILENO, msg, sizeof(msg) - 1);
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}

void install_fatal_signal_handlers() {
    struct sigaction sa {};
    sa.sa_handler = handle_fatal_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESETHAND;

    const int fatal_sigs[] = {SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL};
    for (int s : fatal_sigs) {
        (void)::sigaction(s, &sa, nullptr);
    }

    std::set_terminate([]() {
        Pca9685::emergencyStopFromSignal();
        const char msg[] = "\n[FATAL] Nezachycená výjimka — HW E-STOP (OE=HIGH) aktivován!\n";
        (void)::write(STDERR_FILENO, msg, sizeof(msg) - 1);
        std::_Exit(1);
    });
}

// Bezknihovní podpora systemd sd_notify (READY=1 / WATCHDOG=1 / STOPPING=1).
// Mimo systemd (když NOTIFY_SOCKET není nastaveno) tiše nedělá nic.
void notify_systemd(const char* state) {
    const char* sock_path = std::getenv("NOTIFY_SOCKET");
    if (!sock_path || sock_path[0] == '\0') return;

    const std::size_t path_len = std::strlen(sock_path);
    struct sockaddr_un addr {};
    if (path_len >= sizeof(addr.sun_path)) return;

    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, sock_path, path_len);
    socklen_t addr_len = static_cast<socklen_t>(offsetof(struct sockaddr_un, sun_path) + path_len);
    if (addr.sun_path[0] == '@') {
        addr.sun_path[0] = '\0';  // abstract Unix domain socket
    } else {
        addr.sun_path[path_len] = '\0';
        addr_len += 1;
    }

    const int fd = ::socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return;
    (void)::sendto(fd, state, std::strlen(state), MSG_NOSIGNAL,
                   reinterpret_cast<const struct sockaddr*>(&addr), addr_len);
    ::close(fd);
}

void clear_inputs() {
    ss_left_raw.store(0);
    ss_right_raw.store(0);
    ss_pending_wheel_delta.store(0);

    ds_left_stick_x.store(0.0f);
    ds_left_stick_y.store(0.0f);
    ds_right_stick_x.store(0.0f);
    ds_right_stick_y.store(0.0f);
    ds_left_trigger.store(0.0f);
    ds_right_trigger.store(0.0f);
    ds_dpad_up.store(false);
    ds_dpad_down.store(false);
    ds_dpad_left.store(false);
    ds_dpad_right.store(false);
    ds_r1_pressed.store(false);
    ds_create_pressed.store(false);
    ds_options_pressed.store(false);
    ds_stop_chord_active.store(false);
}

void set_input_mode(InputMode mode) {
    if (input_mode.exchange(mode) == mode) return;
    clear_inputs();
    switch (mode) {
        case InputMode::Mouse:
            std::cout << "[VSTUP] Aktivní Logitech Superstrike (primární).\n";
            break;
        case InputMode::DualSense:
            std::cout << "[VSTUP] Aktivní Sony DualSense.\n";
            break;
        case InputMode::None:
            std::cout << "[VSTUP] Čekám na Superstrike nebo DualSense...\n";
            break;
    }
}

// --- Pure Math Helpers (matching simulation.py) ---

float shape_superstrike_pressure(int raw) {
    const float lin = std::clamp(
        (raw - SUPERSTRIKE_RAW_MIN) /
            static_cast<float>(SUPERSTRIKE_RAW_MAX - SUPERSTRIKE_RAW_MIN),
        0.0f, 1.0f);
    if (lin <= SUPERSTRIKE_DEADZONE) return 0.0f;
    const float rescaled = (lin - SUPERSTRIKE_DEADZONE) / (1.0f - SUPERSTRIKE_DEADZONE);
    return std::clamp(std::pow(rescaled, SUPERSTRIKE_GAMMA), 0.0f, 1.0f);
}

std::pair<int, int> apply_proportional_steering(float base_pwm, float left_stick_x) {
    const float steer = std::clamp(left_stick_x, -1.0f, 1.0f);
    if (base_pwm == 0.0f || steer == 0.0f) {
        const int v = static_cast<int>(std::clamp(base_pwm, -255.0f, 255.0f));
        return {v, v};
    }
    // Forward (base > 0): LEFT (+x) slows LEFT track, RIGHT (-x) slows RIGHT track.
    // Reverse (base < 0): inverted.
    const float eff_steer = (base_pwm > 0.0f) ? steer : -steer;
    float left = base_pwm;
    float right = base_pwm;
    if (eff_steer > 0.0f) {
        left = base_pwm * (1.0f - eff_steer);
    } else {
        right = base_pwm * (1.0f + eff_steer);
    }
    return {
        static_cast<int>(std::clamp(left, -255.0f, 255.0f)),
        static_cast<int>(std::clamp(right, -255.0f, 255.0f)),
    };
}

// --- Standard CRC-32 (IEEE 802.3) for DualSense Bluetooth HID reports ---

std::uint32_t crc32_dualsense_bt(const std::uint8_t* data, std::size_t len) {
    std::uint32_t crc = 0xFFFFFFFFu;
    auto feed = [&](std::uint8_t byte) {
        crc ^= byte;
        for (int i = 0; i < 8; ++i) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    };
    feed(0xA2);  // Bluetooth HID output report seed
    for (std::size_t i = 0; i < len; ++i) {
        feed(data[i]);
    }
    return ~crc;
}

// --- DualSense Feedback Controller (Adaptive Triggers + Rumble + LEDs) ---

using TriggerFx = std::array<std::uint8_t, 11>;

constexpr TriggerFx TRIGGER_FX_OFF           = {0x00};
constexpr TriggerFx TRIGGER_FX_ESTOP_LOCK    = {0x01, 0x00, 0xFF};
constexpr TriggerFx TRIGGER_FX_CRUISE_DETENT = {0x02, 0x05, 0x50, 0xFF};
constexpr TriggerFx TRIGGER_FX_MANUAL_R2     = {0x01, 0x18, 0x45};
constexpr TriggerFx TRIGGER_FX_MANUAL_L2     = {0x01, 0x14, 0x70};

class DualSenseFeedback {
private:
    std::string hid_path;
    bool is_bluetooth = false;
    std::uint8_t seq = 0;

    std::string sysfs_rgb_intensity;
    std::string sysfs_rgb_brightness;
    std::array<std::string, 5> sysfs_players;
    bool has_sysfs_leds = false;

    std::chrono::steady_clock::time_point last_scan{};
    std::chrono::steady_clock::time_point last_write{};
    std::chrono::steady_clock::time_point pulse_until{};
    std::uint8_t pulse_l = 0;
    std::uint8_t pulse_r = 0;

    bool bt_enhanced_init_done = false;
    bool has_last_state = false;
    TriggerFx last_r2{};
    TriggerFx last_l2{};
    std::uint8_t last_rl = 0;
    std::uint8_t last_rr = 0;
    std::array<std::uint8_t, 3> last_rgb{0, 0, 0};
    std::uint8_t last_player_mask = 0;

    void discover(std::chrono::steady_clock::time_point now) {
        if (now - last_scan < std::chrono::seconds(2)) return;
        last_scan = now;

        hid_path.clear();
        is_bluetooth = false;
        bt_enhanced_init_done = false;
        std::error_code ec;
        if (fs::exists("/sys/class/hidraw", ec)) {
            for (const auto& entry : fs::directory_iterator("/sys/class/hidraw", ec)) {
                const std::string name = entry.path().filename().string();
                if (name.rfind("hidraw", 0) != 0) continue;
                std::ifstream uev(entry.path() / "device/uevent");
                std::string line;
                while (std::getline(uev, line)) {
                    if (line.rfind("HID_ID=", 0) == 0) {
                        unsigned int bus = 0, vid = 0, pid = 0;
                        if (std::sscanf(line.c_str() + 7, "%x:%x:%x", &bus, &vid, &pid) == 3) {
                            if (vid == 0x054C && (pid == 0x0CE6 || pid == 0x0DF2)) {
                                hid_path = "/dev/" + name;
                                is_bluetooth = (bus == 0x0005);
                                break;
                            }
                        }
                    }
                }
                if (!hid_path.empty()) break;
            }
        }

        // Check if hid-playstation sysfs LEDs exist (e.g. CachyOS / newer kernels)
        has_sysfs_leds = false;
        sysfs_rgb_intensity.clear();
        sysfs_rgb_brightness.clear();
        sysfs_players.fill("");
        if (fs::exists("/sys/class/leds", ec)) {
            for (const auto& entry : fs::directory_iterator("/sys/class/leds", ec)) {
                const std::string name = entry.path().filename().string();
                const std::string suffix = ":rgb:indicator";
                if (name.size() <= suffix.size() ||
                    name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0) {
                    continue;
                }
                const std::string resolved = fs::canonical(entry.path(), ec).string();
                if (resolved.find("054C:0CE6") != std::string::npos ||
                    resolved.find("054C:0DF2") != std::string::npos ||
                    resolved.find("054c:0ce6") != std::string::npos ||
                    resolved.find("054c:0df2") != std::string::npos) {
                    const std::string prefix = name.substr(0, name.size() - suffix.size());
                    const fs::path intensity = entry.path() / "multi_intensity";
                    if (fs::exists(intensity, ec)) {
                        sysfs_rgb_intensity = intensity.string();
                        const fs::path bright = entry.path() / "brightness";
                        if (fs::exists(bright, ec)) sysfs_rgb_brightness = bright.string();
                        for (int i = 0; i < 5; ++i) {
                            const fs::path pp = fs::path("/sys/class/leds") /
                                                (prefix + ":white:player-" + std::to_string(i + 1)) /
                                                "brightness";
                            if (fs::exists(pp, ec)) sysfs_players[i] = pp.string();
                        }
                        has_sysfs_leds = true;
                        break;
                    }
                }
            }
        }
    }

    void writeSysfsLeds(const std::array<std::uint8_t, 3>& rgb, std::uint8_t player_mask) {
        if (!has_sysfs_leds) return;
        if (!sysfs_rgb_brightness.empty() && !has_last_state) {
            std::ofstream bf(sysfs_rgb_brightness);
            if (bf.is_open()) bf << "255\n";
        }
        if (rgb != last_rgb || !has_last_state) {
            std::ofstream rf(sysfs_rgb_intensity);
            if (rf.is_open()) {
                rf << static_cast<int>(rgb[0]) << ' '
                   << static_cast<int>(rgb[1]) << ' '
                   << static_cast<int>(rgb[2]) << '\n';
            }
        }
        if (player_mask != last_player_mask || !has_last_state) {
            for (int i = 0; i < 5; ++i) {
                if (!sysfs_players[i].empty()) {
                    std::ofstream pf(sysfs_players[i]);
                    if (pf.is_open()) pf << (((player_mask >> i) & 1u) ? "1\n" : "0\n");
                }
            }
        }
    }

public:
    void pulse(std::uint8_t left, std::uint8_t right, int duration_ms) {
        pulse_l = left;
        pulse_r = right;
        pulse_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(duration_ms);
    }

    void apply(const TriggerFx& r2_fx,
               const TriggerFx& l2_fx,
               std::uint8_t rumble_l,
               std::uint8_t rumble_r,
               const std::array<std::uint8_t, 3>& rgb,
               std::uint8_t player_mask,
               bool force = false) {
        const auto now = std::chrono::steady_clock::now();
        if (hid_path.empty() || !fs::exists(hid_path)) {
            discover(now);
        }

        if (now < pulse_until) {
            rumble_l = std::max(rumble_l, pulse_l);
            rumble_r = std::max(rumble_r, pulse_r);
        }

        const bool changed = !has_last_state ||
                             r2_fx != last_r2 || l2_fx != last_l2 ||
                             rumble_l != last_rl || rumble_r != last_rr ||
                             rgb != last_rgb || player_mask != last_player_mask;
        if (!force && !changed) return;
        if (!force && (now - last_write < std::chrono::milliseconds(50))) return;

        if (has_sysfs_leds) {
            writeSysfsLeds(rgb, player_mask);
        }

        if (!hid_path.empty()) {
            std::array<std::uint8_t, 47> common{};
            common[0] = 0x0F;  // rumble + haptics + R2 + L2 triggers
            // If sysfs LEDs are NOT present (Jetson hid-generic), update LEDs directly in HID report
            common[1] = has_sysfs_leds ? 0x00 : 0x14;  // 0x04 lightbar | 0x10 player LEDs
            common[2] = rumble_r;
            common[3] = rumble_l;
            std::copy(r2_fx.begin(), r2_fx.end(), common.begin() + 10);
            std::copy(l2_fx.begin(), l2_fx.end(), common.begin() + 21);
            if (!has_sysfs_leds) {
                common[43] = player_mask & 0x1F;
                common[44] = rgb[0];
                common[45] = rgb[1];
                common[46] = rgb[2];
            }

            const int fd = ::open(hid_path.c_str(), O_RDWR | O_NONBLOCK);
            if (fd >= 0) {
                // On hid-generic (Jetson kernel 5.15), DualSense over Bluetooth stays in
                // Basic HID mode and ignores 0x31 output reports until Feature Report 0x05
                // (41 bytes calibration) is read once to switch it into Enhanced BT mode.
                if (is_bluetooth && !bt_enhanced_init_done) {
                    std::array<std::uint8_t, 41> feat{};
                    feat[0] = 0x05;
                    (void)::ioctl(fd, HIDIOCGFEATURE(feat.size()), feat.data());
                    bt_enhanced_init_done = true;
                }

                if (!has_sysfs_leds) {
                    // Ensure lightbar is enabled at full brightness on hid-generic
                    common[38] = 0x02;  // valid_flag2: lightbar setup
                    common[41] = 0x02;  // DS_OUTPUT_LIGHTBAR_SETUP_LIGHT_OUT
                    common[42] = 0x00;  // led_brightness: 0x00 = HIGH
                }

                if (!is_bluetooth) {
                    std::array<std::uint8_t, 48> pkt{};
                    pkt[0] = 0x02;
                    std::copy(common.begin(), common.end(), pkt.begin() + 1);
                    (void)::write(fd, pkt.data(), pkt.size());
                } else {
                    std::array<std::uint8_t, 78> pkt{};
                    pkt[0] = 0x31;
                    pkt[1] = static_cast<std::uint8_t>((seq & 0x0F) << 4);
                    pkt[2] = 0x10;  // DS_OUTPUT_TAG
                    std::copy(common.begin(), common.end(), pkt.begin() + 3);
                    const std::uint32_t crc = crc32_dualsense_bt(pkt.data(), 74);
                    pkt[74] = static_cast<std::uint8_t>(crc & 0xFF);
                    pkt[75] = static_cast<std::uint8_t>((crc >> 8) & 0xFF);
                    pkt[76] = static_cast<std::uint8_t>((crc >> 16) & 0xFF);
                    pkt[77] = static_cast<std::uint8_t>((crc >> 24) & 0xFF);
                    (void)::write(fd, pkt.data(), pkt.size());
                    seq = static_cast<std::uint8_t>((seq + 1) & 0x0F);
                }
                ::close(fd);
            } else {
                hid_path.clear();
            }
        }

        last_r2 = r2_fx;
        last_l2 = l2_fx;
        last_rl = rumble_l;
        last_rr = rumble_r;
        last_rgb = rgb;
        last_player_mask = player_mask;
        has_last_state = true;
        last_write = now;
    }

    void resetOff() {
        pulse_until = std::chrono::steady_clock::time_point{};
        apply(TRIGGER_FX_OFF, TRIGGER_FX_OFF, 0, 0, {0, 0, 64}, 0x01, true);
    }
};

// --- Linux Input Discovery & Parsing ---

std::vector<InputDevice> list_input_devices() {
    std::ifstream devices("/proc/bus/input/devices");
    std::vector<InputDevice> result;
    if (!devices.is_open()) return result;

    InputDevice current;
    std::string line;
    auto add_current = [&]() {
        if (!current.event_path.empty()) result.push_back(current);
        current = InputDevice{};
    };

    while (std::getline(devices, line)) {
        if (line.empty()) {
            add_current();
        } else if (line.rfind("N: Name=\"", 0) == 0) {
            const auto end = line.rfind('"');
            if (end > 9) current.name = line.substr(9, end - 9);
        } else if (line.rfind("I: Bus=", 0) == 0) {
            std::sscanf(line.c_str(), "I: Bus=%*x Vendor=%x Product=%x",
                        &current.vendor, &current.product);
        } else if (line.rfind("H: Handlers=", 0) == 0) {
            std::istringstream handlers(line.substr(12));
            std::string handler;
            while (handlers >> handler) {
                if (handler.rfind("event", 0) == 0) {
                    current.event_path = "/dev/input/" + handler;
                    break;
                }
            }
        }
    }
    add_current();
    return result;
}

template <std::size_t N>
bool has_event_bit(const std::array<unsigned long, N>& bits, unsigned int code) {
    constexpr unsigned int BITS_PER_WORD = sizeof(unsigned long) * 8;
    const unsigned int word = code / BITS_PER_WORD;
    return word < bits.size() &&
           (bits[word] & (1UL << (code % BITS_PER_WORD))) != 0;
}

bool has_capability(int fd, unsigned int type, unsigned int code) {
    std::array<unsigned long, (KEY_MAX + sizeof(unsigned long) * 8) /
                                  (sizeof(unsigned long) * 8)> bits{};
    if (::ioctl(fd, EVIOCGBIT(type, sizeof(bits)), bits.data()) < 0) return false;
    return has_event_bit(bits, code);
}

DualSenseProfile detect_dualsense_profile(int fd, const std::string& event_path) {
    if (has_capability(fd, EV_KEY, BTN_DPAD_UP)) {
        return DualSenseProfile::HidPlaystation;
    }
    std::error_code ec;
    const std::string ev_name = fs::path(event_path).filename().string();
    const fs::path drv_link = fs::path("/sys/class/input") / ev_name / "device/device/driver";
    if (fs::exists(drv_link, ec)) {
        const std::string drv = fs::canonical(drv_link, ec).filename().string();
        if (drv == "playstation" || drv == "hid-playstation") {
            return DualSenseProfile::HidPlaystation;
        }
    }
    return DualSenseProfile::HidGeneric;
}

OpenInputDevice find_mouse_event() {
    for (const auto& device : list_input_devices()) {
        const bool logitech_id = device.vendor == 0x046D &&
                                 (device.product == 0xC54D || device.product == 0xC0A8);
        if (!logitech_id && device.name.find("Logitech") == std::string::npos) continue;
        const int fd = ::open(device.event_path.c_str(), O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        const bool is_mouse = has_capability(fd, EV_REL, REL_WHEEL) &&
                              has_capability(fd, EV_KEY, BTN_MIDDLE);
        if (is_mouse) return {fd, device.event_path, DualSenseProfile::HidGeneric};
        ::close(fd);
    }
    return {};
}

bool is_dualsense(const InputDevice& device) {
    const bool sony_id = device.vendor == 0x054C &&
                         (device.product == 0x0CE6 || device.product == 0x0DF2);
    return sony_id || device.name.find("DualSense") != std::string::npos;
}

OpenInputDevice find_dualsense_event() {
    for (const auto& device : list_input_devices()) {
        if (!is_dualsense(device)) continue;
        const int fd = ::open(device.event_path.c_str(), O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        const bool is_gamepad =
            has_capability(fd, EV_ABS, ABS_X) &&
            has_capability(fd, EV_ABS, ABS_Y) &&
            has_capability(fd, EV_ABS, ABS_RX) &&
            has_capability(fd, EV_ABS, ABS_RY) &&
            has_capability(fd, EV_ABS, ABS_Z) &&
            has_capability(fd, EV_ABS, ABS_RZ);
        if (is_gamepad) {
            const auto profile = detect_dualsense_profile(fd, device.event_path);
            std::cout << "[DUALSENSE] Profil: "
                      << (profile == DualSenseProfile::HidPlaystation ? "hid-playstation" : "hid-generic")
                      << " (" << device.event_path << ")\n";
            return {fd, device.event_path, profile};
        }
        ::close(fd);
    }
    return {};
}

bool input_device_is_present(const OpenInputDevice& open_device) {
    if (open_device.fd < 0) return false;
    const auto devices = list_input_devices();
    return std::any_of(devices.begin(), devices.end(),
                       [&](const InputDevice& device) {
                           return device.event_path == open_device.path;
                       });
}

bool read_axis(int fd, unsigned int code, input_absinfo& axis) {
    return ::ioctl(fd, EVIOCGABS(code), &axis) == 0 && axis.maximum > axis.minimum;
}

float stick_value(const input_absinfo& axis) {
    const float center = (axis.minimum + axis.maximum) / 2.0f;
    const float value = static_cast<float>(axis.value);
    const float normalized = value < center
        ? (center - value) / (center - axis.minimum)
        : -(value - center) / (axis.maximum - center);
    const float clamped = std::clamp(normalized, -1.0f, 1.0f);
    return std::abs(clamped) < STICK_DEADZONE ? 0.0f : clamped;
}

float trigger_value(const input_absinfo& axis) {
    return std::clamp((axis.value - axis.minimum) /
                          static_cast<float>(axis.maximum - axis.minimum),
                      0.0f, 1.0f);
}

void update_dualsense_axes(int fd, DualSenseProfile profile) {
    input_absinfo axis{};
    if (read_axis(fd, ABS_X, axis)) ds_left_stick_x.store(stick_value(axis));
    if (read_axis(fd, ABS_Y, axis)) ds_left_stick_y.store(stick_value(axis));

    if (profile == DualSenseProfile::HidPlaystation) {
        if (read_axis(fd, ABS_RX, axis)) ds_right_stick_x.store(stick_value(axis));
        if (read_axis(fd, ABS_RY, axis)) ds_right_stick_y.store(stick_value(axis));
        if (read_axis(fd, ABS_Z, axis)) ds_left_trigger.store(trigger_value(axis));
        if (read_axis(fd, ABS_RZ, axis)) ds_right_trigger.store(trigger_value(axis));
    } else {
        // hid-generic on Jetson Orin Nano kernel 5.15
        if (read_axis(fd, ABS_Z, axis)) ds_right_stick_x.store(stick_value(axis));
        if (read_axis(fd, ABS_RZ, axis)) ds_right_stick_y.store(stick_value(axis));
        if (read_axis(fd, ABS_RX, axis)) ds_left_trigger.store(trigger_value(axis));
        if (read_axis(fd, ABS_RY, axis)) ds_right_trigger.store(trigger_value(axis));
    }

    if (read_axis(fd, ABS_HAT0Y, axis)) {
        ds_dpad_up.store(axis.value < 0);
        ds_dpad_down.store(axis.value > 0);
    }
    if (read_axis(fd, ABS_HAT0X, axis)) {
        ds_dpad_left.store(axis.value < 0);
        ds_dpad_right.store(axis.value > 0);
    }
}

void handle_mouse_event(const input_event& event) {
    if (event.type == EV_REL && event.code == REL_WHEEL) {
        ss_pending_wheel_delta.fetch_add(event.value);
    } else if (event.type == EV_KEY && event.value == 1) {
        if (event.code == BTN_MIDDLE) {
            estop_toggle_seq.fetch_add(1);
        } else if (event.code == BTN_SIDE) {
            ss_direction_mode.store(-1);
        } else if (event.code == BTN_EXTRA) {
            ss_direction_mode.store(1);
        }
    }
}

void handle_dualsense_key(const input_event& event, DualSenseProfile profile) {
    if (event.value != 0 && event.value != 1) return;
    const bool pressed = (event.value == 1);

    if (profile == DualSenseProfile::HidPlaystation) {
        if (event.code == BTN_DPAD_UP) ds_dpad_up.store(pressed);
        else if (event.code == BTN_DPAD_DOWN) ds_dpad_down.store(pressed);
        else if (event.code == BTN_DPAD_LEFT) ds_dpad_left.store(pressed);
        else if (event.code == BTN_DPAD_RIGHT) ds_dpad_right.store(pressed);
        else if (event.code == CODE_BTN_TR) {
            const bool was = ds_r1_pressed.exchange(pressed);
            if (pressed && !was) cruise_toggle_seq.fetch_add(1);
        } else if (event.code == BTN_SELECT) ds_create_pressed.store(pressed);
        else if (event.code == BTN_START) ds_options_pressed.store(pressed);
    } else {
        if (event.code == CODE_BTN_Z) {
            const bool was = ds_r1_pressed.exchange(pressed);
            if (pressed && !was) cruise_toggle_seq.fetch_add(1);
        } else if (event.code == CODE_BTN_TL2) ds_create_pressed.store(pressed);
        else if (event.code == CODE_BTN_TR2) ds_options_pressed.store(pressed);
    }

    const bool chord = ds_create_pressed.load() && ds_options_pressed.load();
    const bool was_chord = ds_stop_chord_active.exchange(chord);
    if (chord && !was_chord) {
        estop_toggle_seq.fetch_add(1);
    }
}

float byte_to_stick(std::uint8_t raw) {
    const float normalized = (127.5f - static_cast<float>(raw)) / 127.5f;
    const float clamped = std::clamp(normalized, -1.0f, 1.0f);
    return std::abs(clamped) < STICK_DEADZONE ? 0.0f : clamped;
}

std::string find_dualsense_hidraw_bt() {
    std::error_code ec;
    if (!fs::exists("/sys/class/hidraw", ec)) return {};
    for (const auto& entry : fs::directory_iterator("/sys/class/hidraw", ec)) {
        const std::string name = entry.path().filename().string();
        if (name.rfind("hidraw", 0) != 0) continue;
        std::ifstream uev(entry.path() / "device/uevent");
        std::string line;
        while (std::getline(uev, line)) {
            if (line.rfind("HID_ID=", 0) == 0) {
                unsigned int bus = 0, vid = 0, pid = 0;
                if (std::sscanf(line.c_str() + 7, "%x:%x:%x", &bus, &vid, &pid) == 3) {
                    if (bus == 0x0005 && vid == 0x054C && (pid == 0x0CE6 || pid == 0x0DF2)) {
                        return "/dev/" + name;
                    }
                }
            }
        }
    }
    return {};
}

void parse_dualsense_bt_report31(const std::uint8_t* buf, ssize_t len) {
    // Sony DualSense Enhanced Bluetooth Input Report 0x31 (78 bytes)
    if (len < 11 || buf[0] != 0x31) return;

    ds_left_stick_x.store(byte_to_stick(buf[2]));
    ds_left_stick_y.store(byte_to_stick(buf[3]));
    ds_right_stick_x.store(byte_to_stick(buf[4]));
    ds_right_stick_y.store(byte_to_stick(buf[5]));
    ds_left_trigger.store(static_cast<float>(buf[6]) / 255.0f);
    ds_right_trigger.store(static_cast<float>(buf[7]) / 255.0f);

    const std::uint8_t hat = buf[9] & 0x0F;
    ds_dpad_up.store(hat == 0 || hat == 1 || hat == 7);
    ds_dpad_right.store(hat == 1 || hat == 2 || hat == 3);
    ds_dpad_down.store(hat == 3 || hat == 4 || hat == 5);
    ds_dpad_left.store(hat == 5 || hat == 6 || hat == 7);

    const std::uint8_t b1 = buf[10];
    const bool r1 = (b1 & 0x02) != 0;
    const bool was_r1 = ds_r1_pressed.exchange(r1);
    if (r1 && !was_r1) {
        cruise_toggle_seq.fetch_add(1);
    }

    const bool create = (b1 & 0x10) != 0;
    const bool options = (b1 & 0x20) != 0;
    ds_create_pressed.store(create);
    ds_options_pressed.store(options);
    const bool chord = create && options;
    const bool was_chord = ds_stop_chord_active.exchange(chord);
    if (chord && !was_chord) {
        estop_toggle_seq.fetch_add(1);
    }
}

void input_thread() {
    const bool hid_initialized = (hid_init() == 0);
    if (!hid_initialized) {
        std::cerr << "[CHYBA] HIDAPI se nepodařilo inicializovat.\n";
    }

    hid_device* hid = nullptr;
    OpenInputDevice mouse;
    OpenInputDevice dualsense;
    int ds_bt_hidraw_fd = -1;
    auto next_probe = std::chrono::steady_clock::now();
    auto next_presence_check = next_probe;
    auto last_lease = next_probe - std::chrono::seconds(10);
    unsigned char buffer[64]{};
    std::uint8_t ds_raw_buf[128]{};

    while (g_running.load()) {
        input_thread_heartbeat_ms.store(steady_now_ms(), std::memory_order_relaxed);
        const auto now = std::chrono::steady_clock::now();
        if (now >= next_probe) {
            if (hid_initialized && !hid) {
                hid = hid_open(0x046D, 0xC54D, nullptr);
                if (!hid) hid = hid_open(0x046D, 0xC0A8, nullptr);
                if (hid && hid_set_nonblocking(hid, 1) < 0) {
                    hid_close(hid);
                    hid = nullptr;
                }
            }

            if (hid) {
                if (dualsense.fd >= 0) {
                    ::close(dualsense.fd);
                    dualsense = {};
                }
                if (ds_bt_hidraw_fd >= 0) {
                    ::close(ds_bt_hidraw_fd);
                    ds_bt_hidraw_fd = -1;
                    ds_bt_stream_active.store(false, std::memory_order_relaxed);
                }
                if (mouse.fd < 0) mouse = find_mouse_event();
                set_input_mode(InputMode::Mouse);
            } else {
                if (mouse.fd >= 0) {
                    ::close(mouse.fd);
                    mouse = {};
                }
                bool newly_connected = false;
                if (dualsense.fd < 0) {
                    dualsense = find_dualsense_event();
                    newly_connected = (dualsense.fd >= 0);
                }
                set_input_mode(dualsense.fd >= 0 ? InputMode::DualSense : InputMode::None);
                if (newly_connected) {
                    update_dualsense_axes(dualsense.fd, dualsense.ds_profile);
                }
                if (dualsense.fd >= 0 && dualsense.ds_profile == DualSenseProfile::HidGeneric &&
                    ds_bt_hidraw_fd < 0) {
                    const std::string bt_path = find_dualsense_hidraw_bt();
                    if (!bt_path.empty()) {
                        ds_bt_hidraw_fd = ::open(bt_path.c_str(), O_RDONLY | O_NONBLOCK);
                        if (ds_bt_hidraw_fd >= 0) {
                            std::cout << "[DUALSENSE] Aktivní BT hidraw 0x31 vstup (" << bt_path << ")\n";
                        }
                    }
                }
            }
            next_probe = now + std::chrono::seconds(1);
        }

        if (now >= next_presence_check) {
            const InputMode mode = input_mode.load();
            if (mode == InputMode::DualSense && !input_device_is_present(dualsense)) {
                std::cerr << "[VSTUP] DualSense odpojen — zastavuji motory.\n";
                ::close(dualsense.fd);
                dualsense = {};
                if (ds_bt_hidraw_fd >= 0) {
                    ::close(ds_bt_hidraw_fd);
                    ds_bt_hidraw_fd = -1;
                    ds_bt_stream_active.store(false, std::memory_order_relaxed);
                }
                set_input_mode(InputMode::None);
                next_probe = now;
            }
            next_presence_check = now + std::chrono::milliseconds(200);
        }

        if (hid) {
            if (now - last_lease >= std::chrono::seconds(2)) {
                unsigned char report[20] = {0x11, 0xFF, 0x0C, 0x38, 0x02, 0x08};
                bool ok = (hid_write(hid, report, sizeof(report)) >= 0);
                if (ok) {
                    report[1] = 0x01;
                    ok = (hid_write(hid, report, sizeof(report)) >= 0);
                }
                if (!ok) {
                    hid_close(hid);
                    hid = nullptr;
                    if (mouse.fd >= 0) ::close(mouse.fd);
                    mouse = {};
                    set_input_mode(InputMode::None);
                } else {
                    last_lease = now;
                }
            }

            if (hid) {
                for (int i = 0; i < 64; ++i) {
                    const int size = hid_read(hid, buffer, sizeof(buffer));
                    if (size < 0) {
                        hid_close(hid);
                        hid = nullptr;
                        if (mouse.fd >= 0) ::close(mouse.fd);
                        mouse = {};
                        set_input_mode(InputMode::None);
                        break;
                    }
                    if (size == 0) break;
                    if (size >= 20 && buffer[0] == 0x11 && buffer[2] == 0x0C && buffer[3] == 0x10) {
                        const int l_raw = ((buffer[4] << 8) | buffer[5]) >> 6;
                        const int r_raw = ((buffer[6] << 8) | buffer[7]) >> 6;
                        ss_left_raw.store(l_raw);
                        ss_right_raw.store(r_raw);
                    }
                }
            }
        }

        const InputMode mode = input_mode.load();
        if (mode == InputMode::DualSense && ds_bt_hidraw_fd >= 0) {
            for (int i = 0; i < 64; ++i) {
                const ssize_t n = ::read(ds_bt_hidraw_fd, ds_raw_buf, sizeof(ds_raw_buf));
                if (n > 0) {
                    if (n >= 11 && ds_raw_buf[0] == 0x31) {
                        ds_bt_last_rx_ms.store(steady_now_ms(), std::memory_order_relaxed);
                        ds_bt_stream_active.store(true, std::memory_order_relaxed);
                        parse_dualsense_bt_report31(ds_raw_buf, n);
                    }
                } else if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                    ::close(ds_bt_hidraw_fd);
                    ds_bt_hidraw_fd = -1;
                    ds_bt_stream_active.store(false, std::memory_order_relaxed);
                    break;
                } else {
                    break;
                }
            }
        }

        const int active_fd = (mode == InputMode::Mouse) ? mouse.fd
                            : (mode == InputMode::DualSense ? dualsense.fd : -1);
        if (active_fd >= 0) {
            for (int i = 0; i < 128; ++i) {
                input_event event{};
                const ssize_t count = ::read(active_fd, &event, sizeof(event));
                if (count == static_cast<ssize_t>(sizeof(event))) {
                    if (mode == InputMode::Mouse) {
                        handle_mouse_event(event);
                    } else if (!ds_bt_stream_active.load(std::memory_order_relaxed)) {
                        // Jakmile běží BT hidraw 0x31, evdev jen vyprázdníme bez zpracování,
                        // aby nedocházelo ke zdvojeným stiskům R1 / E-STOP ani přepisování os.
                        if (event.type == EV_ABS) {
                            if (event.code == ABS_HAT0Y) {
                                ds_dpad_up.store(event.value < 0);
                                ds_dpad_down.store(event.value > 0);
                            } else if (event.code == ABS_HAT0X) {
                                ds_dpad_left.store(event.value < 0);
                                ds_dpad_right.store(event.value > 0);
                            } else {
                                update_dualsense_axes(dualsense.fd, dualsense.ds_profile);
                            }
                        } else if (event.type == EV_KEY) {
                            handle_dualsense_key(event, dualsense.ds_profile);
                        } else if (event.type == EV_SYN && event.code == SYN_DROPPED) {
                            update_dualsense_axes(dualsense.fd, dualsense.ds_profile);
                        }
                    }
                } else if (count == 0 ||
                           (count < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                    if (mode == InputMode::Mouse) {
                        ::close(mouse.fd);
                        mouse = {};
                    } else {
                        ::close(dualsense.fd);
                        dualsense = {};
                        if (ds_bt_hidraw_fd >= 0) {
                            ::close(ds_bt_hidraw_fd);
                            ds_bt_hidraw_fd = -1;
                        }
                        ds_bt_stream_active.store(false, std::memory_order_relaxed);
                    }
                    set_input_mode(InputMode::None);
                    next_probe = std::chrono::steady_clock::now();
                    break;
                } else {
                    break;
                }
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    if (hid) hid_close(hid);
    if (mouse.fd >= 0) ::close(mouse.fd);
    if (dualsense.fd >= 0) ::close(dualsense.fd);
    if (ds_bt_hidraw_fd >= 0) ::close(ds_bt_hidraw_fd);
    if (hid_initialized) hid_exit();
}

}  // namespace

int main(int argc, char** argv) {
    bool dry_run = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--dry-run") {
            dry_run = true;
        }
    }

    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);
    install_fatal_signal_handlers();

    std::cout << "======================================================\n";
    std::cout << "  WALL-E C++ Controller (PCB v2.0: PCA9685 + INA219)\n";
    if (dry_run) std::cout << "  REŽIM: --dry-run (bez zápisu na I2C / GPIO)\n";
    std::cout << "======================================================\n";

    // Pinout podle 4. Ročník/ELEKTRO/PCB_Wall-E_v.2.0/PCB.kicad_sch (konektor J2 + J27)
    Pca9685 pca(walle_pins::I2C_DEVICE, walle_pins::PCA9685_ADDR, walle_pins::ESTOP_OE_LINE);
    const bool pca_ok = pca.begin(walle_pins::PCA9685_PWM_FREQ_HZ, dry_run);

    Ina219 battery_sensor(walle_pins::I2C_DEVICE, walle_pins::INA219_ADDR);
    battery_sensor.begin(dry_run);

    Motor left_motor("LEFT", pca, walle_pins::LEFT_LPWM_CH, walle_pins::LEFT_RPWM_CH);
    Motor right_motor("RIGHT", pca, walle_pins::RIGHT_LPWM_CH, walle_pins::RIGHT_RPWM_CH);
    Encoder left_encoder("LEFT", walle_pins::LEFT_ENC_A_LINE, walle_pins::LEFT_ENC_B_LINE);
    Encoder right_encoder("RIGHT", walle_pins::RIGHT_ENC_A_LINE, walle_pins::RIGHT_ENC_B_LINE);

    left_motor.begin(dry_run);
    right_motor.begin(dry_run);
    left_encoder.begin(dry_run);
    right_encoder.begin(dry_run);

    bool controls_enabled = false;
    if (pca_ok) {
        pca.setOutputEnabled(true);
        controls_enabled = true;
    } else {
        pca.setOutputEnabled(false);
        std::cerr << "[CHYBA] PCA9685 se nepodařilo inicializovat — E-STOP zůstává ZAMKNUTÝ (HW OE = HIGH)!\n";
    }

    std::atomic<bool> enc_reset_requested{false};
    WebDebugServer* web_debug_ptr = nullptr;
    WebDebugCallbacks web_cbs;
    web_cbs.on_estop_toggle = []() { estop_toggle_seq.fetch_add(1); };
    web_cbs.on_enc_reset = [&]() { enc_reset_requested.store(true); };
    web_cbs.on_tuning = [&](int lim, float acc, int db) {
        if (lim >= 20 && lim <= 100) live_speed_limit_pct.store(lim);
        if (acc >= 100.0f && acc <= 1500.0f) live_motor_accel.store(acc);
        if (db >= 0 && db <= 40) {
            live_motor_deadband.store(db);
            left_motor.setDeadband(db);
            right_motor.setDeadband(db);
        }
        if (web_debug_ptr) {
            std::ostringstream oss;
            oss << "Live tuning: limit=" << live_speed_limit_pct.load()
                << "%, rampa=" << static_cast<int>(live_motor_accel.load())
                << " PWM/s, deadband=" << live_motor_deadband.load();
            web_debug_ptr->pushLog("INFO", oss.str());
        }
    };
    web_cbs.on_pid = [&](int enabled, float kp, float ki, float kd, float ksync, float max_rpm) {
        if (enabled == 0 || enabled == 1) {
            live_pid_enabled.store(enabled == 1);
            pid_reset_requested.store(true);
        }
        if (kp >= 0.0f && kp <= 20.0f) live_pid_kp.store(kp);
        if (ki >= 0.0f && ki <= 30.0f) live_pid_ki.store(ki);
        if (kd >= 0.0f && kd <= 5.0f) live_pid_kd.store(kd);
        if (ksync >= 0.0f && ksync <= 10.0f) live_pid_ksync.store(ksync);
        if (max_rpm >= 20.0f && max_rpm <= 250.0f) live_pid_max_rpm.store(max_rpm);
        if (web_debug_ptr) {
            std::ostringstream oss;
            oss << std::fixed << std::setprecision(2)
                << "PID " << (live_pid_enabled.load() ? "ZAP" : "VYP (Open-Loop)")
                << ": Kp=" << live_pid_kp.load()
                << " Ki=" << live_pid_ki.load()
                << " Kd=" << live_pid_kd.load()
                << " Ksync=" << live_pid_ksync.load()
                << " maxRPM=" << static_cast<int>(live_pid_max_rpm.load());
            web_debug_ptr->pushLog("INFO", oss.str());
        }
    };
    web_cbs.on_web_mode = [&](bool enabled) {
        web_control_enabled.store(enabled);
        web_cmd_l.store(0.0f);
        web_cmd_r.store(0.0f);
        web_cmd_is_jog.store(false);
        if (web_debug_ptr) {
            web_debug_ptr->pushLog("INFO", enabled ? "Záložní Web Ovládání ZAPNUTO"
                                                   : "Záložní Web Ovládání VYPNUTO");
        }
    };
    web_cbs.on_web_drive = [](float l, float r, bool is_jog) {
        web_cmd_l.store(std::clamp(l, -1.0f, 1.0f));
        web_cmd_r.store(std::clamp(r, -1.0f, 1.0f));
        web_cmd_is_jog.store(is_jog);
        web_cmd_last_ms.store(steady_now_ms(), std::memory_order_relaxed);
    };

    const char* env_pin = std::getenv("WALLE_ADMIN_PIN");
    const std::string admin_pin = (env_pin && env_pin[0] != '\0') ? std::string(env_pin) : std::string("walle2026");

    WebDebugServer web_debug(8080, std::move(web_cbs), admin_pin);
    web_debug_ptr = &web_debug;
    web_debug.start();
    std::cout << "[WEB] Admin PIN pro Wi-Fi / Bluetooth / Terminál je aktivní"
              << ((env_pin && env_pin[0] != '\0') ? " (z env WALLE_ADMIN_PIN).\n"
                                                  : " (výchozí: walle2026, změna přes WALLE_ADMIN_PIN).\n");
    web_debug.pushLog("INFO", dry_run ? "Start WALL-E v režimu DRY-RUN (simulace)"
                                      : "Start WALL-E v režimu LIVE (PCB v2.0)");
    if (!pca_ok) {
        web_debug.pushLog("ERR", "PCA9685 0x40 nenalezen — E-STOP zamknut (OE=HIGH)!");
    }
    if (!battery_sensor.isReady()) {
        web_debug.pushLog("WARN", "INA219 0x41 nenalezen — telemetrie baterie vypnuta");
    }

    SystemMetricsReader sys_reader;
    SystemMetrics sys_metrics = sys_reader.sample();

    DualSenseFeedback ds_feedback;
    input_thread_heartbeat_ms.store(steady_now_ms(), std::memory_order_relaxed);
    std::thread input(input_thread);
    notify_systemd("READY=1");

    const auto app_start = std::chrono::steady_clock::now();

    bool cruise_active = false;
    float cruise_speed = 0.0f;
    bool cruise_wait_r2_release = false;
    bool cruise_wait_l2_release = false;

    float dpad_speed = 0.0f;
    float left_motor_ramp = 0.0f;
    float right_motor_ramp = 0.0f;
    float wheel_speed = 0.0f;
    auto last_wheel_time = std::chrono::steady_clock::now();
    float ss_smooth_l = 0.0f;
    float ss_smooth_r = 0.0f;

    bool battery_ok = false;
    float battery_voltage = 0.0f;
    int battery_percent = 0;
    bool was_watchdog_tripped = false;

    long long prev_enc_l = 0;
    long long prev_enc_r = 0;
    float left_rpm = 0.0f;
    float right_rpm = 0.0f;
    float sim_rpm_l = 0.0f;
    float sim_rpm_r = 0.0f;
    float sim_tick_acc_l = 0.0f;
    float sim_tick_acc_r = 0.0f;
    DualTrackPidController track_pid;
    bool was_pid_fault = false;
    float loop_hz = 50.0f;
    int loop_iter_count = 0;

    int last_estop_seq = 0;
    int last_cruise_seq = 0;
    InputMode last_mode = InputMode::None;

    auto prev_tick = std::chrono::steady_clock::now();
    auto last_status_log = prev_tick;
    auto last_sd_watchdog = prev_tick;
    auto last_enc_sample = prev_tick;
    auto last_hz_sample = prev_tick;
    auto last_sys_sample = prev_tick;
    auto last_batt_poll = prev_tick - std::chrono::seconds(1);
    auto last_batt_warn = prev_tick - std::chrono::seconds(10);

    auto zero_motion = [&]() {
        dpad_speed = 0.0f;
        left_motor_ramp = 0.0f;
        right_motor_ramp = 0.0f;
        wheel_speed = 0.0f;
        ss_smooth_l = 0.0f;
        ss_smooth_r = 0.0f;
        cruise_active = false;
        cruise_speed = 0.0f;
        cruise_wait_r2_release = false;
        cruise_wait_l2_release = false;
    };

    while (g_running.load()) {
        const auto now = std::chrono::steady_clock::now();
        const float dt = std::clamp(
            std::chrono::duration<float>(now - prev_tick).count(), 0.0f, 0.1f);
        prev_tick = now;

        ++loop_iter_count;
        const float hz_dt = std::chrono::duration<float>(now - last_hz_sample).count();
        if (hz_dt >= 0.5f) {
            loop_hz = static_cast<float>(loop_iter_count) / hz_dt;
            loop_iter_count = 0;
            last_hz_sample = now;
        }

        const InputMode mode = input_mode.load();
        if (mode != last_mode) {
            zero_motion();
            last_mode = mode;
            if (mode == InputMode::Mouse) web_debug.pushLog("INFO", "Ovladač připojen: Logitech Superstrike");
            else if (mode == InputMode::DualSense) web_debug.pushLog("INFO", "Ovladač připojen: Sony DualSense");
            else web_debug.pushLog("WARN", "Fyzický ovladač odpojen — motory zastaveny");
        }

        // Process E-STOP toggles
        const int cur_estop_seq = estop_toggle_seq.load();
        if (cur_estop_seq != last_estop_seq) {
            const int toggles = cur_estop_seq - last_estop_seq;
            last_estop_seq = cur_estop_seq;
            for (int i = 0; i < toggles; ++i) {
                controls_enabled = !controls_enabled;
            }
            if (!controls_enabled || !pca.isReady()) {
                controls_enabled = false;
                zero_motion();
                left_motor.stop();
                right_motor.stop();
                pca.setOutputEnabled(false);  // HW OE = HIGH (okamžitý E-STOP)
                ds_feedback.pulse(190, 150, 140);
                std::cout << "--- E-STOP AKTIVOVÁN (HW OE = HIGH) ---\n";
                web_debug.pushLog("WARN", "E-STOP AKTIVOVÁN (HW OE = HIGH)");
            } else {
                pca.setOutputEnabled(true);   // HW OE = LOW (povoleno)
                std::cout << "--- OVLÁDÁNÍ AKTIVNÍ (HW OE = LOW) ---\n";
                web_debug.pushLog("INFO", "E-STOP uvolněn — ovládání aktivní (HW OE = LOW)");
            }
        }

        // Process DualSense R1 cruise toggles
        const int cur_cruise_seq = cruise_toggle_seq.load();
        if (cur_cruise_seq != last_cruise_seq) {
            const int toggles = cur_cruise_seq - last_cruise_seq;
            last_cruise_seq = cur_cruise_seq;
            if (mode == InputMode::DualSense && controls_enabled && !web_control_enabled.load()) {
                for (int i = 0; i < toggles; ++i) {
                    if (cruise_active) {
                        cruise_active = false;
                        cruise_speed = 0.0f;
                        cruise_wait_r2_release = false;
                        cruise_wait_l2_release = false;
                        ds_feedback.pulse(75, 115, 90);
                        std::cout << "[TEMPOMAT] VYPNUT (R1)\n";
                        web_debug.pushLog("INFO", "Tempomat vypnut (R1)");
                    } else {
                        const float r2 = ds_right_trigger.load();
                        const float l2 = ds_left_trigger.load();
                        cruise_speed = std::clamp((r2 - l2) * PWM_MAX, -255.0f, 255.0f);
                        cruise_active = true;
                        cruise_wait_r2_release = (r2 > CRUISE_TRIGGER_RELEASE_THRESHOLD);
                        cruise_wait_l2_release = (l2 > CRUISE_TRIGGER_RELEASE_THRESHOLD);
                        dpad_speed = 0.0f;
                        ds_feedback.pulse(75, 115, 90);
                        std::cout << "[TEMPOMAT] ZAPNUT: " << static_cast<int>(cruise_speed) << " PWM\n";
                        web_debug.pushLog("INFO", "Tempomat zapnut: " +
                            std::to_string(static_cast<int>(cruise_speed)) + " PWM");
                    }
                }
            }
        }

        int final_left = 0;
        int final_right = 0;

        const float lx = ds_left_stick_x.load();
        const float ly = ds_left_stick_y.load();
        const float ry = ds_right_stick_y.load();
        const float l2 = ds_left_trigger.load();
        const float r2 = ds_right_trigger.load();
        const bool d_up = ds_dpad_up.load();
        const bool d_dn = ds_dpad_down.load();
        const bool d_lt = ds_dpad_left.load();
        const bool d_rt = ds_dpad_right.load();

        const std::int64_t now_ms = steady_now_ms();
        const bool web_mode = web_control_enabled.load();
        const bool web_fresh = (now_ms - web_cmd_last_ms.load(std::memory_order_relaxed)) <= WEB_CMD_TIMEOUT_MS;
        const float w_l = web_cmd_l.load();
        const float w_r = web_cmd_r.load();
        const bool jog_active = web_fresh && web_cmd_is_jog.load() &&
                                (std::abs(w_l) > 0.01f || std::abs(w_r) > 0.01f);

        const bool input_stalled =
            (now_ms - input_thread_heartbeat_ms.load(std::memory_order_relaxed)) > INPUT_THREAD_TIMEOUT_MS;
        const bool bt_stalled =
            (!web_mode && !jog_active) &&
            (mode == InputMode::DualSense) &&
            ds_bt_stream_active.load(std::memory_order_relaxed) &&
            ((now_ms - ds_bt_last_rx_ms.load(std::memory_order_relaxed)) > DUALSENSE_BT_TIMEOUT_MS);
        const bool watchdog_tripped = input_stalled || bt_stalled;
        const std::string watchdog_reason = input_stalled ? "INPUT_STALL"
                                          : (bt_stalled ? "BT_TIMEOUT" : "");

        if (watchdog_tripped && !was_watchdog_tripped) {
            if (input_stalled) {
                std::cerr << "[WATCHDOG] Vstupní vlákno neodpovídá (>" << INPUT_THREAD_TIMEOUT_MS
                          << " ms) — zastavuji motory!\n";
                web_debug.pushLog("ERR", "WATCHDOG: vstupní vlákno neodpovídá (>500 ms)");
            } else {
                std::cerr << "[WATCHDOG] Výpadek DualSense BT streamu (>" << DUALSENSE_BT_TIMEOUT_MS
                          << " ms) — zastavuji motory!\n";
                web_debug.pushLog("ERR", "WATCHDOG: výpadek DualSense BT streamu (>300 ms)");
            }
        } else if (!watchdog_tripped && was_watchdog_tripped) {
            std::cout << "[WATCHDOG] Vstup obnoven.\n";
            web_debug.pushLog("INFO", "WATCHDOG: vstup obnoven");
        }
        was_watchdog_tripped = watchdog_tripped;

        const float active_accel = live_motor_accel.load();

        if (!controls_enabled || watchdog_tripped) {
            zero_motion();
            final_left = 0;
            final_right = 0;
        } else if (jog_active) {
            // Bezpečný stolní Jog test (omezeno na max 40 % PWM + 250 ms dead-man pojistka)
            cruise_active = false;
            const float target_l = std::clamp(w_l, -WEB_JOG_MAX_FRAC, WEB_JOG_MAX_FRAC) * PWM_MAX;
            const float target_r = std::clamp(w_r, -WEB_JOG_MAX_FRAC, WEB_JOG_MAX_FRAC) * PWM_MAX;
            const float max_motor = active_accel * dt;
            left_motor_ramp += std::clamp(target_l - left_motor_ramp, -max_motor, max_motor);
            right_motor_ramp += std::clamp(target_r - right_motor_ramp, -max_motor, max_motor);
            final_left = static_cast<int>(left_motor_ramp);
            final_right = static_cast<int>(right_motor_ramp);
        } else if (web_mode) {
            // Záložní ovládání z prohlížeče (WASD / Touch Joystick) s 250 ms dead-man pojistkou
            cruise_active = false;
            const float target_l = web_fresh ? (std::clamp(w_l, -1.0f, 1.0f) * PWM_MAX) : 0.0f;
            const float target_r = web_fresh ? (std::clamp(w_r, -1.0f, 1.0f) * PWM_MAX) : 0.0f;
            const float max_motor = active_accel * dt;
            left_motor_ramp += std::clamp(target_l - left_motor_ramp, -max_motor, max_motor);
            right_motor_ramp += std::clamp(target_r - right_motor_ramp, -max_motor, max_motor);
            final_left = static_cast<int>(left_motor_ramp);
            final_right = static_cast<int>(right_motor_ramp);
        } else if (mode == InputMode::Mouse) {
            const int wdelta = ss_pending_wheel_delta.exchange(0);
            if (wdelta != 0) {
                wheel_speed = std::clamp(wheel_speed + WHEEL_STEP * wdelta, -255.0f, 255.0f);
                last_wheel_time = now;
            }
            const float since_wheel = std::chrono::duration<float>(now - last_wheel_time).count();
            if (wheel_speed != 0.0f && since_wheel > WHEEL_DECAY_DELAY_S) {
                const float decay = WHEEL_DECAY_RATE_PWM_S * dt;
                wheel_speed = (wheel_speed > 0.0f) ? std::max(0.0f, wheel_speed - decay)
                                                   : std::min(0.0f, wheel_speed + decay);
            }

            const float raw_l = shape_superstrike_pressure(ss_left_raw.load());
            const float raw_r = shape_superstrike_pressure(ss_right_raw.load());
            const float alpha_l = (raw_l == 0.0f) ? SUPERSTRIKE_RELEASE_SMOOTHING : SUPERSTRIKE_SMOOTHING;
            const float alpha_r = (raw_r == 0.0f) ? SUPERSTRIKE_RELEASE_SMOOTHING : SUPERSTRIKE_SMOOTHING;
            ss_smooth_l += (raw_l - ss_smooth_l) * alpha_l;
            ss_smooth_r += (raw_r - ss_smooth_r) * alpha_r;
            if (raw_l == 0.0f && ss_smooth_l < 0.004f) ss_smooth_l = 0.0f;
            if (raw_r == 0.0f && ss_smooth_r < 0.004f) ss_smooth_r = 0.0f;

            if (std::abs(wheel_speed) > WHEEL_ACTIVE_THRESHOLD) {
                final_left = static_cast<int>(wheel_speed);
                final_right = static_cast<int>(wheel_speed);
            } else {
                const int dir = ss_direction_mode.load();
                final_left = static_cast<int>(ss_smooth_l * PWM_MAX) * dir;
                final_right = static_cast<int>(ss_smooth_r * PWM_MAX) * dir;
            }
        } else if (mode == InputMode::DualSense) {
            const int dpad_dir = static_cast<int>(d_up) - static_cast<int>(d_dn);

            if (cruise_active) {
                if (cruise_wait_r2_release && r2 <= CRUISE_TRIGGER_RELEASE_THRESHOLD) {
                    cruise_wait_r2_release = false;
                }
                if (cruise_wait_l2_release && l2 <= CRUISE_TRIGGER_RELEASE_THRESHOLD) {
                    cruise_wait_l2_release = false;
                }
                const bool r2_override = !cruise_wait_r2_release && (r2 >= CRUISE_TRIGGER_CANCEL_THRESHOLD);
                const bool l2_override = !cruise_wait_l2_release && (l2 >= CRUISE_TRIGGER_CANCEL_THRESHOLD);
                if (r2_override || l2_override) {
                    cruise_active = false;
                    cruise_speed = 0.0f;
                    cruise_wait_r2_release = false;
                    cruise_wait_l2_release = false;
                    ds_feedback.pulse(75, 115, 90);
                    std::cout << "[TEMPOMAT] VYPNUT (manuální R2/L2)\n";
                }
            }

            int target_left = 0;
            int target_right = 0;

            if (cruise_active) {
                dpad_speed = 0.0f;
                if (dpad_dir != 0) {
                    cruise_speed = std::clamp(
                        cruise_speed + dpad_dir * CRUISE_ADJUST_RATE * dt, -255.0f, 255.0f);
                }
                const float brake = std::clamp(-ly, 0.0f, 1.0f);
                const float effective_cruise = cruise_speed * (1.0f - brake);
                auto [tl, tr] = apply_proportional_steering(effective_cruise, lx);
                target_left = tl;
                target_right = tr;
            } else {
                const float target_dpad = dpad_dir * static_cast<float>(PWM_MAX);
                const float max_dpad = DPAD_ACCELERATION * dt;
                if (dpad_speed < target_dpad) dpad_speed = std::min(target_dpad, dpad_speed + max_dpad);
                else if (dpad_speed > target_dpad) dpad_speed = std::max(target_dpad, dpad_speed - max_dpad);

                const float throttle_trig = r2 - l2;
                const float turn = static_cast<float>(static_cast<int>(d_rt) - static_cast<int>(d_lt));
                if (dpad_dir != 0 || std::abs(dpad_speed) > 0.0f) {
                    const float base = dpad_speed + throttle_trig * PWM_MAX;
                    auto [sl, sr] = apply_proportional_steering(base, lx);
                    target_left = static_cast<int>(std::clamp(sl + turn * PWM_MAX, -255.0f, 255.0f));
                    target_right = static_cast<int>(std::clamp(sr - turn * PWM_MAX, -255.0f, 255.0f));
                } else {
                    auto [tl, tr] = apply_proportional_steering(throttle_trig * PWM_MAX, lx);
                    target_left = static_cast<int>(std::clamp(tl + (ly + turn) * PWM_MAX, -255.0f, 255.0f));
                    target_right = static_cast<int>(std::clamp(tr + (ry - turn) * PWM_MAX, -255.0f, 255.0f));
                }
            }

            const float max_motor = active_accel * dt;
            left_motor_ramp += std::clamp(target_left - left_motor_ramp, -max_motor, max_motor);
            right_motor_ramp += std::clamp(target_right - right_motor_ramp, -max_motor, max_motor);
            final_left = static_cast<int>(left_motor_ramp);
            final_right = static_cast<int>(right_motor_ramp);
        }

        // Live omezovač výkonu (Speed Limit 20..100 %)
        const float limit_scale = static_cast<float>(live_speed_limit_pct.load()) / 100.0f;
        const int cmd_left = static_cast<int>(std::lround(final_left * limit_scale));
        const int cmd_right = static_cast<int>(std::lround(final_right * limit_scale));

        // 50 Hz měření rychlosti z enkodérů před krokem PID (vysoké rozlišení při 3200 ticích/ot.)
        const float enc_dt = std::chrono::duration<float>(now - last_enc_sample).count();
        if (enc_dt >= 0.015f) {
            const long long cur_l = left_encoder.getCount();
            const long long cur_r = right_encoder.getCount();
            const float raw_rpm_l =
                (static_cast<float>(cur_l - prev_enc_l) / walle_pins::ENCODER_COUNTS_PER_OUT_REV) *
                (60.0f / enc_dt);
            const float raw_rpm_r =
                (static_cast<float>(cur_r - prev_enc_r) / walle_pins::ENCODER_COUNTS_PER_OUT_REV) *
                (60.0f / enc_dt);
            left_rpm += (raw_rpm_l - left_rpm) * 0.35f;
            right_rpm += (raw_rpm_r - right_rpm) * 0.35f;
            if (cur_l == prev_enc_l && std::abs(left_rpm) < 0.25f) left_rpm = 0.0f;
            if (cur_r == prev_enc_r && std::abs(right_rpm) < 0.25f) right_rpm = 0.0f;
            prev_enc_l = cur_l;
            prev_enc_r = cur_r;
            last_enc_sample = now;
        }

        if (pid_reset_requested.exchange(false) || !controls_enabled || watchdog_tripped) {
            track_pid.reset();
        }

        PidParams pid_params;
        pid_params.kp = live_pid_kp.load();
        pid_params.ki = live_pid_ki.load();
        pid_params.kd = live_pid_kd.load();
        pid_params.ksync = live_pid_ksync.load();
        pid_params.max_rpm = live_pid_max_rpm.load();

        // Stolní Jog test obchází PID, aby šlo přímo ověřit surové PWM motoru i bez enkodéru
        const bool pid_user_enabled = live_pid_enabled.load();
        const bool pid_active_now = controls_enabled && !watchdog_tripped && !jog_active && pid_user_enabled;
        const DualTrackPidOutput pid_out = track_pid.compute(
            cmd_left, cmd_right, left_rpm, right_rpm, dt, pid_params, pid_active_now);

        if (pid_out.encoder_fault && !was_pid_fault) {
            std::cerr << "[PID] VAROVÁNÍ: Enkodér (" << pid_out.fault_side
                      << ") nereaguje — bezpečný Open-Loop fallback!\n";
            web_debug.pushLog("WARN", "PID: enkodér (" + pid_out.fault_side +
                                      ") nereaguje — Open-Loop fallback!");
        } else if (!pid_out.encoder_fault && was_pid_fault) {
            web_debug.pushLog("INFO", "PID: signál enkodéru obnoven");
        }
        was_pid_fault = pid_out.encoder_fault;

        left_motor.setSpeed(pid_out.left_pwm);
        right_motor.setSpeed(pid_out.right_pwm);

        // V --dry-run realistický asymetrický model pásů (L: 102 RPM / 10 PWM tření, R: 86 RPM / 18 PWM tření),
        // aby bylo v grafu okamžitě vidět, jak PID srovná oba pásy na totožné otáčky.
        if (dry_run) {
            auto step_sim_track = [&](int pwm, float max_rpm_hw, float friction_pwm, float tau_s,
                                      float& sim_rpm, float& tick_acc, Encoder& enc) {
                const float apwm = static_cast<float>(std::abs(pwm));
                float steady = 0.0f;
                if (apwm > friction_pwm) {
                    const float sign = (pwm >= 0) ? 1.0f : -1.0f;
                    steady = sign * ((apwm - friction_pwm) / (static_cast<float>(PWM_MAX) - friction_pwm)) * max_rpm_hw;
                }
                const float alpha = std::clamp(dt / tau_s, 0.0f, 1.0f);
                sim_rpm += (steady - sim_rpm) * alpha;
                if (std::abs(steady) < 0.01f && std::abs(sim_rpm) < 0.1f) sim_rpm = 0.0f;

                tick_acc += (sim_rpm / 60.0f) * walle_pins::ENCODER_COUNTS_PER_OUT_REV * dt;
                const auto whole = static_cast<long long>(std::trunc(tick_acc));
                if (whole != 0) {
                    tick_acc -= static_cast<float>(whole);
                    enc.addSimulatedTicks(whole);
                }
            };
            step_sim_track(left_motor.getSpeed(), 102.0f, 10.0f, 0.14f, sim_rpm_l, sim_tick_acc_l, left_encoder);
            step_sim_track(right_motor.getSpeed(), 86.0f, 18.0f, 0.16f, sim_rpm_r, sim_tick_acc_r, right_encoder);
        }

        // Update DualSense LEDs, adaptive triggers & rumble
        if (mode == InputMode::DualSense) {
            const int eff_l = left_motor.getSpeed();
            const int eff_r = right_motor.getSpeed();
            const int l_abs = std::abs(eff_l);
            const int r_abs = std::abs(eff_r);
            const float avg_frac = std::clamp((l_abs + r_abs) / (2.0f * PWM_MAX), 0.0f, 1.0f);

            std::array<std::uint8_t, 3> rgb{0, 18, 0};
            std::uint8_t player_mask = 0;
            TriggerFx r2_fx = TRIGGER_FX_MANUAL_R2;
            TriggerFx l2_fx = TRIGGER_FX_MANUAL_L2;
            std::uint8_t rl = 0;
            std::uint8_t rr = 0;

            if (!controls_enabled) {
                rgb = {0, 15, 89};  // #000F59
                player_mask = 0;
                r2_fx = TRIGGER_FX_ESTOP_LOCK;
                l2_fx = TRIGGER_FX_ESTOP_LOCK;

                const bool dpad_any = d_up || d_dn || d_lt || d_rt;
                const float attempt = std::max({r2, l2, std::abs(ly), std::abs(ry), dpad_any ? 1.0f : 0.0f});
                if (attempt >= 0.08f) {
                    rl = static_cast<std::uint8_t>(std::clamp(160.0f + 95.0f * attempt, 160.0f, 255.0f));
                    rr = static_cast<std::uint8_t>(std::clamp(130.0f + 90.0f * attempt, 130.0f, 220.0f));
                }
            } else {
                if (l_abs >= 140) player_mask |= (1u << 0);
                if (l_abs >= MOTOR_DEADBAND) player_mask |= (1u << 1);
                if (cruise_active) player_mask |= (1u << 2);
                if (r_abs >= MOTOR_DEADBAND) player_mask |= (1u << 3);
                if (r_abs >= 140) player_mask |= (1u << 4);

                if (cruise_active) {
                    r2_fx = TRIGGER_FX_CRUISE_DETENT;
                    l2_fx = TRIGGER_FX_CRUISE_DETENT;
                    const float brake = std::clamp(-ly, 0.0f, 1.0f);
                    const float r_f = 160.0f + (255.0f - 160.0f) * brake;
                    const float g_f = 110.0f * brake;
                    const float b_f = 255.0f * (1.0f - brake);
                    const float scale = (brake > 0.0f) ? 1.0f : (0.45f + 0.55f * avg_frac);
                    rgb = {
                        static_cast<std::uint8_t>(std::clamp(r_f * scale, 0.0f, 255.0f)),
                        static_cast<std::uint8_t>(std::clamp(g_f * scale, 0.0f, 255.0f)),
                        static_cast<std::uint8_t>(std::clamp(b_f * scale, 0.0f, 255.0f)),
                    };
                    if (std::abs(cruise_speed) >= MOTOR_DEADBAND && brake > 0.0f) {
                        rl = static_cast<std::uint8_t>(55.0f * brake);
                        rr = static_cast<std::uint8_t>(80.0f * brake);
                    }
                } else if (l_abs > 0 || r_abs > 0) {
                    const auto intensity = static_cast<std::uint8_t>(
                        std::clamp(35.0f + 220.0f * avg_frac, 35.0f, 255.0f));
                    if (eff_l + eff_r < 0) rgb = {intensity, 0, 0};
                    else rgb = {0, intensity, 0};
                }
            }

            ds_feedback.apply(r2_fx, l2_fx, rl, rr, rgb, player_mask);
        }

        if (enc_reset_requested.exchange(false)) {
            left_encoder.clearCount();
            right_encoder.clearCount();
            prev_enc_l = 0;
            prev_enc_r = 0;
            left_rpm = 0.0f;
            right_rpm = 0.0f;
            sim_tick_acc_l = 0.0f;
            sim_tick_acc_r = 0.0f;
            track_pid.reset();
            web_debug.pushLog("INFO", "Enkodéry a odometrie vynulovány");
        }

        // Periodické čtení systémových metrik Jetsonu / Linuxu (1 Hz)
        if (now - last_sys_sample >= std::chrono::seconds(1)) {
            last_sys_sample = now;
            sys_metrics = sys_reader.sample();
        }

        // Periodické čtení napětí 3S LiPo z INA219 (4 Hz, I2C 0x41)
        if (battery_sensor.isReady() && (now - last_batt_poll >= std::chrono::milliseconds(250))) {
            last_batt_poll = now;
            float v_now = 0.0f;
            if (battery_sensor.readBusVoltage(v_now)) {
                if (dry_run) {
                    const float load_frac =
                        (std::abs(left_motor.getSpeed()) + std::abs(right_motor.getSpeed())) /
                        (2.0f * PWM_MAX);
                    v_now = 11.85f - 0.55f * load_frac;  // Simulace poklesu napětí (voltage sag)
                }
                battery_ok = true;
                battery_voltage = v_now;
                battery_percent = Ina219::estimateLipo3sPercent(v_now);
                if (!dry_run && v_now > 1.0f && (now - last_batt_warn >= std::chrono::seconds(5))) {
                    if (v_now <= walle_pins::LIPO_3S_CRIT_V) {
                        last_batt_warn = now;
                        std::cerr << "[BATERIE KRITICKÁ] " << std::fixed << std::setprecision(2)
                                  << v_now << " V (" << battery_percent
                                  << " %) — OKAMŽITĚ ODPOJ A NABIJ 3S LiPo!\n" << std::defaultfloat;
                        std::ostringstream oss;
                        oss << std::fixed << std::setprecision(2) << "BATERIE KRITICKÁ: " << v_now
                            << " V (" << battery_percent << " %) — okamžitě nabij!";
                        web_debug.pushLog("ERR", oss.str());
                    } else if (v_now <= walle_pins::LIPO_3S_WARN_V) {
                        last_batt_warn = now;
                        std::cerr << "[BATERIE NÍZKÁ] " << std::fixed << std::setprecision(2)
                                  << v_now << " V (" << battery_percent << " %)\n" << std::defaultfloat;
                        std::ostringstream oss;
                        oss << std::fixed << std::setprecision(2) << "Baterie nízká: " << v_now
                            << " V (" << battery_percent << " %)";
                        web_debug.pushLog("WARN", oss.str());
                    }
                }
            } else {
                battery_ok = false;
            }
        }

        const float wheel_circ_m = PI_F * walle_pins::TRACK_WHEEL_DIAMETER_M;
        const long long enc_l_now = left_encoder.getCount();
        const long long enc_r_now = right_encoder.getCount();

        TelemetrySnapshot telem;
        telem.mode = jog_active ? "JOG"
                   : (web_mode ? "WEB"
                   : (mode == InputMode::Mouse ? "SUPERSTRIKE"
                   : (mode == InputMode::DualSense ? "DUALSENSE" : "NONE")));
        telem.dry_run = dry_run;
        telem.controls_enabled = controls_enabled;
        telem.watchdog_tripped = watchdog_tripped;
        telem.watchdog_reason = watchdog_reason;
        telem.cruise_active = cruise_active;
        telem.cruise_speed = cruise_speed;
        telem.left_pwm = left_motor.getSpeed();
        telem.right_pwm = right_motor.getSpeed();
        telem.enc_left = enc_l_now;
        telem.enc_right = enc_r_now;
        telem.left_rpm = left_rpm;
        telem.right_rpm = right_rpm;
        telem.left_speed_cms = (left_rpm / 60.0f) * wheel_circ_m * 100.0f;
        telem.right_speed_cms = (right_rpm / 60.0f) * wheel_circ_m * 100.0f;
        telem.dist_left_m = (static_cast<float>(enc_l_now) / walle_pins::ENCODER_COUNTS_PER_OUT_REV) * wheel_circ_m;
        telem.dist_right_m = (static_cast<float>(enc_r_now) / walle_pins::ENCODER_COUNTS_PER_OUT_REV) * wheel_circ_m;
        telem.battery_ok = battery_ok;
        telem.battery_voltage = battery_voltage;
        telem.battery_percent = battery_percent;
        telem.hw_pca_ok = pca.isReady();
        telem.hw_oe_ok = pca.isOeGpioOk();
        telem.hw_ina_ok = battery_sensor.isReady();
        telem.hw_enc_l_ok = left_encoder.isReady();
        telem.hw_enc_r_ok = right_encoder.isReady();
        telem.loop_hz = loop_hz;
        telem.uptime_s = std::chrono::duration<double>(now - app_start).count();
        telem.cpu_temp_ok = sys_metrics.cpu_temp_ok;
        telem.cpu_temp_c = sys_metrics.cpu_temp_c;
        telem.gpu_temp_ok = sys_metrics.gpu_temp_ok;
        telem.gpu_temp_c = sys_metrics.gpu_temp_c;
        telem.cpu_load_pct = sys_metrics.cpu_load_pct;
        telem.ram_used_mb = sys_metrics.ram_used_mb;
        telem.ram_total_mb = sys_metrics.ram_total_mb;
        telem.ram_pct = sys_metrics.ram_pct;
        telem.wifi_ok = sys_metrics.wifi_ok;
        telem.wifi_dbm = sys_metrics.wifi_dbm;
        telem.speed_limit_pct = live_speed_limit_pct.load();
        telem.motor_accel = active_accel;
        telem.motor_deadband = live_motor_deadband.load();
        telem.pid_enabled = pid_user_enabled;
        telem.pid_enc_fault = pid_out.encoder_fault;
        telem.pid_fault_side = pid_out.fault_side;
        telem.target_rpm_l = pid_out.target_rpm_l;
        telem.target_rpm_r = pid_out.target_rpm_r;
        telem.pid_kp = pid_params.kp;
        telem.pid_ki = pid_params.ki;
        telem.pid_kd = pid_params.kd;
        telem.pid_ksync = pid_params.ksync;
        telem.pid_max_rpm = pid_params.max_rpm;
        telem.web_control_enabled = web_mode;
        telem.jog_active = jog_active;
        telem.lx = lx;
        telem.ly = ly;
        telem.rx = ds_right_stick_x.load();
        telem.ry = ry;
        telem.l2 = l2;
        telem.r2 = r2;
        telem.dpad_up = d_up;
        telem.dpad_down = d_dn;
        telem.dpad_left = d_lt;
        telem.dpad_right = d_rt;
        telem.r1 = ds_r1_pressed.load();
        telem.ss_left_raw = ss_left_raw.load();
        telem.ss_right_raw = ss_right_raw.load();
        telem.ss_dir = ss_direction_mode.load();
        web_debug.updateTelemetry(telem);

        if (dry_run && (now - last_status_log >= std::chrono::milliseconds(500))) {
            last_status_log = now;
            std::cout << "[DRY-RUN] L=" << left_motor.getSpeed()
                      << " R=" << right_motor.getSpeed()
                      << " | E-STOP=" << (controls_enabled ? "OFF" : "ON")
                      << " | CRUISE=" << (cruise_active ? std::to_string(static_cast<int>(cruise_speed)) : "OFF")
                      << " | ENC L=" << left_encoder.getCount()
                      << " R=" << right_encoder.getCount();
            if (battery_ok) {
                std::cout << " | BAT=" << std::fixed << std::setprecision(2)
                          << battery_voltage << "V (" << battery_percent << "%)" << std::defaultfloat;
            }
            std::cout << "\n";
        }

        if (now - last_sd_watchdog >= std::chrono::milliseconds(500)) {
            last_sd_watchdog = now;
            notify_systemd("WATCHDOG=1");
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    notify_systemd("STOPPING=1");
    std::cout << "\n[SHUTDOWN] Zastavuji motory a uvolňuji ovladač...\n";
    web_debug.stop();
    left_motor.shutdown();
    right_motor.shutdown();
    pca.shutdown();
    battery_sensor.shutdown();
    left_encoder.shutdown();
    right_encoder.shutdown();
    ds_feedback.resetOff();
    if (input.joinable()) input.join();
    return 0;
}
