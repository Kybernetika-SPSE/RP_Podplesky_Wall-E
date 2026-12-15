#pragma once

#include <cstdint>

struct SystemMetrics {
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
};

class SystemMetricsReader {
private:
    bool has_prev_cpu = false;
    std::uint64_t prev_idle = 0;
    std::uint64_t prev_total = 0;

    float readCpuLoad();
    void readMemory(SystemMetrics& out);
    void readThermals(SystemMetrics& out);
    void readWifi(SystemMetrics& out);

public:
    SystemMetrics sample();
};
