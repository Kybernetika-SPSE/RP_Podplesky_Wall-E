#include "motor.h"

#include <algorithm>
#include <cmath>
#include <iostream>

Motor::Motor(std::string motor_label, Pca9685& pwm_driver, std::uint8_t lpwm_ch, std::uint8_t rpwm_ch)
    : label(std::move(motor_label)),
      pca(pwm_driver),
      chL(lpwm_ch),
      chR(rpwm_ch) {}

Motor::~Motor() {
    shutdown();
}

bool Motor::begin(bool dry_run) {
    dryRun = dry_run;
    currentSpeed.store(0);
    lastWrittenSpeed = 9999;

    if (dryRun) {
        std::cout << "[MOTOR " << label << "] DRY-RUN režim (PCA9685 LPWM=CH"
                  << static_cast<int>(chL) << ", RPWM=CH" << static_cast<int>(chR) << ").\n";
        return true;
    }

    if (!pca.isReady()) {
        std::cerr << "[MOTOR " << label << "] CHYBA: PCA9685 není inicializován.\n";
        return false;
    }

    applySpeed(0);
    std::cout << "[MOTOR " << label << "] HW PWM přes PCA9685 aktivní (LPWM=CH"
              << static_cast<int>(chL) << ", RPWM=CH" << static_cast<int>(chR) << ").\n";
    return true;
}

void Motor::applySpeed(int speed) {
    if (speed == lastWrittenSpeed) return;
    lastWrittenSpeed = speed;

    if (dryRun || !pca.isReady()) return;

    if (speed == 0) {
        pca.setChannelDuty(chL, 0);
        pca.setChannelDuty(chR, 0);
        return;
    }

    const bool forward = speed > 0;
    const int mag = std::abs(speed);
    const auto duty = static_cast<std::uint16_t>(
        (mag * static_cast<int>(Pca9685::PWM_RES)) / PWM_MAX);

    const std::uint8_t active_ch = forward ? chL : chR;
    const std::uint8_t inactive_ch = forward ? chR : chL;

    // Bezpečnost BTS7960: neaktivní kanál vždy nejprve stáhnout na 0
    pca.setChannelDuty(inactive_ch, 0);
    pca.setChannelDuty(active_ch, duty);
}

void Motor::setDeadband(int db) {
    deadband.store(std::clamp(db, 0, 60));
}

void Motor::setSpeed(int speed) {
    const int clamped = std::clamp(speed, -PWM_MAX, PWM_MAX);
    const int db = deadband.load();
    const int effective = (std::abs(clamped) < db) ? 0 : clamped;
    currentSpeed.store(effective);
    applySpeed(effective);
}

void Motor::stop() {
    currentSpeed.store(0);
    applySpeed(0);
}

void Motor::shutdown() {
    currentSpeed.store(0);
    lastWrittenSpeed = 9999;
    if (!dryRun && pca.isReady()) {
        pca.setChannelDuty(chL, 0);
        pca.setChannelDuty(chR, 0);
    }
}
