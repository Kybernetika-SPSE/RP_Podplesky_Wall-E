#pragma once

#include <string>

struct PidParams {
    float kp = 2.20f;       // Proporcionální zesílení [PWM / RPM]
    float ki = 5.50f;       // Integrační zesílení [PWM / (RPM * s)]
    float kd = 0.05f;       // Derivační tlumení [PWM * s / RPM] (derivace z měřených RPM)
    float ksync = 1.20f;    // Synchronizace pásů při jízdě rovně [PWM / RPM]
    float max_rpm = 95.0f;  // Jmenovité max. otáčky výstupní hřídele @ PWM 255
    float i_limit = 110.0f; // Anti-windup limit integrátoru [PWM]
};

// Jednokanálový FF + PID regulátor rychlosti (RPM -> PWM -255..+255):
//  - Feed-Forward pokryje hlavní tah, PID doreguluje zátěž, tření a pokles napětí.
//  - Conditional anti-windup (zabraňuje nasycení integrátoru při zaseknutí pásu).
//  - Derivative-on-Measurement + 1. řádový dolnopropustný filtr (bez derivative kicku).
//  - Automatické nulování při zastavení.
class TrackPid {
private:
    float integral = 0.0f;
    float prev_measured = 0.0f;
    float filtered_deriv = 0.0f;
    bool has_prev = false;

public:
    void reset();
    float update(float target_rpm, float measured_rpm, float dt, const PidParams& p, float sync_bias_pwm = 0.0f);
    float getIntegral() const { return integral; }
};

struct DualTrackPidOutput {
    int left_pwm = 0;
    int right_pwm = 0;
    float target_rpm_l = 0.0f;
    float target_rpm_r = 0.0f;
    bool encoder_fault = false;
    std::string fault_side;  // "", "LEFT", "RIGHT", "BOTH"
};

// Dvoukanálový regulátor pro pásový podvozek WALL-E:
//  - Levý a pravý TrackPid + cross-coupling synchronizace (Ksync) při přímé jízdě.
//  - Encoder Fault Guard: pokud při |target_rpm| > 15 RPM enkodér >800 ms stojí,
//    bezpečně omezí PID / spadne do Open-Loop a nahlásí chybu (zabrání plnému plynu při vypadlém kabelu).
class DualTrackPidController {
private:
    TrackPid pid_l;
    TrackPid pid_r;
    float stall_timer_l = 0.0f;
    float stall_timer_r = 0.0f;
    bool fault_l = false;
    bool fault_r = false;

public:
    void reset();
    DualTrackPidOutput compute(int cmd_left_pwm,
                               int cmd_right_pwm,
                               float measured_rpm_l,
                               float measured_rpm_r,
                               float dt,
                               const PidParams& params,
                               bool enabled);
};
