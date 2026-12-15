#pragma once

#include <atomic>
#include <cstdint>
#include <string>

#include "pca9685.h"

class Motor {
public:
    static constexpr int PWM_MAX = 255;
    static constexpr int DEADBAND = 15;

private:
    std::string label;
    Pca9685& pca;
    std::uint8_t chL;
    std::uint8_t chR;
    bool dryRun = false;

    std::atomic<int> currentSpeed{0};  // -255..+255
    std::atomic<int> deadband{DEADBAND};
    int lastWrittenSpeed = 9999;

    void applySpeed(int speed);

public:
    Motor(std::string motor_label, Pca9685& pwm_driver, std::uint8_t lpwm_ch, std::uint8_t rpwm_ch);
    ~Motor();

    Motor(const Motor&) = delete;
    Motor& operator=(const Motor&) = delete;

    bool begin(bool dry_run = false);
    void setSpeed(int speed);  // -255 to 255
    void setDeadband(int db);
    int getDeadband() const { return deadband.load(); }
    int getSpeed() const { return currentSpeed.load(); }
    void stop();
    void shutdown();
};
