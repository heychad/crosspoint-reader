"""Render the stable-page keypad and verify the SDK touch regions on an X4 Pro."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
sdk = root / "freeink-sdk/libs/ui/FreeInkUI"
picker = (root / "src/activities/reader/EpubReaderPercentSelectionActivity.cpp").read_text()
helpers = (root / "src/components/UiAppHelpers.h").read_text()
footer = helpers[helpers.index("template <typename Screen>\ninline void addDialogCancelOk"):].split("\n}", 1)[0] + "\n}"
keypad = picker[picker.index("void EpubReaderPercentSelectionActivity::buildPageKeypad"):].split("\n}", 1)[0] + "\n}"
harness = r"""
#include <FreeInkApp.h>
#include <components/keyboard/key-grid.h>
#include <algorithm>
#include <array>
#include "ReaderPercentEntry.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <set>
namespace fui = freeink::ui;
using UiScreen = fui::Screen<24>;
enum { STR_CANCEL, STR_OK_BUTTON, STR_GO_TO_STABLE_PAGE, STR_GO_TO_PERCENT, ACTION_CANCEL=6, ACTION_OK=4, ACTION_PAGE_KEY=3, ACTION_STEP=2, ACTION_SLIDER=1 };
const char* tr(int id){return id==STR_CANCEL ? "Cancel" : id==STR_OK_BUTTON ? "OK" : "Go to stable page";}
struct Target : fui::DrawTarget {
 const char* expected="417 / 920"; bool readout=false;
 fui::Size measureText(fui::FontId,const char* s,fui::TextStyle)const override{return {static_cast<int16_t>(strlen(s)*10),24};}
 int16_t lineHeight(fui::FontId)const override{return 24;}
 void text(fui::Rect,const char* s,fui::TextStyle)override{if(strcmp(s,expected)==0)readout=true;}
 void fill(fui::Rect,fui::Paint,uint8_t,uint8_t)override{}
 void stroke(fui::Rect,fui::Paint,uint8_t,uint8_t,uint8_t)override{}
 void line(fui::Point,fui::Point,uint8_t,fui::Paint)override{}
 void triangle(fui::Point,fui::Point,fui::Point,fui::Paint)override{}
 void bitmap(fui::Rect,fui::BitmapRef,fui::BitmapMode,fui::Paint,fui::Rotation)override{}
};
struct EpubReaderPercentSelectionActivity {
 enum class Mode {StablePage,Percent}; Mode mode=Mode::StablePage; ReaderPercentEntry percent{3925};
 uint32_t pageCount=920;
 uint32_t selectedPage()const{return 417;}
 void buildPageKeypad(UiScreen&);
};
"""
harness += footer + "\n" + keypad + r"""
int main(){
 for(bool fractional:{false,true}) for(bool landscape:{false,true}) for(int16_t rowHeight:{36,48,60}) {
   Target target; fui::DeviceContext device;
   device.width=landscape?800:480;device.height=landscape?480:800;
   device.safeArea={12,8,20,8};device.hasTouch=true;
   fui::InputSnapshot input;
   fui::InteractionBuffer<24> interactions;fui::Frame<24> frame(target,device,input,interactions);
   fui::ThemeTokens theme;theme.rowHeight=rowHeight;
   UiScreen screen(frame,theme);
   EpubReaderPercentSelectionActivity reader;
   if(fractional){reader.mode=decltype(reader.mode)::Percent;target.expected="39.25%";}
   reader.buildPageKeypad(screen);
   std::set<int> keys;int controls=0,sliders=0; std::set<int> steps;
   for(size_t i=0;i<interactions.count();++i){
     const auto& item=interactions.data()[i];
     if(item.state&fui::StateDisabled)continue;
     if(item.action==ACTION_PAGE_KEY)assert(keys.insert(item.value).second);
     else if(item.action==ACTION_SLIDER){assert(item.inputMask & fui::InputDrag);++sliders;}
     else if(item.action==ACTION_STEP)assert(steps.insert(item.value).second);
     else if(item.action==ACTION_OK || item.action==ACTION_CANCEL)++controls;
     else continue;
     const auto& r=item.rect;
     assert(r.x>=0 && r.y>=0 && r.right()<=device.width && r.bottom()<=device.height && r.width>=28 && r.height>=28);
     for(size_t j=0;j<i;++j){
       const auto& other=interactions.data()[j];
       if(other.state&fui::StateDisabled)continue;
       const auto& q=other.rect;
       assert(r.right()<=q.x || q.right()<=r.x || r.bottom()<=q.y || q.bottom()<=r.y);
     }
   }
   assert(sliders==fractional && steps.size()==(fractional?2:0));
   assert(target.readout && keys.size()==(fractional?12:11) && keys.count(-2)==fractional && keys.count(-1) && keys.count(0) && keys.count(9) && controls==2);
 }
}
"""
with tempfile.TemporaryDirectory() as temporary:
    directory = Path(temporary)
    source = directory / "keypad.cpp"
    source.write_text(harness)
    binary = directory / "keypad"
    subprocess.run(["c++", "-std=c++20", "-I" + str(sdk / "include"), "-I" + str(root/"src/activities/reader"), str(source),
                    str(sdk / "src/FreeInkUI.cpp"), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print("Stable-page and percentage keypad touch targets passed in portrait and landscape at three row heights")
