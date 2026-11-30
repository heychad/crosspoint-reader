"""Exercise the real reader-bar renderer with a recording display."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
source = (root / 'src/personalization/ReaderBarRenderer.cpp').read_text()
source = '\n'.join(line for line in source.splitlines() if not line.startswith('#include'))
code = r'''
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>
#include "personalization/ReaderBarRenderer.h"

constexpr int SMALL_FONT_ID = 1, UI_10_FONT_ID = 2, UI_12_FONT_ID = 3;
struct Rect { int x, y, width, height; };
struct Board { int cornerRadius = 0, bottomCornerRadius = 0; };
namespace BoardConfig { inline Board ACTIVE; }
struct CrossPointSettings { static constexpr int HIDE_NEVER = 0; int hideBatteryPercentage = 0, clockFormat = 0, statusBarTextSize = 0; };
CrossPointSettings SETTINGS;
struct Clock { void formatTime(char* out, size_t, bool) { std::strcpy(out, "12:00"); }
               bool localTime(std::tm&) { return false; } } halClock;
bool formatDisplayDate(char* text, size_t) { text[0] = 0; return false; }
struct Power { int getBatteryPercentage() { return 75; } } powerManager;
struct Metrics { int statusBarVerticalMargin = 19, progressBarMarginTop = 1, statusBarHorizontalMargin = 5;
                 int batteryWidth = 16, batteryHeight = 8; };
struct UITheme { Metrics metrics; static UITheme& getInstance() { static UITheme theme; return theme; }
                 const Metrics& getMetrics() const { return metrics; } };
struct GfxRenderer {
  int width = 480, height = 800, top = 9, right = 7, bottom = 3, left = 7;
  mutable std::vector<Rect> fills;
  mutable std::vector<Rect> batteries;
  mutable std::vector<bool> batteryPercents;
  mutable std::vector<Rect> text;
  mutable std::vector<int> textFonts, batteryFonts;
  mutable std::vector<std::string> textValues;
  void getOrientedViewableTRBL(int* t, int* r, int* b, int* l) const { *t=top; *r=right; *b=bottom; *l=left; }
  int getScreenWidth() const { return width; }
  int getScreenHeight() const { return height; }
  int getLineHeight(int font) const { return font==UI_12_FONT_ID?25:font==UI_10_FONT_ID?18:10; }
  int getTextWidth(int font, const char* s) const { return static_cast<int>(std::strlen(s)) * (font==UI_12_FONT_ID?9:font==UI_10_FONT_ID?7:5); }
  void drawRect(int, int, int, int) const {}
  void drawLine(int, int, int, int) const {}
  void drawText(int font, int x, int y, const char* s) const { text.push_back({x,y,getTextWidth(font,s),getLineHeight(font)}); textValues.emplace_back(s);textFonts.push_back(font); }
  void fillRect(int x, int y, int w, int h, bool) const { fills.push_back({x,y,w,h}); }
};
struct Gui { void drawBatteryLeft(GfxRenderer& screen, Rect rect, bool percent, int font) {screen.batteries.push_back(rect);screen.batteryPercents.push_back(percent);screen.batteryFonts.push_back(font);} } GUI;
size_t utf8SafeTruncateBuffer(const char*, size_t n) { return n; }
''' + source + r'''

int main() {
  ReaderBar top; top.progress = 0; top.thickness = 0;
  GfxRenderer screen;
  readerbars::draw(screen,top,ReaderBarPosition::Top,41,57,122,false,"","",false);
  assert(screen.fills.size()==1);
  const auto first=screen.fills[0];
  // Progress reaches the screen edge and the top bar moves up one more pixel.
  assert(first.x==0 && first.y==5 && first.width==196 && first.height==2);
  screen.fills.clear();
  readerbars::draw(screen,top,ReaderBarPosition::Top,0,0,0,false,"","",false);
  assert(screen.fills.empty());  // No visible unfilled track.
  readerbars::draw(screen,top,ReaderBarPosition::Top,100,0,0,false,"","",false);
  assert(screen.fills.size()==1 && screen.fills[0].x==0 && screen.fills[0].width==480);

  ReaderBar bottom; bottom.progress=1; bottom.thickness=1; bottom.slots[0]=ReaderBarItem::ChapterPages;
  screen.fills.clear();
  readerbars::draw(screen,bottom,ReaderBarPosition::Bottom,41,57,122,false,"","",false);
  assert(screen.fills.size()==1);
  assert(screen.fills[0].x==0 && screen.fills[0].y==793 && screen.fills[0].width==224 && screen.fills[0].height==4);

  // The top adjustment cannot move drawing above the framebuffer.
  screen.top=0; screen.fills.clear();
  readerbars::draw(screen,top,ReaderBarPosition::Top,100,0,0,false,"","",false);
  assert(screen.fills.size()==1 && screen.fills[0].y>=0);
  // Text remains in the reserved lane rather than changing page layout.
  top.slots[0]=ReaderBarItem::ChapterPages; top.slots[3]=ReaderBarItem::BookTitle; screen.top=9; screen.text.clear();
  readerbars::draw(screen,top,ReaderBarPosition::Top,41,0,0,false,"Book","",false);
  assert(screen.text.size()==2 && screen.text[0].x==8);
  assert(screen.text[0].y>=0 && screen.text[0].y+screen.text[0].height<=9+24);

  ReaderBar stable; stable.slots[3]=ReaderBarItem::StablePages;
  screen.textValues.clear();
  readerbars::draw(screen,stable,ReaderBarPosition::Top,41,1,12,false,"","",false,nullptr,nullptr,nullptr,nullptr,37,200);
  assert(screen.textValues.size()==1 && screen.textValues[0]=="37/200");
  screen.textValues.clear();
  readerbars::draw(screen,stable,ReaderBarPosition::Top,41,1,12,false,"","",false);
  assert(screen.textValues.empty());

  // The duration slot renders its value; an unavailable estimate uses a dash.
  ReaderBar times; times.slots[0]=ReaderBarItem::TimeLeftBook;
  screen.textValues.clear();
  readerbars::draw(screen,times,ReaderBarPosition::Top,0,0,0,false,"","",false,nullptr,"~2h 5 min");
  assert(screen.textValues.size()==1 && screen.textValues[0]=="~2h 5 min");
  screen.textValues.clear();
  readerbars::draw(screen,times,ReaderBarPosition::Top,0,0,0,false,"","",false);
  assert(screen.textValues.size()==1 && screen.textValues[0]=="-");

#if defined(CROSSPOINT_EXPERIMENTAL_CHAPTER_TIME)
  screen.textValues.clear();
  ReaderBar chapter;chapter.slots[ReaderBar::CENTER]=ReaderBarItem::TimeLeftChapter;
  readerbars::draw(screen,chapter,ReaderBarPosition::Top,0,0,0,false,"","",false,nullptr,nullptr,nullptr,"~12 min");
  assert(screen.textValues.size()==1 && screen.textValues[0]=="~12 min");
  screen.textValues.clear();
  readerbars::draw(screen,chapter,ReaderBarPosition::Top,0,0,0,false,"","",false);
  assert(screen.textValues.size()==1 && screen.textValues[0]=="-");
#endif

  // A hidden bar reserves no lane, even for transient titles, and paints nothing.
  ReaderBar hidden; hidden.hidden=true;hidden.progress=0;hidden.slots[0]=ReaderBarItem::BookTitle;
  GfxRenderer blank;
  assert(readerbars::height(blank,hidden,true)==0);
  readerbars::draw(blank,hidden,ReaderBarPosition::Top,50,2,4,false,"Book","",true,"Notice");
  assert(blank.fills.empty() && blank.text.empty() && blank.batteries.empty());
  for (auto style : {ReaderBarBatteryStyle::IconAndPercent,ReaderBarBatteryStyle::IconOnly,ReaderBarBatteryStyle::PercentOnly}) {
    ReaderBar battery;battery.batteryStyle=style;battery.centered=true;battery.slots[3]=ReaderBarItem::Battery;
    GfxRenderer value;SETTINGS.hideBatteryPercentage=2;
    readerbars::draw(value,battery,ReaderBarPosition::Top,0,0,0,false,"","",false);
    if(style==ReaderBarBatteryStyle::PercentOnly) {
      assert(value.batteries.empty() && value.textValues.size()==1 && value.textValues[0]=="75%");
    } else {
      assert(value.batteries.size()==1 && value.batteryPercents[0]==(style==ReaderBarBatteryStyle::IconAndPercent));
    }
  }
  SETTINGS.hideBatteryPercentage=0;
  ReaderBar percentage;percentage.slots[0]=ReaderBarItem::ChapterPercent;percentage.percentageDecimals=1;
  GfxRenderer value;
  readerbars::draw(value,percentage,ReaderBarPosition::Top,1,2,8,false,"","",false);
  assert(value.textValues.size()==1 && value.textValues[0]=="25.0%");
  value.textValues.clear();
  readerbars::draw(value,percentage,ReaderBarPosition::Top,99,0,0,false,"","",false);
  assert(value.textValues.size()==1 && value.textValues[0]=="-");
  ReaderBar centered;centered.centered=true;centered.separator=ReaderBarSeparator::Pipe;
  centered.slots[0]=ReaderBarItem::Clock;centered.slots[3]=ReaderBarItem::BookTitle;
  GfxRenderer group;
  readerbars::draw(group,centered,ReaderBarPosition::Top,0,0,0,false,"Book","",false);
  assert(group.textValues.size()==3 && group.textValues[0]=="|");
  assert(group.text[1].x==209 && group.text[0].x==240 && group.text[2].x==251);


  for(int size:{0,1,2}) for(bool centeredValue:{false,true}) for(int width:{80,480,800})
  for(bool lower:{false,true}) for(const auto inset:{std::array<int,4>{9,7,3,7},std::array<int,4>{3,7,9,7},
                                                     std::array<int,4>{7,9,7,3},std::array<int,4>{7,3,7,9}}) {
    SETTINGS.statusBarTextSize=size;
    const int font=size==0?SMALL_FONT_ID:size==1?UI_10_FONT_ID:UI_12_FONT_ID;
    GfxRenderer scaled;scaled.width=width;scaled.height=width==800?480:800;
    scaled.top=inset[0];scaled.right=inset[1];scaled.bottom=inset[2];scaled.left=inset[3];
    ReaderBar bar;bar.progress=0;bar.thickness=0;bar.centered=centeredValue;
    bar.slots[0]=ReaderBarItem::ChapterPages;bar.slots[3]=ReaderBarItem::BookTitle;
    bar.slots[6]=ReaderBarItem::BookPercent;
    const int expectedText=size==0?19:std::max(19,scaled.getLineHeight(font)+4);
    assert(readerbars::height(scaled,bar)==expectedText+3);
    readerbars::draw(scaled,bar,lower?ReaderBarPosition::Bottom:ReaderBarPosition::Top,42,12,100,false,"A title much too long for its slot","",true);
    for(size_t i=0;i<scaled.text.size();++i){
      assert(scaled.textFonts[i]==font);
      assert(scaled.text[i].x>=0 && scaled.text[i].x+scaled.text[i].width<=width);
      const int origin=lower?scaled.height-scaled.bottom-readerbars::height(scaled,bar):std::max(0,scaled.top-5);
      assert(scaled.text[i].y>=origin && scaled.text[i].y+scaled.text[i].height<=origin+expectedText);
    }
    GfxRenderer batteryScreen;ReaderBar battery; battery.slots[3]=ReaderBarItem::Battery;
    battery.batteryStyle=ReaderBarBatteryStyle::IconAndPercent;
    readerbars::draw(batteryScreen,battery,ReaderBarPosition::Bottom,0,0,0,false,"","",false);
    assert(batteryScreen.batteryFonts.size()==1 && batteryScreen.batteryFonts[0]==font);
    ReaderBar progressOnly;progressOnly.progress=0;progressOnly.thickness=0;
    assert(readerbars::height(scaled,progressOnly)==3);
    assert(readerbars::height(scaled,progressOnly,true)==expectedText+3);
  }
  SETTINGS.statusBarTextSize=0;
  // The viewable insets rotate with the panel, including the short upper inset.
  for (const auto insets : {std::array<int,4>{3,7,9,7}, std::array<int,4>{7,9,7,3},
                            std::array<int,4>{7,3,7,9}}) {
    GfxRenderer rotated;
    rotated.width = insets[0]==7 ? 800 : 480;
    rotated.height = insets[0]==7 ? 480 : 800;
    rotated.top=insets[0]; rotated.right=insets[1]; rotated.bottom=insets[2]; rotated.left=insets[3];
    ReaderBar line; line.progress=0; line.thickness=0;
    readerbars::draw(rotated,line,ReaderBarPosition::Top,100,0,0,false,"","",false);
    assert(rotated.fills.size()==1);
    const auto& full=rotated.fills[0];
    assert(full.x==0 && full.width==rotated.width);
    assert(full.y>=0 && full.y+full.height<=rotated.height);
  }
}
'''
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory)
    (path / 'test.cpp').write_text(code)
    subprocess.run(['c++', '-std=c++20', *shlex.split(os.environ.get('CXXFLAGS', '')), *(['-DCROSSPOINT_EXPERIMENTAL_CHAPTER_TIME=1'] if os.getenv('TEST_CHAPTER_TIME') else []), '-I', str(root / 'src'), str(path / 'test.cpp'), '-o', str(path / 'test')],
                   check=True)
    subprocess.run([str(path / 'test')], check=True)
print('Reader bar geometry checks passed')
