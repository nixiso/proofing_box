#include "settings.h"

#include <Arduino.h>
#include <EEPROM.h>

namespace {

constexpr uint32_t MAGIC = 0x50524F31;  // "PRO1" - bump if the layout changes

struct Stored {
  uint32_t magic;
  Limits limits;
  uint32_t check;
};

uint32_t checksum(const Stored& s) {
  const uint8_t* p = reinterpret_cast<const uint8_t*>(&s);
  uint32_t h = 2166136261u;                          // FNV-1a over everything but `check`
  for (size_t i = 0; i < offsetof(Stored, check); i++) h = (h ^ p[i]) * 16777619u;
  return h;
}

}  // namespace

const char* validateLimits(const Limits& l) {
  if (!isfinite(l.on) || !isfinite(l.off)) return "not a number";
  if (l.on < LIMIT_MIN || l.off > LIMIT_MAX) return "outside 5-45 C";
  if (l.off - l.on < MIN_GAP) return "upper must be at least 0.5 C above lower";
  return nullptr;
}

Limits loadLimits() {
  EEPROM.begin(sizeof(Stored));
  Stored s;
  EEPROM.get(0, s);
  if (s.magic != MAGIC || s.check != checksum(s) || validateLimits(s.limits)) {
    return DEFAULT_LIMITS;
  }
  return s.limits;
}

void saveLimits(const Limits& l) {
  Stored s;
  EEPROM.get(0, s);
  if (s.magic == MAGIC && s.limits.on == l.on && s.limits.off == l.off) return;
  s = {MAGIC, l, 0};
  s.check = checksum(s);
  EEPROM.put(0, s);
  EEPROM.commit();
}
