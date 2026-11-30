"""Run production navigation methods with bounded host doubles."""
from pathlib import Path
import subprocess
import tempfile
root = Path(__file__).resolve().parents[2]
reader = (root/'src/activities/reader/EpubReaderActivity.cpp').read_text()
picker = (root/'src/activities/reader/EpubReaderPercentSelectionActivity.cpp').read_text()
section = (root/'lib/Epub/Epub/Section.cpp').read_text()
def method(source, signature):
    start=source.index(signature); brace=source.index('{',start); end=brace+1; depth=1
    while depth:
        depth+=(source[end]=='{')-(source[end]=='}');end+=1
    return source[start:end]
assert 'cacheLoaded && !section->isPartial() && !pendingReferenceJump' in reader
assert 'section->createSectionFile(renderSpec, popupFn, pendingReferenceJump)' in reader
assert 'MA::GO_TO_PERCENT || action == MA::GO_TO_STABLE_PAGE' in reader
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
#include "Epub/ReferencePageMap.h"
namespace fui { struct ActionEvent {int dragPermille=-1;int value=0;}; }
constexpr int kSmallStep=1;
struct EpubReaderPercentSelectionActivity {
 enum class Mode {Percent,StablePage};
 Mode mode=Mode::Percent;int percent=0;uint32_t page=0,pageCount=0,enteredPage=0;uint32_t selectedPage() const{return enteredPage?enteredPage:page;}int updates=0;bool done=false;
 ActivityResult result;
 void requestUpdate(){++updates;}
 void setResult(ActivityResult&& value){result=std::move(value);}
 void finish(){done=true;}
 void adjustPercent(int);void setPercent(int);void confirm();
 static void onSliderEvent(const fui::ActionEvent&,void*);
 static void onPageKey(const fui::ActionEvent&,void*);
 static void onStepEvent(const fui::ActionEvent&,void*);
};
struct RenderLock {};
struct Epub { std::optional<ReferencePageMap::Target> value;
 const Epub& getReferencePages() const {return *this;}
 auto target(uint32_t)const{return value;}
};
struct EpubReaderActivity {
 std::unique_ptr<Epub> epub=std::make_unique<Epub>();
 std::optional<ReferencePageMap::Target> pendingReferenceJump;
 std::optional<uint32_t> pendingOffsetJump=4,cachedVisibleTextOffset=9;
 std::optional<uint16_t> pendingPageJump=3,pendingParagraphJump=4;
 std::string pendingAnchor="old";
 int pendingManualTurn=1,currentSpineIndex=0,nextPageNumber=2,cachedChapterTotalPageCount=8;
 bool pendingPercentJump=false;std::unique_ptr<int> section=std::make_unique<int>(1);int updates=0;
 void requestUpdate(){++updates;}
 void clearDeferredReposition();void jumpToStablePage(uint32_t);
};
'''
for signature in ['void EpubReaderPercentSelectionActivity::adjustPercent(',
                  'void EpubReaderPercentSelectionActivity::setPercent(',
                  'void EpubReaderPercentSelectionActivity::onSliderEvent(',
                  'void EpubReaderPercentSelectionActivity::onPageKey(',
                  'void EpubReaderPercentSelectionActivity::onStepEvent(',
                  'void EpubReaderPercentSelectionActivity::confirm(']:
    code+='\n'+method(picker,signature)
for signature in ['void EpubReaderActivity::clearDeferredReposition(',
                  'void EpubReaderActivity::jumpToStablePage(']:
    code+='\n'+method(reader,signature)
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
 EpubReaderPercentSelectionActivity percent;percent.percent=98;percent.adjustPercent(10);assert(percent.percent==8);
 percent.adjustPercent(-10);assert(percent.percent==98);
 percent.onSliderEvent({1000,0},&percent);assert(percent.percent==100);
 percent.confirm();assert(std::get<PercentResult>(percent.result.data).percent==100);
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
                    '-I'+str(root/'lib/Epub'),'-I'+str(root/'test/chapter_html_slim_parser/stubs'),
                    '-I'+str(root/'freeink-sdk/libs/network/JsonSax/include'),str(directory/'test.cpp'),
                    '-o',str(directory/'test')],check=True)
    subprocess.run([str(directory/'test')],check=True)
print('Production page/percent controls, exact result, jump-state ownership and rebuild routing passed')
