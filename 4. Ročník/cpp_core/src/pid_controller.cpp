#include "pid_controller.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr float PWM_MAX_F = 255.0f;
constexpr float DERIV_LPF_ALPHA = 0.35f;
constexpr float STOP_TARGET_RPM_EPS = 1.0f;
constexpr float STOP_MEAS_RPM_EPS = 2.0f;
constexpr float SYNC_TARGET_DIFF_EPS = 1.5f;
constexpr float SYNC_MIN_TARGET_RPM = 3.0f;
constexpr float SYNC_BIAS_LIMIT_PWM = 35.0f;

// Detekce odpojeného/zaseknutého enkodéru během PID regulace
constexpr float FAULT_MIN_TARGET_RPM = 15.0f;
constexpr float FAULT_MAX_MEAS_RPM = 0.5f;
constexpr float FAULT_TIMEOUT_S = 0.80f;
}  // namespace

void TrackPid::reset() {
    integral = 0.0f;
    prev_measured = 0.0f;
    filtered_deriv = 0.0f;
    has_prev = false;
}

float TrackPid::update(float target_rpm,
                       float measured_rpm,
                       float dt,
                       const PidParams& p,
                       float sync_bias_pwm) {
    if (dt <= 1e-4f || p.max_rpm <= 1.0f) return 0.0f;

    // Čisté zastavení v nule: vypni integrátor, ať motory nepískají a nehřejí se na místě
    if (std::abs(target_rpm) < STOP_TARGET_RPM_EPS) {
        integral *= std::max(0.0f, 1.0f - 8.0f * dt);
        if (std::abs(measured_rpm) < STOP_MEAS_RPM_EPS) {
            reset();
            return 0.0f;
        }
    }

    const float error = target_rpm - measured_rpm;

    // Feed-Forward (přímý odhad PWM podle jmenovitých max. otáček motoru)
    const float u_ff = (target_rpm / p.max_rpm) * PWM_MAX_F;

    // Proporcionální člen
    const float u_p = p.kp * error;

    // Derivační člen z MĚŘENÉ rychlosti (Derivative-on-Measurement -> žádný derivative kick!)
    float u_d = 0.0f;
    if (has_prev) {
        const float raw_dmeas = (measured_rpm - prev_measured) / dt;
        filtered_deriv += (raw_dmeas - filtered_deriv) * DERIV_LPF_ALPHA;
        u_d = -p.kd * filtered_deriv;
    } else {
        filtered_deriv = 0.0f;
        has_prev = true;
    }
    prev_measured = measured_rpm;

    // Předběžný součet před integrací (pro conditional clamping anti-windup)
    const float pre_out = u_ff + u_p + integral + u_d + sync_bias_pwm;
    const bool sat_high = (pre_out >= PWM_MAX_F) && (error > 0.0f);
    const bool sat_low = (pre_out <= -PWM_MAX_F) && (error < 0.0f);

    if (!sat_high && !sat_low && p.ki > 0.0f) {
        integral = std::clamp(integral + p.ki * error * dt, -p.i_limit, p.i_limit);
    }

    const float out = u_ff + u_p + integral + u_d + sync_bias_pwm;
    return std::clamp(out, -PWM_MAX_F, PWM_MAX_F);
}

void DualTrackPidController::reset() {
    pid_l.reset();
    pid_r.reset();
    stall_timer_l = 0.0f;
    stall_timer_r = 0.0f;
    fault_l = false;
    fault_r = false;
}

DualTrackPidOutput DualTrackPidController::compute(int cmd_left_pwm,
                                                   int cmd_right_pwm,
                                                   float measured_rpm_l,
                                                   float measured_rpm_r,
                                                   float dt,
                                                   const PidParams& params,
                                                   bool enabled) {
    DualTrackPidOutput out;
    const float max_rpm = std::max(10.0f, params.max_rpm);
    out.target_rpm_l = (static_cast<float>(cmd_left_pwm) / PWM_MAX_F) * max_rpm;
    out.target_rpm_r = (static_cast<float>(cmd_right_pwm) / PWM_MAX_F) * max_rpm;

    if (!enabled) {
        reset();
        out.left_pwm = std::clamp(cmd_left_pwm, -255, 255);
        out.right_pwm = std::clamp(cmd_right_pwm, -255, 255);
        return out;
    }

    // Kontrola výpadku enkodéru (pokud cíl > 15 RPM, ale enkodér > 800 ms nehlásí žádný pohyb)
    auto check_enc = [&](float target_rpm, float meas_rpm, float& timer, bool& fault) {
        if (std::abs(target_rpm) >= FAULT_MIN_TARGET_RPM && std::abs(meas_rpm) <= FAULT_MAX_MEAS_RPM) {
            timer += dt;
            if (timer >= FAULT_TIMEOUT_S) {
                fault = true;
            }
        } else {
            timer = 0.0f;
            if (std::abs(meas_rpm) > FAULT_MAX_MEAS_RPM || std::abs(target_rpm) < STOP_TARGET_RPM_EPS) {
                fault = false;
            }
        }
    };

    check_enc(out.target_rpm_l, measured_rpm_l, stall_timer_l, fault_l);
    check_enc(out.target_rpm_r, measured_rpm_r, stall_timer_r, fault_r);

    out.encoder_fault = fault_l || fault_r;
    if (fault_l && fault_r) out.fault_side = "BOTH";
    else if (fault_l) out.fault_side = "LEFT";
    else if (fault_r) out.fault_side = "RIGHT";

    // Cross-coupling synchronizace pásů (aktivní jen při přímé jízdě a obou zdravých enkodérech)
    float sync_bias = 0.0f;
    if (!out.encoder_fault &&
        params.ksync > 0.0f &&
        std::abs(out.target_rpm_l) >= SYNC_MIN_TARGET_RPM &&
        std::abs(out.target_rpm_l - out.target_rpm_r) <= SYNC_TARGET_DIFF_EPS) {
        const float diff_rpm = measured_rpm_r - measured_rpm_l;
        sync_bias = std::clamp(params.ksync * diff_rpm, -SYNC_BIAS_LIMIT_PWM, SYNC_BIAS_LIMIT_PWM);
    }

    // Levý pás (při poruše enkodéru bezpečný Open-Loop fallback místo saturace na 100 %)
    if (fault_l) {
        pid_l.reset();
        out.left_pwm = std::clamp(cmd_left_pwm, -255, 255);
    } else {
        out.left_pwm = static_cast<int>(
            std::lround(pid_l.update(out.target_rpm_l, measured_rpm_l, dt, params, +sync_bias)));
    }

    // Pravý pás
    if (fault_r) {
        pid_r.reset();
        out.right_pwm = std::clamp(cmd_right_pwm, -255, 255);
    } else {
        out.right_pwm = static_cast<int>(
            std::lround(pid_r.update(out.target_rpm_r, measured_rpm_r, dt, params, -sync_bias)));
    }

    return out;
}
