#include <gtest/gtest.h>

#include "activities/reader/EpubTimingReport.h"
#include "util/TimingReportFile.h"

TEST(TimingReportFile, WritesFirmwareAndSamplesWithoutOverwritingAnEarlierReport) {
  fake::files.clear();
  fake::directories.clear();
  HalStorage storage;
  epubtiming::Measurements samples{};
  samples.text = {22, 47, 5};
  char json[512], path[48]{};
  const auto bytes = epubtiming::formatMeasurements(samples, json, "test-reader");
  ASSERT_GT(bytes, 0u);
  ASSERT_TRUE(epubtiming::writeReportFile(storage, json, bytes, 1, path));
  EXPECT_STREQ(path, "/zDev/timings-1.json");
  const auto data = fake::files.at(path)->bytes;
  JsonDocument saved;
  ASSERT_FALSE(deserializeJson(saved, data.data(), data.size()));
  EXPECT_STREQ(saved["firmware"], "test-reader");
  EXPECT_EQ(saved["text"]["medianMs"], 22);
  EXPECT_EQ(saved["text"]["count"], 5);
  ASSERT_TRUE(epubtiming::writeReportFile(storage, "{}", 2, 1, path));
  EXPECT_STREQ(path, "/zDev/timings-2.json");
  EXPECT_EQ(data, fake::files.at("/zDev/timings-1.json")->bytes);
}

TEST(TimingReportFile, FailedReadbackOrPublishDoesNotExposeAFinalReport) {
  fake::files.clear();
  fake::directories.clear();
  HalStorage storage;
  char path[48]{};
  fake::failRead = true;
  EXPECT_FALSE(epubtiming::writeReportFile(storage, "{}", 2, 8, path));
  fake::failRead = false;
  EXPECT_EQ(storage.lookupPath("/zDev/timings-8.json"), HalStorage::PathStatus::Missing);
  fake::failRename = true;
  EXPECT_FALSE(epubtiming::writeReportFile(storage, "{}", 2, 8, path));
  fake::failRename = false;
  EXPECT_EQ(storage.lookupPath("/zDev/timings-9.json"), HalStorage::PathStatus::Missing);
  EXPECT_STREQ(path, "");
}
