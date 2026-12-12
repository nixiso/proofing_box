// Temperature limits, persisted in flash (EEPROM emulation).
#pragma once

struct Limits {
  float on;    // relay ON  when temp <= on  (lower limit)
  float off;   // relay OFF when temp >= off (upper limit)
};

constexpr Limits DEFAULT_LIMITS = {26.0f, 28.0f};
constexpr float LIMIT_MIN = 5.0f;    // sane range for a proofing box
constexpr float LIMIT_MAX = 45.0f;
constexpr float MIN_GAP   = 0.5f;    // smallest allowed hysteresis band

// nullptr if valid, otherwise a short reason.
const char* validateLimits(const Limits& l);

// Stored limits, or DEFAULT_LIMITS if nothing valid is stored.
Limits loadLimits();

// Writes only if different from what is stored. Call from loop(), not from a web callback.
void saveLimits(const Limits& l);
