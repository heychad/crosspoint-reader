"""Run production navigation methods with bounded host doubles."""
from pathlib import Path
import subprocess
import tempfile
root = Path(__file__).resolve().parents[2]
reader = (root/'src/activities/reader/EpubReaderActivity.cpp').read_text()
picker = (root/'src/activities/reader/EpubReaderPercentSelectionActivity.cpp').read_text()
section = (root/'lib/Epub/Epub/Section.cpp').read_text()
epub = (root/'lib/Epub/Epub.cpp').read_text()
def method(source, signature):
    start=source.index(signature); brace=source.index('{',start); end=brace+1; depth=1
    while depth:
        depth+=(source[end]=='{')-(source[end]=='}');end+=1
    return source[start:end]
assert 'cacheLoaded && !section->isPartial() && !pendingReferenceJump' in reader
assert 'section->createSectionFile(renderSpec, popupFn, pendingReferenceJump)' in reader
assert 'MA::GO_TO_PERCENT || action == MA::GO_TO_STABLE_PAGE' in reader
scrub = reader.split("case ReaderToolbarUi::Event::Scrub:", 1)[1].split("return;", 1)[0].strip()
code=r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "activities/ActivityResult.h"
#include "StablePageSelectionModel.h"
#include "ReaderPercentEntry.h"
#include "ChapterPosition.h"
#include "util/ScreenshotInfo.h"
#include <cmath>
#include "Epub/ReferencePageParser.h"
namespace fui { struct ActionEvent {int dragPermille=-1;int value=0;}; }
constexpr int kSmallStep=1;
struct EpubReaderPercentSelectionActivity {
 enum class Mode {Percent,StablePage};
 Mode mode=Mode::Percent;ReaderPercentEntry percent;uint32_t page=0,pageCount=0,enteredPage=0;uint32_t selectedPage() const{return enteredPage?enteredPage:page;}int updates=0;bool done=false;
 ActivityResult result;
 void requestUpdate(){++updates;}
 void setResult(ActivityResult&& value){result=std::move(value);}
 void finish(){done=true;}
 void adjustPercent(int);void confirm();
 static void onSliderEvent(const fui::ActionEvent&,void*);
 static void onPageKey(const fui::ActionEvent&,void*);
 static void onStepEvent(const fui::ActionEvent&,void*);
};
struct RenderLock {
 static inline bool held=false;
 RenderLock(){assert(!held);held=true;}
 ~RenderLock(){held=false;}
};
struct Epub { std::optional<ReferencePageMap::Target> value;
 std::vector<size_t> totals{3900,5000,10000};
 size_t getBookSize() const {assert(RenderLock::held);return totals.empty()?0:totals.back();}
 size_t getCumulativeSpineItemSize(int spine) const {assert(RenderLock::held);return totals.at(spine);}
 int getSpineIndexForSize(size_t bytes) const {assert(RenderLock::held);return std::lower_bound(totals.begin(),totals.end(),bytes)-totals.begin();}
 int getSpineItemsCount() const {return int(totals.size());}
 std::string getTitle() const {return "Location fixture";}
 ReferencePageMap map;
 auto locationTarget(int value) const {return map.locationTarget(value);}
 auto locationProgress(int spine,float fraction) const {return map.locationProgress(spine,fraction);}
 float calculateProgress(int spine,float fraction) const {
   auto before=spine?totals.at(spine-1):0;
   return (before+(totals.at(spine)-before)*fraction)/totals.back();
 }
 float readerProgress(int,float) const;
 std::optional<ReferencePageMap::Position> readerPercentTarget(int) const;
 const Epub& getReferencePages() const {return *this;}
 auto target(uint32_t)const{return value;}
};
struct Pages {
 int currentPage=0,pageCount=0;
 int estimatedTotalPages()const{return pageCount;}
 bool isBuilding()const{return false;}
 bool isPartial()const{return false;}
 std::optional<int> getPageForParagraphIndex(uint16_t)const{return {};}
};
struct EpubReaderActivity {
 std::unique_ptr<Epub> epub=std::make_unique<Epub>();
 std::optional<ReferencePageMap::Target> pendingReferenceJump;
 std::optional<uint32_t> pendingOffsetJump=4,cachedVisibleTextOffset=9;
 std::optional<uint16_t> pendingPageJump=3,pendingParagraphJump=4;
 std::string pendingAnchor="old";
 int pendingManualTurn=1,currentSpineIndex=0,nextPageNumber=2,cachedChapterTotalPageCount=8;
 bool pendingPercentJump=false;std::unique_ptr<Pages> section=std::make_unique<Pages>();int updates=0;
 void requestUpdate(){++updates;}
 ChapterPosition chapterPosition() const;
 float bookFractionFor(const ChapterPosition&) const;
 ScreenshotInfo getScreenshotInfo() const;
 bool isAtEndOfBook() const{return false;}
 int getProgressBasisPoints() const;
 int getProgressPercent() const{return getScreenshotInfo().progressPercent;}
 float pendingSpineProgress=0;void jumpToPercent(int);void finishPercentJump();void clearDeferredReposition();void jumpToStablePage(uint32_t);
};
'''
code+=method(epub,'float Epub::readerProgress(')
code+=method(epub,'std::optional<ReferencePageMap::Position> Epub::readerPercentTarget(')
for signature in ['void EpubReaderPercentSelectionActivity::adjustPercent(',
                  'void EpubReaderPercentSelectionActivity::onSliderEvent(',
                  'void EpubReaderPercentSelectionActivity::onPageKey(',
                  'void EpubReaderPercentSelectionActivity::onStepEvent(',
                  'void EpubReaderPercentSelectionActivity::confirm(']:
    code+='\n'+method(picker,signature)
for signature in ['void EpubReaderActivity::clearDeferredReposition(',
                  'void EpubReaderActivity::jumpToStablePage(',
                  'void EpubReaderActivity::jumpToPercent(',
                  'ChapterPosition EpubReaderActivity::chapterPosition(',
                  'float EpubReaderActivity::bookFractionFor(',
                  'ScreenshotInfo EpubReaderActivity::getScreenshotInfo(',
                  'int EpubReaderActivity::getProgressBasisPoints(']:
    code+='\n'+method(reader,signature)
code += '\nvoid EpubReaderActivity::finishPercentJump(){' + method(reader,'if (pendingPercentJump && section->pageCount > 0)') + '}'
final_start = section.index('bool Section::finalizeBuild()')
final_end = section.index('  const bool committed', final_start)
resolve_start = section.index('  if (build_->referenceTarget)', final_start)
resolution = section[resolve_start:final_end]
code += r'''
struct ReaderRenderSpec {};
struct Parser {
 bool tracking=false;uint32_t target=0;
 void setReferenceCharacterTarget(uint32_t value){tracking=true;target=value;}
 uint32_t getVisibleTextLength() const{return 120;}
 uint32_t referenceTargetOffset() const{return 40;}
};
struct Section {
 struct Build {std::unique_ptr<Parser> parser=std::make_unique<Parser>();std::optional<ReferencePageMap::Target> referenceTarget;};
 std::unique_ptr<Build> build_;std::optional<uint32_t> referenceTargetOffset;
 bool buildComplete_=false,startSuccess=true,buildSuccess=true;
 bool startBuild(const ReaderRenderSpec&,const std::function<void()>&){if(!startSuccess)return false;build_=std::make_unique<Build>();return true;}
 bool buildSomeMore(int){if(!buildSuccess)return false;
'''
code += resolution
code += r'''
 buildComplete_=true;return true;
 }
 bool createSectionFile(const ReaderRenderSpec&,const std::function<void()>&,std::optional<ReferencePageMap::Target>);
};
'''
code += method(section, 'bool Section::createSectionFile(')
code+=r'''
int main(){
 EpubReaderPercentSelectionActivity percent;
 percent.percent.set(9800);percent.adjustPercent(10);assert(percent.percent.basisPoints()==800);
 percent.adjustPercent(-10);assert(percent.percent.basisPoints()==9800);
 percent.onSliderEvent({1000,0},&percent);assert(percent.percent.basisPoints()==10000);
 auto percentKey=[&](int key){percent.onPageKey({-1,key},&percent);};
 auto displayed=[&](){char buffer[16];percent.percent.format(buffer,sizeof(buffer));return std::string(buffer);};
 percentKey(-2);assert(displayed()=="100%");
 percentKey(3);percentKey(9);percentKey(-2);percentKey(-2);assert(displayed()=="39.%");
 percentKey(2);percentKey(5);percentKey(9);assert(displayed()=="39.25%");
 percent.confirm();assert(std::get<PercentResult>(percent.result.data).basisPoints==3925);
 for(int i=0;i<5;++i)percentKey(-1);assert(displayed()=="100%");
 percentKey(0);percentKey(1);percentKey(0);percentKey(0);percentKey(-2);percentKey(0);percentKey(1);
 assert(displayed()=="100.0%");percentKey(0);assert(displayed()=="100.00%");
 percent.percent.set(3925);percent.adjustPercent(-1);assert(displayed()=="38.25%");
 // Execute the toolbar event against the same percent resolver used by the keypad.
 EpubReaderActivity slider;
 auto scrubTo=[&](int permille){struct {int permille;} routed{permille};slider.''' + scrub + r'''};
 slider.epub->totals={10000};scrubTo(500);
 assert(slider.currentSpineIndex==0 && slider.pendingSpineProgress==0.5f);
 slider.epub->totals={1000,10000};scrubTo(500);
 assert(slider.currentSpineIndex==1 && std::abs(slider.pendingSpineProgress-4000.f/9000)<0.000001f);
 EpubReaderActivity jumping;
 jumping.jumpToPercent(3925);
 assert(jumping.currentSpineIndex==1 && std::abs(jumping.pendingSpineProgress-25.f/1100)<0.000001f);
 assert(jumping.pendingPercentJump && jumping.updates==1 && !jumping.section && !jumping.pendingPageJump);
 jumping.section=std::make_unique<Pages>();jumping.section->pageCount=1100;jumping.finishPercentJump();
 assert(jumping.section->currentPage==25 && jumping.nextPageNumber==25 && !jumping.pendingPercentJump);
 jumping.jumpToPercent(3900);assert(jumping.currentSpineIndex==0 && jumping.pendingSpineProgress==1);
 jumping.section=std::make_unique<Pages>();jumping.section->pageCount=3900;jumping.finishPercentJump();
 assert(jumping.section->currentPage==3899);
 jumping.jumpToPercent(0);assert(jumping.currentSpineIndex==0 && jumping.pendingSpineProgress==0);
 jumping.jumpToPercent(10000);assert(jumping.currentSpineIndex==2 && jumping.pendingSpineProgress==4999.f/5000);
 jumping.epub->totals={UINT32_MAX-1000000,UINT32_MAX};jumping.jumpToPercent(9999);
 assert(jumping.currentSpineIndex==1 && std::abs(jumping.pendingSpineProgress-0.570503f)<0.000002f);
 jumping.epub->totals.clear();jumping.jumpToPercent(0);assert(jumping.updates==5 && jumping.currentSpineIndex==1);
 jumping.epub->totals={3900,5000,10000};
 assert(jumping.epub->readerProgress(0,.5f)==jumping.epub->calculateProgress(0,.5f));
 // Byte sizes place 39.25% in spine 1. Locations place it in spine 0.
 const std::string manifest=R"({"spine":[{"startLocation":1,"endLocation":80},{"startLocation":81,"endLocation":100},{}],"totalLocations":100,"version":1,"format":"x-locations"})";
 ReferencePageParser parser(jumping.epub->map,3);assert(parser.ready());
 assert(parser.write(reinterpret_cast<const uint8_t*>(manifest.data()),manifest.size())==manifest.size() && parser.finish());
 jumping.jumpToPercent(3925);assert(jumping.currentSpineIndex==0);
 assert(std::abs(jumping.epub->readerProgress(0,jumping.pendingSpineProgress)-.3925f)<0.000001f);
 jumping.section=std::make_unique<Pages>();jumping.section->pageCount=800;jumping.finishPercentJump();
 assert(jumping.section->currentPage==392);
 {
   RenderLock lock;
   assert(std::abs(jumping.bookFractionFor(jumping.chapterPosition()) - .392f)<0.000001f);
   const auto info=jumping.getScreenshotInfo();
   assert(info.progressPercent==19 && info.endProgressPercent==19);
   assert(jumping.getProgressBasisPoints()==1911);
 }
 assert(jumping.epub->readerProgress(2,.5f)==jumping.epub->calculateProgress(2,.5f));
 EpubReaderPercentSelectionActivity stable;stable.mode=decltype(stable.mode)::StablePage;stable.page=1;stable.pageCount=6000;
 stable.adjustPercent(-10);assert(stable.page==1);
 stable.onSliderEvent({500,0},&stable);assert(stable.page==3001);
 stable.onStepEvent({-1,1},&stable);assert(stable.page==3002);
 stable.confirm();assert(stable.done && std::get<PageResult>(stable.result.data).page==3002);
 stable.page=UINT32_MAX;stable.pageCount=UINT32_MAX;stable.adjustPercent(10);assert(stable.page==UINT32_MAX);
 stable.page=23;stable.pageCount=417;
 auto key=[&](int digit){stable.onPageKey({-1,static_cast<int16_t>(digit)},&stable);};
 key(0);assert(stable.selectedPage()==23);
 key(4);key(1);key(8);assert(stable.selectedPage()==41);
 key(7);stable.confirm();assert(std::get<PageResult>(stable.result.data).page==417);
 key(-1);key(-1);key(-1);assert(stable.selectedPage()==23);
 stable.pageCount=UINT32_MAX;for(char digit : std::string("4294967295"))key(digit-'0');
 key(1);assert(stable.selectedPage()==UINT32_MAX);
 stable.adjustPercent(-1);assert(stable.selectedPage()==UINT32_MAX-1);
 EpubReaderActivity reader;reader.jumpToStablePage(1);assert(reader.updates==0 && reader.section);
 reader.epub->value=ReferencePageMap::Target{2,1500,10000,true};reader.jumpToStablePage(5);
 assert(reader.updates==1 && reader.currentSpineIndex==2 && !reader.pendingPercentJump && !reader.section);
 assert(!reader.pendingOffsetJump && !reader.pendingPageJump && reader.pendingAnchor.empty() && reader.pendingManualTurn==0);
 assert(reader.pendingReferenceJump && reader.pendingReferenceJump->unitOffset==1500);
 reader.clearDeferredReposition();assert(!reader.pendingReferenceJump);
 Section section;ReaderRenderSpec spec;
 assert(section.createSectionFile(spec,{},ReferencePageMap::Target{0,3,12,false}));
 assert(section.referenceTargetOffset==30);
 assert(!section.build_->parser->tracking);
 assert(section.createSectionFile(spec,{},ReferencePageMap::Target{0,15,120,true}));
 assert(section.referenceTargetOffset==40 && section.build_->parser->tracking && section.build_->parser->target==15);
 assert(section.createSectionFile(spec,{},std::nullopt));assert(!section.referenceTargetOffset);
 section.startSuccess=false;assert(!section.createSectionFile(spec,{},std::nullopt));
 section.startSuccess=true;section.buildSuccess=false;assert(!section.createSectionFile(spec,{},std::nullopt));
}
'''
with tempfile.TemporaryDirectory() as directory:
    directory=Path(directory);(directory/'test.cpp').write_text(code)
    subprocess.run(['c++','-std=c++20','-I'+str(root/'src'),'-I'+str(root/'src/activities/reader'),
                    '-I'+str(root/'test/reference_pages/stubs'),'-I'+str(root/'lib/Epub'),'-I'+str(root/'test/chapter_html_slim_parser/stubs'),
                    '-I'+str(root/'freeink-sdk/libs/network/JsonSax/include'),str(directory/'test.cpp'),
                    str(root/'lib/Epub/Epub/ReferencePageMap.cpp'),
                    str(root/'freeink-sdk/libs/network/JsonSax/src/StreamingJsonParser.cpp'),'-o',str(directory/'test')],check=True)
    subprocess.run([str(directory/'test')],check=True)
print('Production page/percent controls, exact result, jump-state ownership and rebuild routing passed')
