#include "pca9685.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <thread>

#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace {
constexpr std::uint8_t REG_MODE1       = 0x00;
constexpr std::uint8_t REG_MODE2       = 0x01;
constexpr std::uint8_t REG_LED0_ON_L   = 0x06;
constexpr std::uint8_t REG_ALL_ON_L    = 0xFA;
constexpr std::uint8_t REG_ALL_ON_H    = 0xFB;
constexpr std::uint8_t REG_ALL_OFF_L   = 0xFC;
constexpr std::uint8_t REG_ALL_OFF_H   = 0xFD;
constexpr std::uint8_t REG_PRE_SCALE   = 0xFE;

constexpr std::uint8_t MODE1_RESTART   = 0x80;
constexpr std::uint8_t MODE1_AI        = 0x20;
constexpr std::uint8_t MODE1_SLEEP     = 0x10;
constexpr std::uint8_t MODE2_OUTDRV    = 0x04;
constexpr double OSC_CLOCK_HZ          = 25000000.0;
}  // namespace

Pca9685::Pca9685(std::string i2c_device, std::uint8_t address, std::string oe_gpio_line)
    : devicePath(std::move(i2c_device)),
      i2cAddr(address),
      oeLineName(std::move(oe_gpio_line)) {}

Pca9685::~Pca9685() {
    shutdown();
}

bool Pca9685::writeReg(std::uint8_t reg, std::uint8_t val) {
    const std::uint8_t buf[2] = {reg, val};
    return writeBytes(buf, sizeof(buf));
}

bool Pca9685::readReg(std::uint8_t reg, std::uint8_t& val) {
    if (i2cFd < 0) return false;
    if (::write(i2cFd, &reg, 1) != 1) return false;
    return ::read(i2cFd, &val, 1) == 1;
}

bool Pca9685::writeBytes(const std::uint8_t* data, std::size_t len) {
    if (i2cFd < 0) return false;
    return ::write(i2cFd, data, len) == static_cast<ssize_t>(len);
}

bool Pca9685::begin(int pwm_freq_hz, bool dry_run) {
    std::lock_guard<std::mutex> lock(ioMutex);
    dryRun = dry_run;
    ready = false;
    outputEnabled = false;

    if (dryRun) {
        ready = true;
        std::cout << "[PCA9685] DRY-RUN režim (" << devicePath << " @ 0x" << std::hex
                  << static_cast<int>(i2cAddr) << std::dec << ", " << pwm_freq_hz
                  << " Hz, OE=" << oeLineName << ").\n";
        return true;
    }

    // 1. Otevři OE linku s výchozí hodnotou 1 (Active LOW -> výstupy bezpečně VYPNUTÉ)
    if (!oeGpio.open(oeLineName, "walle_estop_oe", 1)) {
        std::cerr << "[PCA9685] VAROVÁNÍ: Nepodařilo se otevřít OE linku " << oeLineName
                  << " (HW E-STOP přes GPIO nebude aktivní).\n";
    }

    // 2. Otevři I2C sběrnici
    i2cFd = ::open(devicePath.c_str(), O_RDWR);
    if (i2cFd < 0) {
        std::cerr << "[PCA9685] CHYBA: Nelze otevřít " << devicePath
                  << " (" << std::strerror(errno) << ").\n";
        return false;
    }

    if (::ioctl(i2cFd, I2C_SLAVE, i2cAddr) < 0) {
        std::cerr << "[PCA9685] CHYBA: I2C_SLAVE 0x" << std::hex
                  << static_cast<int>(i2cAddr) << std::dec << " selhal.\n";
        ::close(i2cFd);
        i2cFd = -1;
        return false;
    }

    // 3. Vynuluj všechny kanály (FULL OFF) před konfigurací
    const std::uint8_t all_off_pkt[5] = {REG_ALL_ON_L, 0x00, 0x00, 0x00, 0x10};
    if (!writeBytes(all_off_pkt, sizeof(all_off_pkt))) {
        std::cerr << "[PCA9685] CHYBA: PCA9685 neodpovídá na adrese 0x" << std::hex
                  << static_cast<int>(i2cAddr) << std::dec << ".\n";
        ::close(i2cFd);
        i2cFd = -1;
        return false;
    }

    // 4. Nastav totem-pole výstupy (MODE2 OUTDRV) a prescaler pro cílovou frekvenci
    const int clamped_hz = std::clamp(pwm_freq_hz, 24, 1526);
    const int prescale_val = std::clamp(
        static_cast<int>(std::lround(OSC_CLOCK_HZ / (4096.0 * clamped_hz)) - 1), 3, 255);

    std::uint8_t old_mode = 0;
    if (!readReg(REG_MODE1, old_mode)) old_mode = 0x00;

    const std::uint8_t sleep_mode = static_cast<std::uint8_t>((old_mode & ~MODE1_RESTART) | MODE1_SLEEP);
    if (!writeReg(REG_MODE2, MODE2_OUTDRV) ||
        !writeReg(REG_MODE1, sleep_mode) ||
        !writeReg(REG_PRE_SCALE, static_cast<std::uint8_t>(prescale_val)) ||
        !writeReg(REG_MODE1, MODE1_AI)) {
        std::cerr << "[PCA9685] CHYBA: Zápis konfigurace frekvence selhal.\n";
        ::close(i2cFd);
        i2cFd = -1;
        return false;
    }

    std::this_thread::sleep_for(std::chrono::microseconds(600));
    writeReg(REG_MODE1, static_cast<std::uint8_t>(MODE1_AI | MODE1_RESTART));

    ready = true;
    std::cout << "[PCA9685] Aktivní (" << devicePath << " @ 0x" << std::hex
              << static_cast<int>(i2cAddr) << std::dec << ", " << clamped_hz
              << " Hz, prescale=" << prescale_val << ", OE=" << oeLineName << ").\n";
    return true;
}

