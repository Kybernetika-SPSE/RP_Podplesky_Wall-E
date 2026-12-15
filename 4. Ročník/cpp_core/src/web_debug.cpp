#include "web_debug.h"
#include "web_dashboard_html.h"

#include <algorithm>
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

std::map<std::string, std::string> parseQueryParams(const std::string& qs) {
    std::map<std::string, std::string> params;
    std::size_t pos = 0;
    while (pos < qs.size()) {
        std::size_t amp = qs.find('&', pos);
        if (amp == std::string::npos) amp = qs.size();
        const std::string pair = qs.substr(pos, amp - pos);
        const std::size_t eq = pair.find('=');
        if (eq != std::string::npos) {
            params[pair.substr(0, eq)] = pair.substr(eq + 1);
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

}  // namespace

WebDebugServer::WebDebugServer(int listen_port, WebDebugCallbacks cbs)
    : port(listen_port),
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
                handleClient(client_fd);
                ::close(client_fd);
            }
        }
    }
}

void WebDebugServer::handleClient(int client_fd) {
    struct timeval tv {0, 300000};  // 300 ms read timeout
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
    if (req.empty()) return;

    std::string method, raw_target;
    {
        std::istringstream iss(req);
        iss >> method >> raw_target;
    }

    std::string path = raw_target;
    std::string query;
    const std::size_t qpos = raw_target.find('?');
    if (qpos != std::string::npos) {
        path = raw_target.substr(0, qpos);
        query = raw_target.substr(qpos + 1);
    }

    std::string post_body;
    if (header_end != std::string::npos) {
        post_body = req.substr(header_end + 4);
    }
    auto params = parseQueryParams(query);
    if (!post_body.empty()) {
        const auto body_params = parseQueryParams(post_body);
        for (const auto& kv : body_params) {
            params[kv.first] = kv.second;
        }
    }

    std::string status = "200 OK";
    std::string content_type = "text/plain; charset=utf-8";
    std::string body = "OK";

    if (method == "GET" && (path == "/" || path == "/index.html")) {
        content_type = "text/html; charset=utf-8";
        body = walle_web::kDashboardHtml;
    } else if (method == "GET" && path == "/api/state") {
        content_type = "application/json";
        body = buildJson();
    } else if (method == "POST" && path == "/api/estop") {
        if (callbacks.on_estop_toggle) callbacks.on_estop_toggle();
        content_type = "application/json";
        body = "{\"ok\":true}";
    } else if (method == "POST" && path == "/api/enc_reset") {
        if (callbacks.on_enc_reset) callbacks.on_enc_reset();
        content_type = "application/json";
        body = "{\"ok\":true}";
    } else if (method == "POST" && path == "/api/tuning") {
        int lim = -1, db = -1;
        float acc = -1.0f;
        parseIntParam(params, "speed_limit", lim);
        parseFloatParam(params, "accel", acc);
        parseIntParam(params, "deadband", db);
        if (callbacks.on_tuning) callbacks.on_tuning(lim, acc, db);
        content_type = "application/json";
        body = "{\"ok\":true}";
    } else if (method == "POST" && path == "/api/web_mode") {
        int en = 0;
        parseIntParam(params, "enabled", en);
        if (callbacks.on_web_mode) callbacks.on_web_mode(en != 0);
        content_type = "application/json";
        body = "{\"ok\":true}";
    } else if (method == "POST" && path == "/api/web_drive") {
        float l = 0.0f, r = 0.0f;
        parseFloatParam(params, "l", l);
        parseFloatParam(params, "r", r);
        const auto it_mode = params.find("mode");
        const bool is_jog = (it_mode != params.end() && it_mode->second == "jog");
        if (callbacks.on_web_drive) {
            callbacks.on_web_drive(std::clamp(l, -1.0f, 1.0f),
                                   std::clamp(r, -1.0f, 1.0f),
                                   is_jog);
        }
        content_type = "application/json";
        body = "{\"ok\":true}";
    } else {
        status = "404 Not Found";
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
