#pragma once

#include <cstdint>

// ============================================================================
// WALL-E Pinout — 1:1 podle schématu 4. Ročník/ELEKTRO/PCB_Wall-E_v.2.0/PCB.kicad_sch
// Konektor J2 (2x5 na PCB) <-> NVIDIA Jetson Orin Nano 40-pin expansion header
// ============================================================================
//
// J2 (PCB) | Jetson 40-pin | Signál ze schématu | Tegra234 / Bus | Popis
// ---------|---------------|--------------------|----------------|-----------------------------
// Pin  1   | Pin  1        | +3V3 (přes F3 PTC) | —              | Napájení 3.3 V (PCA9685, INA219, ENK)
// Pin  2   | Pin  9        | GND                | —              | Zem
// Pin  3   | Pin  3        | I2C_SDA            | /dev/i2c-7     | PCA9685 (0x40) + INA219 (0x41, A0!)
// Pin  4   | Pin  5        | I2C_SCL            | /dev/i2c-7     | PCA9685 (0x40) + INA219 (0x41, A0!)
// Pin  5   | Pin  7        | ESTOP_OE           | PAC.06         | HW E-STOP -> J19 -> PCA9685 OE (Active LOW)
// Pin  6   | Pin 25        | GND                | —              | Zem
// Pin  7   | Pin 13        | R_ENK_A (přes R3)  | PY.00          | Pravý enkodér kanál A (J17.1)
// Pin  8   | Pin 15        | R_ENK_B (přes R4)  | PN.01          | Pravý enkodér kanál B (J17.2)
// Pin  9   | Pin 23        | L_ENK_A (přes R5)  | PZ.03          | Levý enkodér kanál A (J18.1)
// Pin 10   | Pin 29        | L_ENK_B (přes R6)  | PQ.05          | Levý enkodér kanál B (J18.2)
//
// PWM kanály na PCA9685 (J20 -> J8 / J3 BTS7960):
//   CH0 (J20.1) -> L_LPWM (J8.7, levý motor)
//   CH1 (J20.2) -> L_RPWM (J8.8, levý motor)
//   CH2 (J20.3) -> R_LPWM (J3.7, pravý motor)
//   CH3 (J20.4) -> R_RPWM (J3.8, pravý motor)
//
// Měření napětí baterie INA219 (J27 na B.Cu):
//   Sdílí stejnou I2C sběrnici /dev/i2c-7 (Pin 3 SDA, Pin 5 SCL) — nevyžaduje
//   žádný extra GPIO pin na Jetsonu!
//   POVINNÉ NA HW: na modulu INA219 propájet plošku A0 -> adresa 0x41
//   (jinak nastane kolize s PCA9685 na 0x40!).
// ============================================================================

namespace walle_pins {

// I2C sběrnice (Pin 3 = SDA, Pin 5 = SCL na Jetson Orin Nano 40-pin)
inline constexpr const char* I2C_DEVICE = "/dev/i2c-7";

// PCA9685 (12-bit HW PWM pro BTS7960) — výchozí adresa bez propojek
inline constexpr std::uint8_t PCA9685_ADDR = 0x40;
inline constexpr int PCA9685_PWM_FREQ_HZ = 1000;

// INA219 (měření napětí 3S LiPo na J27.5 = Vin-) — NUTNO propájet A0 na modulu!
inline constexpr std::uint8_t INA219_ADDR = 0x41;
inline constexpr float LIPO_3S_WARN_V = 10.50f;  // 3.50 V / článek
inline constexpr float LIPO_3S_CRIT_V = 9.90f;   // 3.30 V / článek (okamžitě nabít)

// Mechanika pohonu pro výpočet RPM a ujeté dráhy (Pololu 37D / JGB37 100:1, 64 CPR enkodér):
// Při čtení obou hran kanálu A = 32 tiků/ot. motoru × 100:1 = 3200 tiků na 1 otáčku výstupní hřídele.
inline constexpr float ENCODER_COUNTS_PER_OUT_REV = 3200.0f;
inline constexpr float TRACK_WHEEL_DIAMETER_M = 0.064f;  // Průměr hnacího kola pásu v metrech (upravit dle měření)
inline constexpr float MOTOR_MAX_RPM_DEFAULT = 95.0f;    // Jmenovité max. otáčky výstupní hřídele pod zátěží (12V 100:1)

// HW + SW E-STOP (Active LOW na PCA9685 OE: 0 = povoleno, 1 = zastaveno)
inline constexpr const char* ESTOP_OE_LINE = "PAC.06";  // J2 Pin 5 / Jetson Pin 7

// Kanály PCA9685 (J20)
inline constexpr std::uint8_t LEFT_LPWM_CH  = 0;  // J20.1 -> J8.7 (L_LPWM)
inline constexpr std::uint8_t LEFT_RPWM_CH  = 1;  // J20.2 -> J8.8 (L_RPWM)
inline constexpr std::uint8_t RIGHT_LPWM_CH = 2;  // J20.3 -> J3.7 (R_LPWM)
inline constexpr std::uint8_t RIGHT_RPWM_CH = 3;  // J20.4 -> J3.8 (R_RPWM)

// Levý enkodér (J18 -> R5/R6 -> J2.9/10)
inline constexpr const char* LEFT_ENC_A_LINE = "PZ.03";  // Jetson Pin 23 (L_ENK_A)
inline constexpr const char* LEFT_ENC_B_LINE = "PQ.05";  // Jetson Pin 29 (L_ENK_B)

// Pravý enkodér (J17 -> R3/R4 -> J2.7/8)
inline constexpr const char* RIGHT_ENC_A_LINE = "PY.00"; // Jetson Pin 13 (R_ENK_A)
inline constexpr const char* RIGHT_ENC_B_LINE = "PN.01"; // Jetson Pin 15 (R_ENK_B)

}  // namespace walle_pins
