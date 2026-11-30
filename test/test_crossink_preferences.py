"""Check preference import with and without experimental automatic backups."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
program = r'''
#include <cassert>
#include <string>
#include <string_view>
#include <tuple>
#include <ArduinoJson.h>
#include "personalization/CrossInkPreferencesImport.h"
int main() {

  for (unsigned raw=0; raw<256; ++raw) {
    JsonDocument old,next; old["forceParagraphIndents"]=raw;next["keep"]=42;
    assert(crossinkimport::stagePreferences(old.as<JsonVariantConst>(),next,false)==(raw<=1));
    assert(raw<=1 ? next["paragraphIndentMode"]==raw+1 : next["paragraphIndentMode"].isUnbound());
    assert(next["keep"]==42);
    assert(!crossinkimport::stagePreferences(old.as<JsonVariantConst>(),next,true));
    next["paragraphIndentMode"]=nullptr;
    assert(!crossinkimport::stagePreferences(old.as<JsonVariantConst>(),next,false));
    assert(next["paragraphIndentMode"].isNull());
    assert(crossinkimport::stagePreferences(old.as<JsonVariantConst>(),next,true)==(raw<=1));
  }
  for(const char* invalid:{"null","true","0.0","-1","256","\"0\"","[]","{}"}) {
    JsonDocument old,next;
    assert(!deserializeJson(old,std::string("{\"forceParagraphIndents\":")+invalid+"}"));
    next["paragraphIndentMode"]=0;
    assert(!crossinkimport::stagePreferences(old.as<JsonVariantConst>(),next,true));
    assert(next["paragraphIndentMode"]==0);
  }

  for (const auto field : {std::tuple{"readerDarkMode","screenInverted",1},
                           std::tuple{"sleepTimeout","sleepTimeoutMinutes",4}}) {
    const auto [legacyKey,nativeKey,high] = field;
    constexpr int minutes[] = {1,5,10,15,30};
    for (int value=0; value<=high; ++value) {
      JsonDocument old,next; old[legacyKey]=value; next.to<JsonObject>();
      const int expected = high == 4 ? minutes[value] : value;
      std::string source;serializeJson(old,source);
      assert(crossinkimport::stagePreferences(old.as<JsonVariantConst>(),next,false));
      assert(next[nativeKey] == expected && next[legacyKey].isUnbound());
      assert(!crossinkimport::stagePreferences(old.as<JsonVariantConst>(),next,true));
      next[nativeKey]=nullptr;
      assert(!crossinkimport::stagePreferences(old.as<JsonVariantConst>(),next,false));
      assert(next[nativeKey].isNull());
      assert(crossinkimport::stagePreferences(old.as<JsonVariantConst>(),next,true));
      assert(next[nativeKey] == expected);
      std::string after;serializeJson(old,after);assert(after==source);
      const int modern = high == 4 ? 12 : 1-value;
      old[nativeKey]=modern;
      assert(crossinkimport::stagePreferences(old.as<JsonVariantConst>(),next,true));
      assert(next[nativeKey] == modern);
    }
    for (const char* invalid : {"-1","256","1.0","true","null","\"1\"","[]","{}"}) {
      JsonDocument old,next;
      assert(!deserializeJson(old,std::string("{\"")+legacyKey+"\":"+invalid+"}"));
      next[nativeKey]=7;
      assert(!crossinkimport::stagePreferences(old.as<JsonVariantConst>(),next,true));
      assert(next[nativeKey] == 7);
      assert(!deserializeJson(old,std::string("{\"")+nativeKey+"\":"+invalid+",\""+legacyKey+"\":0}"));
      assert(!crossinkimport::stagePreferences(old.as<JsonVariantConst>(),next,true));
      assert(next[nativeKey] == 7);
    }
    JsonDocument old,next;old[legacyKey]=high+1;next.to<JsonObject>();
    assert(!crossinkimport::stagePreferences(old.as<JsonVariantConst>(),next,true));
    assert(next[nativeKey].isUnbound());
  }

  for (unsigned value = 0; value < 256; ++value) {
    JsonDocument old, next;
    old["screenMargin"] = value;
    next["unrelated"] = 42;
    std::string source; serializeJson(old, source);
    const bool supported = value >= 5 && value <= 150;
    assert(crossinkimport::stagePreferences(old.as<JsonVariantConst>(), next, false) == supported);
    for (const char* key : {"screenMarginHorizontal", "screenMarginVertical"}) {
      assert(supported ? next[key] == value : next[key].isUnbound());
    }
    assert(next["screenMargin"].isUnbound() && next["unrelated"] == 42);
    assert(!crossinkimport::stagePreferences(old.as<JsonVariantConst>(), next, false));
    std::string after; serializeJson(old, after); assert(after == source);
  }
  for (const char* key : {"screenMarginHorizontal", "screenMarginVertical"}) {
    const char* other = std::string_view(key) == "screenMarginHorizontal" ? "screenMarginVertical" : "screenMarginHorizontal";
    for (const char* invalid : {"-1", "4", "151", "256", "1.0", "true", "null", "\"25\"", "[]", "{}"}) {
      JsonDocument old, next, bad;
      old["screenMargin"] = 25;
      assert(!deserializeJson(bad, invalid));
      old[key] = bad.as<JsonVariantConst>();
      next.to<JsonObject>();
      assert(crossinkimport::stagePreferences(old.as<JsonVariantConst>(), next, false));
      assert(next[key].isUnbound() && next[other] == 25);
    }
    for (const char* current : {R"({"screenMargin":12})", R"({"screenMargin":null})"}) {
      JsonDocument old, next;
      old["screenMargin"] = 25;
      assert(!deserializeJson(next, current));
      assert(!crossinkimport::stagePreferences(old.as<JsonVariantConst>(), next, false));
      assert(next[key].isUnbound() && next[other].isUnbound());
      assert(crossinkimport::stagePreferences(old.as<JsonVariantConst>(), next, true));
      assert(next[key] == 25 && next[other] == 25);
    }
    JsonDocument old, next;
    old["screenMargin"] = 25;
    old[key] = 30;
    next[key] = nullptr;
    assert(crossinkimport::stagePreferences(old.as<JsonVariantConst>(), next, false));
    assert(next[key].isNull() && next[other] == 25);
    assert(crossinkimport::stagePreferences(old.as<JsonVariantConst>(), next, true));
    assert(next[key] == 30 && next[other] == 25);
  }
  for (const char* invalid : {"-1", "256", "1.0", "true", "null", "\"25\"", "[]", "{}"}) {
    JsonDocument old, next;
    assert(!deserializeJson(old, std::string("{\"screenMargin\":") + invalid + "}"));
    next.to<JsonObject>();
    assert(!crossinkimport::stagePreferences(old.as<JsonVariantConst>(), next, true));
    assert(next.size() == 0);
  }
  for (const auto& name : {std::string("Literata"), std::string("Font Name"), std::string("caf\xc3\xa9"), std::string(31, 'a')}) {
    JsonDocument old, next;
    old["sdFontFamilyName"] = name;
    old["fontSize"] = 21;
    next.to<JsonObject>();
    assert(crossinkimport::stagePreferences(old.as<JsonVariantConst>(), next, false));
    assert(next["sdFontFamilyName"] == name && next["fontSize"] == 21);
    assert(!crossinkimport::stagePreferences(old.as<JsonVariantConst>(), next, false));
    next["fontSize"] = 18;
    assert(!crossinkimport::stagePreferences(old.as<JsonVariantConst>(), next, false));
    assert(next["fontSize"] == 18);
    assert(crossinkimport::stagePreferences(old.as<JsonVariantConst>(), next, true));
    assert(next["fontSize"] == 21);
  }
  for (const auto& name : {std::string(""), std::string(32, 'a'), std::string(".hidden"), std::string("bad/name"),
                           std::string("bad\\name"), std::string("bad\nname"), std::string("Font\0Other", 10),
                           std::string("\xc0\xaf"), std::string("\xed\xa0\x80"), std::string("\xe2\x82")}) {
    JsonDocument old, next;
    old["sdFontFamilyName"] = name;
    old["fontSize"] = 21;
    next.to<JsonObject>();
    assert(!crossinkimport::stagePreferences(old.as<JsonVariantConst>(), next, true));
    assert(next["sdFontFamilyName"].isUnbound() && next["fontSize"].isUnbound());
  }
  for (const char* target : {R"({"sdFontFamilyName":"Other","fontSize":18})",
                             R"({"fontFamily":2,"fontSize":18})",
                             R"({"sdFontFamilyName":"","fontSize":18})"}) {
    JsonDocument old, next;
    old["sdFontFamilyName"] = "Literata";
    old["fontSize"] = 21;
    assert(!deserializeJson(next, target));
    assert(!crossinkimport::stagePreferences(old.as<JsonVariantConst>(), next, false));
    assert(next["fontSize"] == 18);
    assert(crossinkimport::stagePreferences(old.as<JsonVariantConst>(), next, true));
    assert(next["sdFontFamilyName"] == "Literata" && next["fontSize"] == 21);
  }
  for (int size : {0, 3, 7, 256}) {
    JsonDocument old, next;
    old["sdFontFamilyName"] = "Literata";
    old["fontSize"] = size;
    next.to<JsonObject>();
    assert(crossinkimport::stagePreferences(old.as<JsonVariantConst>(), next, false));
    assert(next["sdFontFamilyName"] == "Literata" && next["fontSize"].isUnbound());
  }
  for (const auto& field : {std::tuple{"refreshFrequency",0,5}, {"screenInverted",0,1}, {"clockFormat",0,1}, {"dateFormat",0,8}, {"dateSeparator",0,2}, {"tapToHideStatusBar",0,1}, {"statusBarTextSize",0,2},
                            {"hideBatteryPercentage",0,2}, {"sleepTimeoutMinutes",1,31},
                            {"indexingMethod",0,1}, {"fadingFix",0,1}, {"ruledLines",0,3}, {"textDarkness",0,2},
                            {"pwrBtnFootnoteBack",0,1}, {"frontlightRestoreOnWake",0,1}}) {
    const auto [key, low, high] = field;
    for (int value : {low,high}) {
      JsonDocument old,next; old[key]=value;next.to<JsonObject>();
      assert(crossinkimport::stagePreferences(old.as<JsonVariantConst>(),next,false));
      assert(next[key]==value);
      next[key]=low;old[key]=high;
      assert(!crossinkimport::stagePreferences(old.as<JsonVariantConst>(),next,false));
      assert(next[key]==low);
      assert(crossinkimport::stagePreferences(old.as<JsonVariantConst>(),next,true));
      assert(next[key]==high);
    }
    for(int value : {low-1,high+1}) {
      JsonDocument old,next;old[key]=value;next.to<JsonObject>();
      assert(!crossinkimport::stagePreferences(old.as<JsonVariantConst>(),next,true));
      assert(next[key].isUnbound());
    }
    JsonDocument old,next;old[key]=true;next.to<JsonObject>();
    assert(!crossinkimport::stagePreferences(old.as<JsonVariantConst>(),next,true));
  }
  JsonDocument source, target;
  assert(!deserializeJson(source, R"({"uiScale":1,"trackReadingStats":0,"readingIdleTimeThresholdUnits":60,"autoBackupStats":1})"));
  target.to<JsonObject>();
  assert(crossinkimport::stagePreferences(source.as<JsonVariantConst>(), target, true));
  assert(target["uiScale"] == 1 && target["trackReadingStats"] == 0);
  assert(target["readingIdleTimeThresholdUnits"] == 60);
#ifdef CROSSPOINT_EXPERIMENTAL_STATS_BACKUP
  assert(target["autoBackupStats"] == 1);
#else
  assert(target["autoBackupStats"].isUnbound());
#endif
  source["uiScale"] = true; source["trackReadingStats"] = 3; source["readingIdleTimeThresholdUnits"] = 61;
  source.remove("autoBackupStats");
  assert(!crossinkimport::stagePreferences(source.as<JsonVariantConst>(), target, true));
  assert(target["uiScale"] == 1 && target["readingIdleTimeThresholdUnits"] == 60);
  for (const auto& pair : {std::pair{0,0}, {1,1}, {2,2}, {3,3}, {4,5}, {5,4}, {7,9}, {8,12}, {9,6}, {10,12}, {11,13}}) {
    JsonDocument old, next;
    old["sleepScreen"] = pair.first;
    next.to<JsonObject>();
    assert(crossinkimport::stagePreferences(old.as<JsonVariantConst>(), next, false));
    assert(next["sleepScreen"] == pair.second);
    assert(!crossinkimport::stagePreferences(old.as<JsonVariantConst>(), next, false));
  }
  for (int unsupported : {255}) {
    JsonDocument old, next;
    old["sleepScreen"] = unsupported;
    next.to<JsonObject>();
    assert(!crossinkimport::stagePreferences(old.as<JsonVariantConst>(), next, true));
    assert(next["sleepScreen"].isUnbound());
  }
  {
    JsonDocument old, next;
    for (const auto pair : {std::pair{6,14},std::pair{12,15}}) {
    old["sleepScreen"] = pair.first;
    next.clear();next.to<JsonObject>();
#ifdef CROSSPOINT_EXPERIMENTAL_PAGE_OVERLAY
    assert(crossinkimport::stagePreferences(old.as<JsonVariantConst>(), next, true));
    assert(next["sleepScreen"] == pair.second);
#else
    assert(!crossinkimport::stagePreferences(old.as<JsonVariantConst>(), next, true));
    assert(next["sleepScreen"].isUnbound());
#endif
    }
  }
  JsonDocument sleepSource, sleepTarget;
  assert(!deserializeJson(sleepSource, R"({"sleepScreen":4,"sleepScreenCoverMode":1,"sleepScreenCoverFilter":2,"quickResumeSleepScreen":1})"));
  assert(!deserializeJson(sleepTarget, R"({"sleepScreen":1,"sleepScreenCoverMode":0})"));
  assert(crossinkimport::stagePreferences(sleepSource.as<JsonVariantConst>(), sleepTarget, false));
  assert(sleepTarget["sleepScreen"] == 1 && sleepTarget["sleepScreenCoverMode"] == 0);
  assert(sleepTarget["sleepScreenCoverFilter"] == 2 && sleepTarget["quickResumeSleepScreen"] == 1);
  assert(crossinkimport::stagePreferences(sleepSource.as<JsonVariantConst>(), sleepTarget, true));
  assert(sleepTarget["sleepScreen"] == 5 && sleepTarget["sleepScreenCoverMode"] == 1);
  sleepSource["sleepScreen"] = 255;
  sleepSource["sleepScreenCoverMode"] = 2;
  sleepSource["sleepScreenCoverFilter"] = 3;
  sleepSource["quickResumeSleepScreen"] = true;
  assert(!crossinkimport::stagePreferences(sleepSource.as<JsonVariantConst>(), sleepTarget, true));
  assert(sleepTarget["sleepScreen"] == 5 && sleepTarget["sleepScreenCoverMode"] == 1);
  assert(sleepTarget["sleepScreenCoverFilter"] == 2 && sleepTarget["quickResumeSleepScreen"] == 1);
}
'''
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory)
    (path / 'test.cpp').write_text(program)
    for flag in ([], ['-DCROSSPOINT_EXPERIMENTAL_STATS_BACKUP=1'], ['-DCROSSPOINT_EXPERIMENTAL_PAGE_OVERLAY=1']):
        subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++20', *flag,
                        *shlex.split(os.environ.get('CXXFLAGS', '')), '-I', str(root / 'src'),
                        '-I', str(root / '.pio/libdeps/x4pro/ArduinoJson/src'),
                        str(path / 'test.cpp'), '-o', str(path / 'test')], check=True)
        subprocess.run([str(path / 'test')], check=True)
print('CrossInk preference values and backup build gate passed')
