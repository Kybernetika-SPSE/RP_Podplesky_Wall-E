#include "ina219.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <iostream>

#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace {
constexpr std::uint8_t REG_CONFIG      = 0x00;
constexpr std::uint8_t REG_BUS_VOLTAGE = 0x02;

// Konfigurace INA219 (TI datasheet, Table 3):
//   BRNG = 1    (bit 13)    -> 32 V rozsah (nutné pro 3S LiPo 9.9-12.6 V + rezerva proti špičkám)
//   PG   = 11   (bity 12:11)-> +-320 mV (výchozí)
//   BADC = 1100 (bity 10:7) -> 12-bit, průměrování 16 vzorků (8.51 ms) proti PWM šumu motorů
//   SADC = 0011 (bity 6:3)  -> 12-bit (nepoužito)
//   MODE = 110  (bity 2:0)  -> Bus voltage, continuous (J27 má zapojené pouze Vin- = +12V)
constexpr std::uint16_t CFG_32V_BUS_AVG16 = 0x3E1E;

constexpr float DRY_RUN_SIM_VOLTAGE_V = 11.80f;
}  // namespace

Ina219::Ina219(std::string i2c_device, std::uint8_t address)
    : devicePath(std::move(i2c_device)),
      i2cAddr(address) {}

Ina219::~Ina219() {
    shutdown();
}

bool Ina219::writeReg16(std::uint8_t reg, std::uint16_t val) {
    if (i2cFd < 0) return false;
    const std::uint8_t buf[3] = {
        reg,
        static_cast<std::uint8_t>((val >> 8) & 0xFF),
        static_cast<std::uint8_t>(val & 0xFF),
    };
    return ::write(i2cFd, buf, sizeof(buf)) == static_cast<ssize_t>(sizeof(buf));
}

bool Ina219::readReg16(std::uint8_t reg, std::uint16_t& val) {
    if (i2cFd < 0) return false;
    if (::write(i2cFd, &reg, 1) != 1) return false;
    std::uint8_t buf[2]{};
    if (::read(i2cFd, buf, sizeof(buf)) != static_cast<ssize_t>(sizeof(buf))) return false;
    val = static_cast<std::uint16_t>((static_cast<std::uint16_t>(buf[0]) << 8) | buf[1]);
    return true;
}

bool Ina219::begin(bool dry_run) {
    std::lock_guard<std::mutex> lock(ioMutex);
    dryRun = dry_run;
    ready = false;

    if (i2cFd >= 0) {
        ::close(i2cFd);
        i2cFd = -1;
    }

    if (dryRun) {
        ready = true;
        std::cout << "[INA219] DRY-RUN režim (" << devicePath << " @ 0x" << std::hex
                  << static_cast<int>(i2cAddr) << std::dec
                  << ", simulované napětí " << DRY_RUN_SIM_VOLTAGE_V << " V).\n";
        return true;
    }

    i2cFd = ::open(devicePath.c_str(), O_RDWR);
    if (i2cFd < 0) {
        std::cerr << "[INA219] VAROVÁNÍ: Nelze otevřít " << devicePath
                  << " (" << std::strerror(errno) << ") — telemetrie baterie vypnuta.\n";
        return false;
    }

    if (::ioctl(i2cFd, I2C_SLAVE, i2cAddr) < 0) {
        std::cerr << "[INA219] VAROVÁNÍ: I2C_SLAVE 0x" << std::hex
                  << static_cast<int>(i2cAddr) << std::dec << " selhal.\n";
        ::close(i2cFd);
        i2cFd = -1;
        return false;
    }

    if (!writeReg16(REG_CONFIG, CFG_32V_BUS_AVG16)) {
        std::cerr << "[INA219] VAROVÁNÍ: INA219 neodpovídá na adrese 0x" << std::hex
                  << static_cast<int>(i2cAddr) << std::dec
                  << " (zkontroluj propájení A0 na INA219) — telemetrie baterie vypnuta.\n";
        ::close(i2cFd);
        i2cFd = -1;
        return false;
    }

    std::uint16_t readback = 0;
    if (!readReg16(REG_CONFIG, readback) || (readback & 0x3FFF) != (CFG_32V_BUS_AVG16 & 0x3FFF)) {
        std::cerr << "[INA219] VAROVÁNÍ: Nečekaná odpověď z 0x" << std::hex
                  << static_cast<int>(i2cAddr) << " (config=0x" << readback << ")" << std::dec
                  << " — telemetrie baterie vypnuta.\n";
        ::close(i2cFd);
        i2cFd = -1;
        return false;
    }

    ready = true;
    std::cout << "[INA219] Aktivní (" << devicePath << " @ 0x" << std::hex
              << static_cast<int>(i2cAddr) << std::dec << ", 32 V Bus Voltage, 16x avg).\n";
    return true;
}

bool Ina219::readBusVoltage(float& voltage_v) {
    std::lock_guard<std::mutex> lock(ioMutex);
    if (!ready) return false;
    if (dryRun) {
        voltage_v = DRY_RUN_SIM_VOLTAGE_V;
        return true;
    }

    std::uint16_t raw = 0;
    if (!readReg16(REG_BUS_VOLTAGE, raw)) return false;

    // Bity 15..3 obsahují napětí sběrnice s krokem 4 mV/LSB (bit 1 = CNVR, bit 0 = OVF)
    voltage_v = static_cast<float>(raw >> 3) * 0.004f;
    return true;
}

void Ina219::shutdown() {
    std::lock_guard<std::mutex> lock(ioMutex);
    if (i2cFd >= 0) {
        ::close(i2cFd);
        i2cFd = -1;
    }
    ready = false;
}

int Ina219::estimateLipo3sPercent(float voltage_v) {
    // Typická vybíjecí křivka 3S LiPo (v klidu / lehké zátěži)
    struct Point {
        float v;
        float pct;
    };
    static constexpr Point kCurve[] = {
        {9.90f, 0.0f},
        {10.50f, 5.0f},
        {11.10f, 20.0f},
        {11.40f, 45.0f},
        {11.55f, 60.0f},
        {11.85f, 75.0f},
        {12.15f, 88.0f},
        {12.60f, 100.0f},
    };

    if (voltage_v <= kCurve[0].v) return 0;
    constexpr std::size_t n = sizeof(kCurve) / sizeof(kCurve[0]);
    if (voltage_v >= kCurve[n - 1].v) return 100;

    for (std::size_t i = 0; i + 1 < n; ++i) {
        if (voltage_v >= kCurve[i].v && voltage_v <= kCurve[i + 1].v) {
            const float t = (voltage_v - kCurve[i].v) / (kCurve[i + 1].v - kCurve[i].v);
            const float pct = kCurve[i].pct + t * (kCurve[i + 1].pct - kCurve[i].pct);
            return std::clamp(static_cast<int>(std::lround(pct)), 0, 100);
        }
    }
    return 0;
}
