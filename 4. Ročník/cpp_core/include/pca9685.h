#pragma once

#include <cstdint>
#include <mutex>
#include <string>

#include "gpio_line.h"

class Pca9685 {
public:
    static constexpr std::uint16_t PWM_RES = 4095;

    Pca9685(std::string i2c_device, std::uint8_t address, std::string oe_gpio_line);
    ~Pca9685();

    Pca9685(const Pca9685&) = delete;
    Pca9685& operator=(const Pca9685&) = delete;

    bool begin(int pwm_freq_hz, bool dry_run = false);
    bool setChannelDuty(std::uint8_t channel, std::uint16_t duty_12bit);
    void allOff();

    // OE je Active LOW: enabled=true -> OE=0 (motory povolené), enabled=false -> OE=1 (E-STOP)
    void setOutputEnabled(bool enabled);
    bool isOutputEnabled() const { return outputEnabled; }
    bool isReady() const { return ready; }
    bool isOeGpioOk() const { return dryRun || oeGpio.isOpen(); }

    void shutdown();

    // 100 % async-signal-safe nouzové zastavení (pro SIGSEGV/SIGABRT/std::terminate).
    // Bez mutexů a alokací: nastaví OE = HIGH (+ INPUT) a pošle ALL_OFF přes I2C.
    static void emergencyStopFromSignal() noexcept;

private:
    std::string devicePath;
    std::uint8_t i2cAddr;
    std::string oeLineName;

    int i2cFd = -1;
    bool dryRun = false;
    bool ready = false;
    bool outputEnabled = false;
    GpioOutputLine oeGpio;
    mutable std::mutex ioMutex;

    bool writeReg(std::uint8_t reg, std::uint8_t val);
    bool readReg(std::uint8_t reg, std::uint8_t& val);
    bool writeBytes(const std::uint8_t* data, std::size_t len);
};
