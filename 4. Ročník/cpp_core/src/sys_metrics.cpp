#include "sys_metrics.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

namespace {

std::string toLower(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool readFirstLine(const fs::path& p, std::string& out) {
    std::ifstream f(p);
    if (!f.is_open()) return false;
    if (!std::getline(f, out)) return false;
    while (!out.empty() && (out.back() == '\r' || out.back() == '\n' || out.back() == ' ')) {
        out.pop_back();
    }
    return !out.empty();
}

}  // namespace

float SystemMetricsReader::readCpuLoad() {
    std::ifstream f("/proc/stat");
    std::string line;
    if (!f.is_open() || !std::getline(f, line)) return 0.0f;

    std::istringstream iss(line);
    std::string cpu_lbl;
    std::uint64_t user = 0, nice = 0, sys = 0, idle = 0, iowait = 0, irq = 0, softirq = 0, steal = 0;
    iss >> cpu_lbl >> user >> nice >> sys >> idle >> iowait >> irq >> softirq >> steal;

    const std::uint64_t idle_all = idle + iowait;
    const std::uint64_t total = user + nice + sys + idle_all + irq + softirq + steal;

    float load = 0.0f;
    if (has_prev_cpu && total > prev_total) {
        const std::uint64_t dt_total = total - prev_total;
        const std::uint64_t dt_idle = (idle_all >= prev_idle) ? (idle_all - prev_idle) : 0;
        load = 100.0f * static_cast<float>(dt_total - dt_idle) / static_cast<float>(dt_total);
    }

    prev_idle = idle_all;
    prev_total = total;
    has_prev_cpu = true;
    return std::clamp(load, 0.0f, 100.0f);
}

void SystemMetricsReader::readMemory(SystemMetrics& out) {
    std::ifstream f("/proc/meminfo");
    if (!f.is_open()) return;

    std::uint64_t total_kb = 0;
    std::uint64_t avail_kb = 0;
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("MemTotal:", 0) == 0) {
            std::istringstream iss(line.substr(9));
            iss >> total_kb;
        } else if (line.rfind("MemAvailable:", 0) == 0) {
            std::istringstream iss(line.substr(13));
            iss >> avail_kb;
        }
        if (total_kb > 0 && avail_kb > 0) break;
    }

    if (total_kb > 0) {
        const std::uint64_t used_kb = (total_kb > avail_kb) ? (total_kb - avail_kb) : 0;
        out.ram_total_mb = static_cast<int>(total_kb / 1024);
        out.ram_used_mb = static_cast<int>(used_kb / 1024);
        out.ram_pct = std::clamp(100.0f * static_cast<float>(used_kb) / static_cast<float>(total_kb),
                                 0.0f, 100.0f);
    }
}

void SystemMetricsReader::readThermals(SystemMetrics& out) {
    std::error_code ec;
    const fs::path base("/sys/devices/virtual/thermal");
    if (!fs::exists(base, ec)) return;

    float fallback_temp = 0.0f;
    bool has_fallback = false;

    for (const auto& entry : fs::directory_iterator(base, ec)) {
        const std::string name = entry.path().filename().string();
        if (name.rfind("thermal_zone", 0) != 0) continue;

        std::string type_str, temp_str;
        if (!readFirstLine(entry.path() / "type", type_str)) continue;
        if (!readFirstLine(entry.path() / "temp", temp_str)) continue;

        float raw = 0.0f;
        try {
            raw = std::stof(temp_str);
        } catch (...) {
            continue;
        }
        const float temp_c = (std::abs(raw) > 200.0f) ? (raw / 1000.0f) : raw;
        if (temp_c < -20.0f || temp_c > 130.0f) continue;

        const std::string tl = toLower(type_str);
        if (!out.cpu_temp_ok &&
            (tl.find("cpu") != std::string::npos ||
             tl.find("x86_pkg") != std::string::npos ||
             tl.find("tctl") != std::string::npos ||
             tl.find("core") != std::string::npos)) {
            out.cpu_temp_c = temp_c;
            out.cpu_temp_ok = true;
        } else if (!out.gpu_temp_ok &&
                   (tl.find("gpu") != std::string::npos ||
                    tl.find("amdgpu") != std::string::npos ||
                    tl.find("soc0") != std::string::npos)) {
            out.gpu_temp_c = temp_c;
            out.gpu_temp_ok = true;
        } else if (!has_fallback) {
            fallback_temp = temp_c;
            has_fallback = true;
        }
    }

    if (!out.cpu_temp_ok && has_fallback) {
        out.cpu_temp_c = fallback_temp;
        out.cpu_temp_ok = true;
    }

    // Fallback pro hwmon (např. amdgpu/k10temp na desktopu / notebooku)
    if (!out.cpu_temp_ok || !out.gpu_temp_ok) {
        const fs::path hwmon("/sys/class/hwmon");
        if (fs::exists(hwmon, ec)) {
            for (const auto& entry : fs::directory_iterator(hwmon, ec)) {
                std::string name_str, temp_str;
                if (!readFirstLine(entry.path() / "name", name_str)) continue;
                if (!readFirstLine(entry.path() / "temp1_input", temp_str)) continue;
                float raw = 0.0f;
                try {
                    raw = std::stof(temp_str);
                } catch (...) {
                    continue;
                }
                const float temp_c = raw / 1000.0f;
                if (temp_c < -20.0f || temp_c > 130.0f) continue;

                const std::string nl = toLower(name_str);
                if (!out.cpu_temp_ok &&
                    (nl.find("k10temp") != std::string::npos ||
                     nl.find("coretemp") != std::string::npos ||
                     nl.find("zenpower") != std::string::npos)) {
                    out.cpu_temp_c = temp_c;
                    out.cpu_temp_ok = true;
                } else if (!out.gpu_temp_ok &&
                           (nl.find("amdgpu") != std::string::npos ||
                            nl.find("gpu") != std::string::npos)) {
                    out.gpu_temp_c = temp_c;
                    out.gpu_temp_ok = true;
                }
            }
        }
    }
}

void SystemMetricsReader::readWifi(SystemMetrics& out) {
    std::ifstream f("/proc/net/wireless");
    if (!f.is_open()) return;

    std::string line;
    int line_idx = 0;
    while (std::getline(f, line)) {
        ++line_idx;
        if (line_idx <= 2) continue;  // Přeskoč 2 řádky hlavičky
        const auto colon = line.find(':');
        if (colon == std::string::npos) continue;

        std::istringstream iss(line.substr(colon + 1));
        int status = 0;
        float link_q = 0.0f;
        float level = 0.0f;
        if (iss >> status >> link_q >> level) {
            int dbm = static_cast<int>(std::lround(level));
            if (dbm > 0 && dbm <= 255) {
                // Některé drivery vrací unsigned 8-bit dBm (např. 196 -> -60 dBm)
                dbm -= 256;
            }
            if (dbm < 0 && dbm > -120) {
                out.wifi_dbm = dbm;
                out.wifi_ok = true;
                return;
            }
        }
    }
}

SystemMetrics SystemMetricsReader::sample() {
    SystemMetrics m;
    m.cpu_load_pct = readCpuLoad();
    readMemory(m);
    readThermals(m);
    readWifi(m);
    return m;
}
