// Wi-Fi + web UI. Everything here is non-blocking: netLoop() returns immediately
// and the web server is asynchronous, so the control loop never waits on the network.
#pragma once

#include <stdint.h>
#include "settings.h"

// Live state the web page reports (owned by main.cpp).
struct Status {
  float temp;        // NAN if no valid reading
  float humidity;    // %RH, NAN if unknown
  bool relayOn;
  bool sensorFault;
  Limits limits;
};
extern Status status;

void netBegin();
void netLoop(uint32_t now);

// True once per new limits request from the web page (already validated).
bool netTakeLimits(Limits& out);
