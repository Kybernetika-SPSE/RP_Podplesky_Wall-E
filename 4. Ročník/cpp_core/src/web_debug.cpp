#include "web_debug.h"
#include "sys_control.h"
#include "web_dashboard_html.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

constexpr std::size_t MAX_LOG_ENTRIES = 35;
constexpr std::size_t MAX_HTTP_BODY_BYTES = 8192;
constexpr int MAX_CONCURRENT_WORKERS = 8;

void sendAll(int fd, const std::string& data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (n <= 0) break;
        sent += static_cast<std::size_t>(n);
    }
}

std::string jsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c >= 0x20) out.push_back(static_cast<char>(c));
                break;
        }
    }
    return out;
}

int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

std::string urlDecode(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '+') {
            out.push_back(' ');
        } else if (in[i] == '%' && i + 2 < in.size()) {
            const int hi = hexVal(in[i + 1]);
            const int lo = hexVal(in[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
            } else {
                out.push_back(in[i]);
            }
        } else {
            out.push_back(in[i]);
        }
    }
    return out;
}

std::string toLower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(const std::string& s) {
    std::size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    std::size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::map<std::string, std::string> parseFormParams(const std::string& qs) {
    std::map<std::string, std::string> params;
    std::size_t pos = 0;
    while (pos < qs.size()) {
        std::size_t amp = qs.find('&', pos);
        if (amp == std::string::npos) amp = qs.size();
        const std::string pair = qs.substr(pos, amp - pos);
        const std::size_t eq = pair.find('=');
        if (eq != std::string::npos) {
            params[urlDecode(pair.substr(0, eq))] = urlDecode(pair.substr(eq + 1));
        }
        pos = amp + 1;
    }
    return params;
}

bool parseFloatParam(const std::map<std::string, std::string>& m, const std::string& key, float& out) {
    const auto it = m.find(key);
    if (it == m.end() || it->second.empty()) return false;
    char* end = nullptr;
    const float v = std::strtof(it->second.c_str(), &end);
    if (end == it->second.c_str()) return false;
    out = v;
    return true;
}

bool parseIntParam(const std::map<std::string, std::string>& m, const std::string& key, int& out) {
    const auto it = m.find(key);
    if (it == m.end() || it->second.empty()) return false;
    char* end = nullptr;
    const long v = std::strtol(it->second.c_str(), &end, 10);
    if (end == it->second.c_str()) return false;
    out = static_cast<int>(v);
    return true;
}

std::string getStrParam(const std::map<std::string, std::string>& m, const std::string& key) {
    const auto it = m.find(key);
    return (it == m.end()) ? std::string{} : it->second;
}

std::string serializeWifiStatus(const WifiStatus& st) {
    std::ostringstream os;
    os << "{"
       << "\"nmcli_ok\":" << (st.nmcli_ok ? "true" : "false") << ","
       << "\"iface\":\"" << jsonEscape(st.iface) << "\","
       << "\"state\":\"" << jsonEscape(st.state) << "\","
       << "\"active_ssid\":\"" << jsonEscape(st.active_ssid) << "\","
       << "\"ip_addr\":\"" << jsonEscape(st.ip_addr) << "\","
       << "\"ap_active\":" << (st.ap_active ? "true" : "false") << ","
       << "\"error\":\"" << jsonEscape(st.error) << "\","
       << "\"profiles\":[";
    for (std::size_t i = 0; i < st.profiles.size(); ++i) {
        if (i > 0) os << ",";
        const auto& p = st.profiles[i];
        os << "{\"name\":\"" << jsonEscape(p.name) << "\","
           << "\"device\":\"" << jsonEscape(p.device) << "\","
           << "\"active\":" << (p.active ? "true" : "false") << "}";
    }
    os << "]}";
    return os.str();
}

std::string serializeBtStatus(const BtStatus& st) {
    std::ostringstream os;
    os << "{"
       << "\"bt_ok\":" << (st.bt_ok ? "true" : "false") << ","
       << "\"powered\":" << (st.powered ? "true" : "false") << ","
       << "\"discovering\":" << (st.discovering ? "true" : "false") << ","
       << "\"error\":\"" << jsonEscape(st.error) << "\","
       << "\"devices\":[";
    for (std::size_t i = 0; i < st.devices.size(); ++i) {
        if (i > 0) os << ",";
        const auto& d = st.devices[i];
        os << "{\"mac\":\"" << jsonEscape(d.mac) << "\","
           << "\"name\":\"" << jsonEscape(d.name) << "\","
           << "\"paired\":" << (d.paired ? "true" : "false") << ","
           << "\"trusted\":" << (d.trusted ? "true" : "false") << ","
           << "\"connected\":" << (d.connected ? "true" : "false") << "}";
    }
    os << "]}";
    return os.str();
}

std::string serializeCmdResult(const CommandResult& r) {
    std::ostringstream os;
    os << "{"
       << "\"ok\":" << ((r.launched && r.exit_code == 0 && !r.timed_out) ? "true" : "false") << ","
       << "\"exit_code\":" << r.exit_code << ","
       << "\"timed_out\":" << (r.timed_out ? "true" : "false") << ","
       << "\"output\":\"" << jsonEscape(r.output) << "\""
       << "}";
    return os.str();
}

}  // namespace

