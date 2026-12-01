#pragma once
#include <ArduinoJson.h>

#include "EpubRenderTiming.h"

namespace epubtiming {
struct Measurements {
  bool recording;
  Summary text, illustrated, indexing;
  std::optional<ClipSave> clipSave;
  std::optional<ProgressSave> progressSave;
};
// Capture under the existing render lock. JSON formatting and SD I/O can then run outside it.
inline Measurements captureMeasurements() {
  return {recorder.isRecording(),
          recorder.summarize(PageKind::Text),
          recorder.summarize(PageKind::Illustrated),
          recorder.summarize(PageKind::Indexing),
          recorder.lastClipSave(),
          recorder.lastProgressSave()};
}

template <size_t N>
size_t formatMeasurements(const Measurements& samples, char (&body)[N], const char* firmware = nullptr) {
  JsonDocument response;
  response["recording"] = samples.recording;
  const auto addSummary = [&](const char* name, const Summary& summary) {
    auto group = response[name].to<JsonObject>();
    group["count"] = summary.count;
    if (summary.count) {
      group["medianMs"] = summary.medianMs;
      group["maxMs"] = summary.maxMs;
    }
  };
  addSummary("text", samples.text);
  addSummary("illustrated", samples.illustrated);
  addSummary("indexing", samples.indexing);
  if (samples.clipSave) {
    auto group = response["lastClipSave"].to<JsonObject>();
    group["storeMs"] = samples.clipSave->storeMs;
    group["exportMs"] = samples.clipSave->exportMs;
  }
  if (samples.progressSave) {
    auto group = response["lastProgressSave"].to<JsonObject>();
    group["elapsedMs"] = samples.progressSave->elapsedMs;
    group["saved"] = samples.progressSave->saved;
  }
  if (firmware) response["firmware"] = firmware;
  if (response.overflowed()) return 0;
  const auto count = serializeJson(response, body, N);
  return count < N ? count : 0;
}
}  // namespace epubtiming