bool Pca9685::setChannelDuty(std::uint8_t channel, std::uint16_t duty_12bit) {
    if (channel >= 16) return false;
    std::lock_guard<std::mutex> lock(ioMutex);
    if (!ready) return false;
    if (dryRun) return true;

    const std::uint8_t base_reg = static_cast<std::uint8_t>(REG_LED0_ON_L + 4 * channel);
    std::uint8_t pkt[5];
    pkt[0] = base_reg;

    if (duty_12bit == 0) {
        pkt[1] = 0x00;
        pkt[2] = 0x00;
        pkt[3] = 0x00;
        pkt[4] = 0x10;  // FULL OFF
    } else if (duty_12bit >= PWM_RES) {
        pkt[1] = 0x00;
        pkt[2] = 0x10;  // FULL ON
        pkt[3] = 0x00;
        pkt[4] = 0x00;
    } else {
        pkt[1] = 0x00;
        pkt[2] = 0x00;
        pkt[3] = static_cast<std::uint8_t>(duty_12bit & 0xFF);
        pkt[4] = static_cast<std::uint8_t>((duty_12bit >> 8) & 0x0F);
    }

    return writeBytes(pkt, sizeof(pkt));
}

void Pca9685::allOff() {
    std::lock_guard<std::mutex> lock(ioMutex);
    if (!ready || dryRun) return;
    const std::uint8_t pkt[5] = {REG_ALL_ON_L, 0x00, 0x00, 0x00, 0x10};
    writeBytes(pkt, sizeof(pkt));
}

void Pca9685::setOutputEnabled(bool enabled) {
    std::lock_guard<std::mutex> lock(ioMutex);
    outputEnabled = enabled;
    if (dryRun) return;

    if (!enabled) {
        // Nejprve hardwarově zamkni OE = HIGH, pak vynuluj všechny PWM registry
        if (oeGpio.isOpen()) oeGpio.setValue(1);
        if (ready) {
            const std::uint8_t pkt[5] = {REG_ALL_ON_L, 0x00, 0x00, 0x00, 0x10};
            writeBytes(pkt, sizeof(pkt));
        }
    } else {
        if (oeGpio.isOpen()) oeGpio.setValue(0);
    }
}

void Pca9685::shutdown() {
    std::lock_guard<std::mutex> lock(ioMutex);
    outputEnabled = false;
    if (!dryRun) {
        if (oeGpio.isOpen()) {
            oeGpio.setValue(1);  // Active LOW -> vypnuto
            oeGpio.closeLine();  // Externí 2.2k pull-up drží OE = HIGH
        }
        if (i2cFd >= 0) {
            const std::uint8_t pkt[5] = {REG_ALL_ON_L, 0x00, 0x00, 0x00, 0x10};
            writeBytes(pkt, sizeof(pkt));
            ::close(i2cFd);
            i2cFd = -1;
        }
    }
    ready = false;
}