WebDebugServer::WebDebugServer(int listen_port, WebDebugCallbacks cbs, std::string pin)
    : port(listen_port),
      admin_pin(std::move(pin)),
      start_time(std::chrono::steady_clock::now()),
      callbacks(std::move(cbs)) {}

WebDebugServer::~WebDebugServer() {
    stop();
}

bool WebDebugServer::start() {
    stop();

    listen_fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) return false;

    int opt = 1;
    ::setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(static_cast<std::uint16_t>(port));

    if (::bind(listen_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0 ||
        ::listen(listen_fd, 16) < 0) {
        std::cerr << "[WEB] Nelze spustit debug server na portu " << port << ".\n";
        ::close(listen_fd);
        listen_fd = -1;
        return false;
    }

    running.store(true);
    server_thread = std::thread(&WebDebugServer::serverLoop, this);
    std::cout << "[WEB] Mission Control dashboard běží na portu " << port << " (0.0.0.0:" << port << ").\n";
    return true;
}

void WebDebugServer::stop() {
    running.store(false);
    if (server_thread.joinable()) {
        server_thread.join();
    }
    if (listen_fd >= 0) {
        ::close(listen_fd);
        listen_fd = -1;
    }
    // Počkej krátce na doběhnutí rozpracovaných worker vláken (max 2 s)
    for (int i = 0; i < 40 && active_workers.load() > 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

void WebDebugServer::updateTelemetry(const TelemetrySnapshot& next) {
    std::lock_guard<std::mutex> lock(state_mutex);
    snapshot = next;
}

void WebDebugServer::pushLog(const std::string& level, const std::string& message) {
    const double ts_s = std::chrono::duration<double>(
                            std::chrono::steady_clock::now() - start_time)
                            .count();
    std::lock_guard<std::mutex> lock(state_mutex);
    logs.push_back(LogEntry{next_log_seq++, ts_s, level, message});
    while (logs.size() > MAX_LOG_ENTRIES) {
        logs.pop_front();
    }
}

std::string WebDebugServer::buildJson() const {
    TelemetrySnapshot s;
    std::deque<LogEntry> logs_copy;
    {
        std::lock_guard<std::mutex> lock(state_mutex);
        s = snapshot;
        logs_copy = logs;
    }

    std::ostringstream os;
    os << std::fixed << std::setprecision(2);
    os << "{"
       << "\"mode\":\"" << jsonEscape(s.mode) << "\","
       << "\"dry_run\":" << (s.dry_run ? "true" : "false") << ","
       << "\"controls_enabled\":" << (s.controls_enabled ? "true" : "false") << ","
       << "\"watchdog_tripped\":" << (s.watchdog_tripped ? "true" : "false") << ","
       << "\"watchdog_reason\":\"" << jsonEscape(s.watchdog_reason) << "\","
       << "\"cruise_active\":" << (s.cruise_active ? "true" : "false") << ","
       << "\"cruise_speed\":" << s.cruise_speed << ","
       << "\"left_pwm\":" << s.left_pwm << ","
       << "\"right_pwm\":" << s.right_pwm << ","
       << "\"enc_left\":" << s.enc_left << ","
       << "\"enc_right\":" << s.enc_right << ","
       << "\"left_rpm\":" << s.left_rpm << ","
       << "\"right_rpm\":" << s.right_rpm << ","
       << "\"left_speed_cms\":" << s.left_speed_cms << ","
       << "\"right_speed_cms\":" << s.right_speed_cms << ","
       << "\"dist_left_m\":" << s.dist_left_m << ","
       << "\"dist_right_m\":" << s.dist_right_m << ","
       << "\"battery_ok\":" << (s.battery_ok ? "true" : "false") << ","
       << "\"battery_voltage\":" << s.battery_voltage << ","
       << "\"battery_percent\":" << s.battery_percent << ","
       << "\"hw_pca_ok\":" << (s.hw_pca_ok ? "true" : "false") << ","
       << "\"hw_oe_ok\":" << (s.hw_oe_ok ? "true" : "false") << ","
       << "\"hw_ina_ok\":" << (s.hw_ina_ok ? "true" : "false") << ","
       << "\"hw_enc_l_ok\":" << (s.hw_enc_l_ok ? "true" : "false") << ","
       << "\"hw_enc_r_ok\":" << (s.hw_enc_r_ok ? "true" : "false") << ","
       << "\"loop_hz\":" << s.loop_hz << ","
       << "\"uptime_s\":" << s.uptime_s << ","
       << "\"cpu_temp_ok\":" << (s.cpu_temp_ok ? "true" : "false") << ","
       << "\"cpu_temp_c\":" << s.cpu_temp_c << ","
       << "\"gpu_temp_ok\":" << (s.gpu_temp_ok ? "true" : "false") << ","
       << "\"gpu_temp_c\":" << s.gpu_temp_c << ","
       << "\"cpu_load_pct\":" << s.cpu_load_pct << ","
       << "\"ram_used_mb\":" << s.ram_used_mb << ","
       << "\"ram_total_mb\":" << s.ram_total_mb << ","
       << "\"ram_pct\":" << s.ram_pct << ","
       << "\"wifi_ok\":" << (s.wifi_ok ? "true" : "false") << ","
       << "\"wifi_dbm\":" << s.wifi_dbm << ","
       << "\"speed_limit_pct\":" << s.speed_limit_pct << ","
       << "\"motor_accel\":" << s.motor_accel << ","
       << "\"motor_deadband\":" << s.motor_deadband << ","
       << "\"pid_enabled\":" << (s.pid_enabled ? "true" : "false") << ","
       << "\"pid_enc_fault\":" << (s.pid_enc_fault ? "true" : "false") << ","
       << "\"pid_fault_side\":\"" << jsonEscape(s.pid_fault_side) << "\","
       << "\"target_rpm_l\":" << s.target_rpm_l << ","
       << "\"target_rpm_r\":" << s.target_rpm_r << ","
       << "\"pid_kp\":" << s.pid_kp << ","
       << "\"pid_ki\":" << s.pid_ki << ","
       << "\"pid_kd\":" << s.pid_kd << ","
       << "\"pid_ksync\":" << s.pid_ksync << ","
       << "\"pid_max_rpm\":" << s.pid_max_rpm << ","
       << "\"web_control_enabled\":" << (s.web_control_enabled ? "true" : "false") << ","
       << "\"jog_active\":" << (s.jog_active ? "true" : "false") << ","
       << "\"lx\":" << s.lx << ","
       << "\"ly\":" << s.ly << ","
       << "\"rx\":" << s.rx << ","
       << "\"ry\":" << s.ry << ","
       << "\"l2\":" << s.l2 << ","
       << "\"r2\":" << s.r2 << ","
       << "\"dpad_up\":" << (s.dpad_up ? "true" : "false") << ","
       << "\"dpad_down\":" << (s.dpad_down ? "true" : "false") << ","
       << "\"dpad_left\":" << (s.dpad_left ? "true" : "false") << ","
       << "\"dpad_right\":" << (s.dpad_right ? "true" : "false") << ","
       << "\"r1\":" << (s.r1 ? "true" : "false") << ","
       << "\"ss_left_raw\":" << s.ss_left_raw << ","
       << "\"ss_right_raw\":" << s.ss_right_raw << ","
       << "\"ss_dir\":" << s.ss_dir << ","
       << "\"logs\":[";

    for (std::size_t i = 0; i < logs_copy.size(); ++i) {
        if (i > 0) os << ",";
        const auto& e = logs_copy[i];
        os << "{\"seq\":" << e.seq
           << ",\"t\":" << e.ts_s
           << ",\"lvl\":\"" << jsonEscape(e.level) << "\""
           << ",\"msg\":\"" << jsonEscape(e.text) << "\"}";
    }
    os << "]}";
    return os.str();
}

void WebDebugServer::serverLoop() {
    struct pollfd pfd {};
    pfd.fd = listen_fd;
    pfd.events = POLLIN;

    while (running.load()) {
        const int ret = ::poll(&pfd, 1, 100);
        if (ret > 0 && (pfd.revents & POLLIN)) {
            const int client_fd = ::accept(listen_fd, nullptr, nullptr);
            if (client_fd >= 0) {
                // Paralelní worker vlákna (max 8): pomalý Wi-Fi/BT scan nebo terminál
                // nikdy nezablokuje 20 Hz /api/state, E-STOP ani Web Drive!
                if (active_workers.load() < MAX_CONCURRENT_WORKERS) {
                    active_workers.fetch_add(1);
                    std::thread([this, client_fd]() {
                        handleClient(client_fd);
                        ::close(client_fd);
                        active_workers.fetch_sub(1);
                    }).detach();
                } else {
                    const std::string busy =
                        "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 4\r\nConnection: close\r\n\r\nBusy";
                    sendAll(client_fd, busy);
                    ::close(client_fd);
                }
            }
        }
    }
}

void WebDebugServer::handleClient(int client_fd) {
    struct timeval tv {0, 500000};  // 500 ms read timeout
    ::setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    std::string req;
    req.reserve(2048);
    char buf[1024];
    std::size_t header_end = std::string::npos;
    while (req.size() < 4096) {
        const ssize_t n = ::recv(client_fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        req.append(buf, static_cast<std::size_t>(n));
        header_end = req.find("\r\n\r\n");
        if (header_end != std::string::npos) break;
    }
    if (req.empty() || header_end == std::string::npos) return;

    // Parsuj hlavičky a případný Content-Length
    std::map<std::string, std::string> headers;
    std::size_t content_length = 0;
    std::string method, raw_target;
    {
        std::istringstream hss(req.substr(0, header_end));
        std::string first_line;
        if (std::getline(hss, first_line)) {
            std::istringstream fl(first_line);
            fl >> method >> raw_target;
        }
        std::string line;
        while (std::getline(hss, line)) {
            const auto colon = line.find(':');
            if (colon == std::string::npos) continue;
            const std::string hk = toLower(trim(line.substr(0, colon)));
            const std::string hv = trim(line.substr(colon + 1));
            headers[hk] = hv;
            if (hk == "content-length") {
                const long cl = std::strtol(hv.c_str(), nullptr, 10);
                if (cl > 0) content_length = std::min(static_cast<std::size_t>(cl), MAX_HTTP_BODY_BYTES);
            }
        }
    }

    // Dočti zbytek POST těla podle Content-Length
    std::string post_body = req.substr(header_end + 4);
    while (post_body.size() < content_length) {
        const std::size_t want = std::min(sizeof(buf), content_length - post_body.size());
        const ssize_t n = ::recv(client_fd, buf, want, 0);
        if (n <= 0) break;
        post_body.append(buf, static_cast<std::size_t>(n));
    }

    std::string path = raw_target;
    std::string query;
    const std::size_t qpos = raw_target.find('?');
    if (qpos != std::string::npos) {
        path = raw_target.substr(0, qpos);
        query = raw_target.substr(qpos + 1);
    }

    auto params = parseFormParams(query);
    if (!post_body.empty()) {
        const auto body_params = parseFormParams(post_body);
        for (const auto& kv : body_params) {
            params[kv.first] = kv.second;
        }
    }

    auto checkPin = [&]() -> bool {
        if (admin_pin.empty()) return true;
        const auto it = headers.find("x-admin-pin");
        if (it != headers.end() && it->second == admin_pin) return true;
        return getStrParam(params, "pin") == admin_pin;
    };

    std::string status = "200 OK";
    std::string content_type = "application/json";
    std::string body = "{\"ok\":true}";

    if (method == "GET" && (path == "/" || path == "/index.html")) {
        content_type = "text/html; charset=utf-8";
        body = walle_web::kDashboardHtml;
    } else if (method == "GET" && path == "/api/state") {
        body = buildJson();
    } else if (method == "POST" && path == "/api/estop") {
        if (callbacks.on_estop_toggle) callbacks.on_estop_toggle();
    } else if (method == "POST" && path == "/api/enc_reset") {
        if (callbacks.on_enc_reset) callbacks.on_enc_reset();
    } else if (method == "POST" && path == "/api/tuning") {
        int lim = -1, db = -1;
        float acc = -1.0f;
        parseIntParam(params, "speed_limit", lim);
        parseFloatParam(params, "accel", acc);
        parseIntParam(params, "deadband", db);
        if (callbacks.on_tuning) callbacks.on_tuning(lim, acc, db);
    } else if (method == "POST" && path == "/api/pid") {
        int en = -1;
        float kp = -1.0f, ki = -1.0f, kd = -1.0f, ksync = -1.0f, max_rpm = -1.0f;
        parseIntParam(params, "enabled", en);
        parseFloatParam(params, "kp", kp);
        parseFloatParam(params, "ki", ki);
        parseFloatParam(params, "kd", kd);
        parseFloatParam(params, "ksync", ksync);
        parseFloatParam(params, "max_rpm", max_rpm);
        if (callbacks.on_pid) callbacks.on_pid(en, kp, ki, kd, ksync, max_rpm);
    } else if (method == "POST" && path == "/api/web_mode") {
        int en = 0;
        parseIntParam(params, "enabled", en);
        if (callbacks.on_web_mode) callbacks.on_web_mode(en != 0);
    } else if (method == "POST" && path == "/api/web_drive") {
        float l = 0.0f, r = 0.0f;
        parseFloatParam(params, "l", l);
        parseFloatParam(params, "r", r);
        const bool is_jog = (getStrParam(params, "mode") == "jog");
        if (callbacks.on_web_drive) {
            callbacks.on_web_drive(std::clamp(l, -1.0f, 1.0f),
                                   std::clamp(r, -1.0f, 1.0f),
                                   is_jog);
        }
    } else if (method == "POST" && path == "/api/auth/check") {
        if (!checkPin()) {
            status = "401 Unauthorized";
            body = "{\"ok\":false,\"error\":\"Nesprávný Admin PIN\"}";
        }
    } else if (method == "GET" && path == "/api/wifi/status") {
        body = serializeWifiStatus(sys_ctrl::getWifiStatus());
    } else if (method == "POST" && path == "/api/wifi/scan") {
        if (!checkPin()) {
            status = "401 Unauthorized";
            body = "{\"ok\":false,\"error\":\"Vyžadován Admin PIN\"}";
        } else {
            std::string err;
            const auto nets = sys_ctrl::scanWifi(err);
            std::ostringstream os;
            os << "{\"ok\":" << (err.empty() ? "true" : "false")
               << ",\"error\":\"" << jsonEscape(err) << "\",\"networks\":[";
            for (std::size_t i = 0; i < nets.size(); ++i) {
                if (i > 0) os << ",";
                const auto& n = nets[i];
                os << "{\"in_use\":" << (n.in_use ? "true" : "false")
                   << ",\"ssid\":\"" << jsonEscape(n.ssid) << "\""
                   << ",\"signal\":" << n.signal
                   << ",\"security\":\"" << jsonEscape(n.security) << "\""
                   << ",\"freq\":\"" << jsonEscape(n.freq) << "\"}";
            }
            os << "]}";
            body = os.str();
        }
    } else if (method == "POST" && path == "/api/wifi/connect") {
        if (!checkPin()) {
            status = "401 Unauthorized";
            body = "{\"ok\":false,\"error\":\"Vyžadován Admin PIN\"}";
        } else {
            const std::string ssid = getStrParam(params, "ssid");
            const std::string pass = getStrParam(params, "password");
            pushLog("INFO", "Wi-Fi: připojuji se k '" + ssid + "'");
            body = serializeCmdResult(sys_ctrl::connectWifi(ssid, pass));
        }
    } else if (method == "POST" && path == "/api/wifi/profile") {
        if (!checkPin()) {
            status = "401 Unauthorized";
            body = "{\"ok\":false,\"error\":\"Vyžadován Admin PIN\"}";
        } else {
            const std::string name = getStrParam(params, "name");
            const bool up = (getStrParam(params, "action") != "down");
            pushLog("INFO", std::string("Wi-Fi profil '") + name + "' -> " + (up ? "UP" : "DOWN"));
            body = serializeCmdResult(sys_ctrl::setWifiProfile(name, up));
        }
    } else if (method == "POST" && path == "/api/wifi/ap") {
        if (!checkPin()) {
            status = "401 Unauthorized";
            body = "{\"ok\":false,\"error\":\"Vyžadován Admin PIN\"}";
        } else {
            const bool up = (getStrParam(params, "action") != "down");
            pushLog("WARN", up ? "Wi-Fi: zapínám AP hotspot walle-ap (10.42.0.1)"
                               : "Wi-Fi: vypínám AP hotspot walle-ap");
            body = serializeCmdResult(sys_ctrl::setWifiAp(up));
        }
    } else if (method == "GET" && path == "/api/bt/status") {
        body = serializeBtStatus(sys_ctrl::getBtStatus());
    } else if (method == "POST" && path == "/api/bt/scan") {
        if (!checkPin()) {
            status = "401 Unauthorized";
            body = "{\"ok\":false,\"error\":\"Vyžadován Admin PIN\"}";
        } else {
            pushLog("INFO", "Bluetooth: spuštěn 6s sken zařízení...");
            body = serializeBtStatus(sys_ctrl::scanBt(6));
        }
    } else if (method == "POST" && path == "/api/bt/action") {
        if (!checkPin()) {
            status = "401 Unauthorized";
            body = "{\"ok\":false,\"error\":\"Vyžadován Admin PIN\"}";
        } else {
            const std::string action = getStrParam(params, "action");
            const std::string mac = getStrParam(params, "mac");
            pushLog("INFO", "Bluetooth akce: " + action + (mac.empty() ? "" : (" " + mac)));
            body = serializeCmdResult(sys_ctrl::btAction(action, mac));
        }
    } else if (method == "POST" && path == "/api/sys/exec") {
        if (!checkPin()) {
            status = "401 Unauthorized";
            body = "{\"ok\":false,\"error\":\"Vyžadován Admin PIN\"}";
        } else {
            const std::string cmd = getStrParam(params, "cmd");
            const std::string cwd = getStrParam(params, "cwd");
            pushLog("INFO", "Terminál: $ " + (cmd.size() > 60 ? cmd.substr(0, 60) + "..." : cmd));
            const auto r = sys_ctrl::execShellCommand(cmd, cwd, 15000);
            std::ostringstream os;
            os << "{"
               << "\"ok\":" << (r.ok ? "true" : "false") << ","
               << "\"timed_out\":" << (r.timed_out ? "true" : "false") << ","
               << "\"exit_code\":" << r.exit_code << ","
               << "\"cwd\":\"" << jsonEscape(r.cwd) << "\","
               << "\"output\":\"" << jsonEscape(r.output) << "\""
               << "}";
            body = os.str();
        }
    } else {
        status = "404 Not Found";
        content_type = "text/plain; charset=utf-8";
        body = "Not Found";
    }

    std::ostringstream resp;
    resp << "HTTP/1.1 " << status << "\r\n"
         << "Content-Type: " << content_type << "\r\n"
         << "Content-Length: " << body.size() << "\r\n"
         << "Cache-Control: no-store\r\n"
         << "Connection: close\r\n\r\n"
         << body;
    sendAll(client_fd, resp.str());
}
