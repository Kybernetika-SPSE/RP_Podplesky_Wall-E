#include <cerrno>
#include <cstdint>
#include <cstring>
#include <iostream>

#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "gpio_line.h"
#include "pins.h"

// Samostatná fail-safe utilita (pro systemd ExecStopPost po SIGKILL/OOM nebo ruční nouzové vypnutí):
// 1. Vytáhne ESTOP_OE (PAC.06) na HIGH (1) a přepne pin zpět na INPUT (převezme externí pull-up R2).
// 2. Pošle na PCA9685 (0x40) jednotlivé zápisy FULL OFF (0xFA..0xFD) — funguje bez ohledu na MODE1_AI.

int main() {
    bool ok = true;

    GpioOutputLine oe;
    if (oe.open(walle_pins::ESTOP_OE_LINE, "walle_estop_safe", 1)) {
        oe.setValue(1);
        oe.closeLine();  // zapíše safe_value=1 a přepne na INPUT
        std::cout << "[ESTOP-SAFE] " << walle_pins::ESTOP_OE_LINE
                  << " nastaveno na HIGH + INPUT (OE zamknuto).\n";
    } else {
        std::cerr << "[ESTOP-SAFE] VAROVÁNÍ: Nepodařilo se ovládat "
                  << walle_pins::ESTOP_OE_LINE << ".\n";
        ok = false;
    }

    const int fd = ::open(walle_pins::I2C_DEVICE, O_RDWR);
    if (fd >= 0) {
        if (::ioctl(fd, I2C_SLAVE, walle_pins::PCA9685_ADDR) == 0) {
            const std::uint8_t regs[4][2] = {
                {0xFA, 0x00},  // ALL_LED_ON_L
                {0xFB, 0x00},  // ALL_LED_ON_H
                {0xFC, 0x00},  // ALL_LED_OFF_L
                {0xFD, 0x10},  // ALL_LED_OFF_H (FULL OFF)
            };
            bool i2c_ok = true;
            for (const auto& r : regs) {
                if (::write(fd, r, 2) != 2) i2c_ok = false;
            }
            if (i2c_ok) {
                std::cout << "[ESTOP-SAFE] PCA9685 (" << walle_pins::I2C_DEVICE
                          << " @ 0x" << std::hex << static_cast<int>(walle_pins::PCA9685_ADDR)
                          << std::dec << ") všechny kanály FULL OFF.\n";
            } else {
                std::cerr << "[ESTOP-SAFE] VAROVÁNÍ: Zápis ALL_OFF na PCA9685 selhal.\n";
                ok = false;
            }
        } else {
            std::cerr << "[ESTOP-SAFE] VAROVÁNÍ: I2C_SLAVE selhal.\n";
            ok = false;
        }
        ::close(fd);
    } else {
        std::cerr << "[ESTOP-SAFE] VAROVÁNÍ: Nelze otevřít " << walle_pins::I2C_DEVICE
                  << " (" << std::strerror(errno) << ").\n";
        ok = false;
    }

    return ok ? 0 : 1;
}
