"""Exercise production jump cancellation, destination resolution and SD-read retry."""
from pathlib import Path
import subprocess
import tempfile
import sys
root=Path(__file__).resolve().parents[2]
source=(root/'src/activities/reader/EpubReaderActivity.cpp').read_text()
def block(text, signature):
    start=text.index(signature);opening=text.index('{',start);end=opening+1;depth=1
    while depth:
        depth+=(text[end]=='{')-(text[end]=='}');end+=1
    return text[start:end]
resolve=block(source,'    if (pendingReferenceJump)')
load_start=source.index('auto p = section->loadPage(section->currentPage)')
failed_read=block(source[load_start:],'if (!p)')
clear=block(source,'void EpubReaderActivity::clearDeferredReposition()')
code=r'''
#include <cassert>
#include <memory>
#include <optional>
#include <string>
#include "Epub/ReferencePageMap.h"
#define LOG_DBG(...) ((void)0)
#define LOG_ERR(...) ((void)0)
const int UI_12_FONT_ID=0,STR_PAGE_LOAD_ERROR=0;
int tr(int value){return value;}
struct EpdFontFamily{enum{BOLD};};
bool failNextRead=false,failLookup=false;
struct Section {
 int currentPage=0,pageCount=20;
 std::optional<uint16_t> getReferenceTargetPage()const{if(failLookup)return {};return 7;}
 std::unique_ptr<int> loadPage(int){if(failNextRead){failNextRead=false;return {};}return std::make_unique<int>(1);}
 void abandonBuild(){}void clearCache(){}
};
struct Renderer {
 void clearScreen(){}void displayBuffer(){}
 template<typename... Args>void drawCenteredText(Args...){}
};
struct EpubReaderActivity {
 std::unique_ptr<Section> section=std::make_unique<Section>();
 std::optional<ReferencePageMap::Target> pendingReferenceJump;
 bool pendingPercentJump=false,automaticPageTurnActive=false;
 float pendingSpineProgress=.1f;
 int nextPageNumber=0,cachedChapterTotalPageCount=10,pageLoadRetryCount=0,lastSaved=-1,updates=0;
 std::optional<uint32_t> cachedVisibleTextOffset=8,pendingOffsetJump;std::optional<uint16_t> pendingParagraphJump;
 static constexpr int MAX_PAGE_LOAD_RETRIES=3;
 Renderer renderer;
 void requestUpdate(){++updates;}void showPendingSyncSaveError(){}
 int errors=0;void showBuildError(){++errors;}void clearDeferredReposition();
 void resolve(){
'''+resolve+r'''
 }
 void paint(){auto p=section->loadPage(section->currentPage);
'''+failed_read+r'''
 lastSaved=section->currentPage;
 }
 void retry(){section=std::make_unique<Section>();section->currentPage=nextPageNumber;resolve();paint();}
};
'''+clear+r'''
int main(int argc,char** argv){
 EpubReaderActivity reader;
 reader.pendingReferenceJump=ReferencePageMap::Target{0,1500,10000,true};
 reader.pendingPercentJump=false;
 if(argc>1 && std::string(argv[1])=="cancel") {
  // Failed rebuild leaves the target pending. A bookmark/anchor/offset replaces it.
  reader.clearDeferredReposition();reader.section->currentPage=8;reader.resolve();reader.paint();
  assert(!reader.pendingPercentJump && !reader.pendingReferenceJump && reader.lastSaved==8);
 } else {
  failLookup=true;reader.resolve();assert(!reader.section && reader.errors==1 && reader.pendingReferenceJump);
  reader.section=std::make_unique<Section>();failLookup=false;
  reader.resolve();assert(reader.section->currentPage==7 && !reader.pendingReferenceJump);
  failNextRead=true;reader.paint();assert(!reader.section && reader.updates==1 && reader.lastSaved==-1);
  reader.retry();assert(reader.lastSaved==7 && reader.section->currentPage==7);
 }
}
'''
with tempfile.TemporaryDirectory() as directory:
    directory=Path(directory);(directory/'test.cpp').write_text(code)
    subprocess.run(['c++','-std=c++20','-I'+str(root/'lib/Epub'),
                    '-I'+str(root/'test/chapter_html_slim_parser/stubs'),
                    '-I'+str(root/'freeink-sdk/libs/network/JsonSax/include'),str(directory/'test.cpp'),
                    '-o',str(directory/'test')],check=True)
    for case in ['retry','cancel']:
        result=subprocess.run([str(directory/'test'),case],capture_output=True,text=True)
        if result.returncode:
            print(case+' recovery failed',result.stderr[-500:])
            sys.exit(1)
print('Production failed-jump cancellation and one-shot SD read retry preserve the chosen destination')
