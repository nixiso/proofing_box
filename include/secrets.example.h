// Template for secrets.h. Copy to include/secrets.h and fill in.
// secrets.h is gitignored; this file is committed.
#pragma once

// Home Wi-Fi the unit joins. Leave WIFI_SSID empty to run access-point only.
#define WIFI_SSID     "your-wifi"
#define WIFI_PASSWORD "your-password"

// Fallback access point, started when the home Wi-Fi can't be reached.
// Password must be at least 8 characters (or "" for an open network).
#define AP_SSID       "ProofingBox"
#define AP_PASSWORD   "proofbox"
