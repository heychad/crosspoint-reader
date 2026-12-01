#pragma once

#include <WebServer.h>

#include "activities/RenderLock.h"
#include "activities/reader/EpubTimingReport.h"

namespace epubtiming {
inline void sendMeasurements(WebServer& server) {
  server.sendHeader("Cache-Control", "no-store");
  Measurements samples;
  {
    RenderLock lock(RenderLock::Mode::Try);
    if (!lock.ownsLock()) {
      server.sendHeader("Retry-After", "1");
      server.send(503, "application/json", R"({"error":"render_busy"})");
      return;
    }
    samples = captureMeasurements();
  }
  char body[384];
  if (!formatMeasurements(samples, body)) {
    server.send(503, "application/json", R"({"error":"measurements_unavailable"})");
    return;
  }
  server.send(200, "application/json", body);
}
}  // namespace epubtiming
