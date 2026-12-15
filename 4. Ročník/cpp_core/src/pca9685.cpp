#include "pca9685.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <thread>

#include <fcntl.h>
#include <linux/gpio.h>
#include <linux/i2c-dev.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace {
std::atomic<int> s_emergency_oe_fd{-1};
std::atomic<int> s_emergency_i2c_fd{-1};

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
        s_emergency_oe_fd.store(-1, std::memory_order_release);
    } else {
        s_emergency_oe_fd.store(oeGpio.getFd(), std::memory_order_release);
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

    // 3. Vynuluj všechny kanály (FULL OFF) po jednotlivých registrech — funguje i když je MODE1_AI=0
    if (!writeReg(REG_ALL_ON_L, 0x00) ||
        !writeReg(REG_ALL_ON_H, 0x00) ||
        !writeReg(REG_ALL_OFF_L, 0x00) ||
        !writeReg(REG_ALL_OFF_H, 0x10)) {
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
    if (!writeReg(REG_MODE1, static_cast<std::uint8_t>(MODE1_AI | MODE1_RESTART))) {
        std::cerr << "[PCA9685] CHYBA: Probuzení oscilátoru PCA9685 selhalo.\n";
        ::close(i2cFd);
        i2cFd = -1;
        return false;
    }

    // Znovu potvrď FULL OFF na všech kanálech s již aktivním MODE1_AI
    const std::uint8_t all_off_pkt[5] = {REG_ALL_ON_L, 0x00, 0x00, 0x00, 0x10};
    (void)writeBytes(all_off_pkt, sizeof(all_off_pkt));

    s_emergency_i2c_fd.store(i2cFd, std::memory_order_release);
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
    if (dryRun) {
        outputEnabled = enabled;
        return;
    }

    if (!enabled) {
        outputEnabled = false;
        // Nejprve hardwarově zamkni OE = HIGH, pak vynuluj všechny PWM registry
        if (oeGpio.isOpen()) oeGpio.setValue(1);
        if (ready) {
            const std::uint8_t pkt[5] = {REG_ALL_ON_L, 0x00, 0x00, 0x00, 0x10};
            writeBytes(pkt, sizeof(pkt));
        }
    } else {
        if (!ready) {
            outputEnabled = false;
            if (oeGpio.isOpen()) oeGpio.setValue(1);
            std::cerr << "[PCA9685] Odmítnuto odemknutí OE: PCA9685 není inicializován!\n";
            return;
        }
        outputEnabled = true;
        if (oeGpio.isOpen()) oeGpio.setValue(0);
    }
}

void Pca9685::shutdown() {
    std::lock_guard<std::mutex> lock(ioMutex);
    outputEnabled = false;
    s_emergency_i2c_fd.store(-1, std::memory_order_release);
    s_emergency_oe_fd.store(-1, std::memory_order_release);
    if (!dryRun) {
        if (oeGpio.isOpen()) {
            oeGpio.setValue(1);  // Active LOW -> okamžitě zablokuj výstupy
        }
        if (i2cFd >= 0) {
            const std::uint8_t pkt[5] = {REG_ALL_ON_L, 0x00, 0x00, 0x00, 0x10};
            writeBytes(pkt, sizeof(pkt));
            ::close(i2cFd);
            i2cFd = -1;
        }
        if (oeGpio.isOpen()) {
            oeGpio.closeLine();  // Drží safe_value=1 a přepne na INPUT (pull-up R2 drží OE=HIGH)
        }
    }
    ready = false;
}

void Pca9685::emergencyStopFromSignal() noexcept {
    // 1. Okamžitě hardwarově zamkni OE = HIGH (Active LOW -> vypnuto) + přepni na INPUT (pull-up R2)
    const int oe_fd = s_emergency_oe_fd.load(std::memory_order_acquire);
    if (oe_fd >= 0) {
        struct gpiohandle_data data {};
        data.values[0] = 1;
        (void)::ioctl(oe_fd, GPIOHANDLE_SET_LINE_VALUES_IOCTL, &data);
#ifdef GPIOHANDLE_SET_CONFIG_IOCTL
        struct gpiohandle_config cfg {};
        cfg.flags = GPIOHANDLE_REQUEST_INPUT;
        (void)::ioctl(oe_fd, GPIOHANDLE_SET_CONFIG_IOCTL, &cfg);
#endif
    }

    // 2. Záloha přes I2C: pošli jednotlivé zápisy FULL OFF (funguje nezávisle na MODE1_AI)
    const int i2c_fd = s_emergency_i2c_fd.load(std::memory_order_acquire);
    if (i2c_fd >= 0) {
        const std::uint8_t r0[2] = {REG_ALL_ON_L, 0x00};
        const std::uint8_t r1[2] = {REG_ALL_ON_H, 0x00};
        const std::uint8_t r2[2] = {REG_ALL_OFF_L, 0x00};
        const std::uint8_t r3[2] = {REG_ALL_OFF_H, 0x10};
        (void)::write(i2c_fd, r0, sizeof(r0));
        (void)::write(i2c_fd, r1, sizeof(r1));
        (void)::write(i2c_fd, r2, sizeof(r2));
        (void)::write(i2c_fd, r3, sizeof(r3));
    }
}
