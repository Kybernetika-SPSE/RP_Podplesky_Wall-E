#pragma once

#include <cstdint>
#include <mutex>
#include <string>

// Nativní Linux I2C driver pro TI INA219 (měření napětí 3S LiPo na PCB v2.0, konektor J27).
// Sdílí stejnou sběrnici /dev/i2c-7 jako PCA9685 (Pin 3 SDA, Pin 5 SCL na Jetsonu).
// POVINNÉ NA HW: na modulu INA219 propájet propojku A0 -> I2C adresa 0x41 (bez kolize s PCA9685 0x40).
// Pozn.: Na J27 je připojen pouze pin 5 (Vin- = +12V) a pin 6 (Vin+) je NC -> měří se čistě Bus Voltage.

class Ina219 {
public:
    Ina219(std::string i2c_device, std::uint8_t address);
    ~Ina219();

    Ina219(const Ina219&) = delete;
    Ina219& operator=(const Ina219&) = delete;

    bool begin(bool dry_run = false);
    bool readBusVoltage(float& voltage_v);
    bool isReady() const { return ready; }
    void shutdown();

    // Orientační procento nabití 3S LiPo z klidového/zátěžového napětí (9.90 V = 0 %, 12.60 V = 100 %)
    static int estimateLipo3sPercent(float voltage_v);

private:
    std::string devicePath;
    std::uint8_t i2cAddr;

    int i2cFd = -1;
    bool dryRun = false;
    bool ready = false;
    mutable std::mutex ioMutex;

    bool writeReg16(std::uint8_t reg, std::uint16_t val);
    bool readReg16(std::uint8_t reg, std::uint16_t& val);
};
