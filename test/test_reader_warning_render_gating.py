"""Exercise warnings and plugin events across real ReaderActivity render and teardown paths."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
source = (root / 'src/activities/reader/ReaderActivity.cpp').read_text()

def extract(signature):
    start = source.index(signature)
    opening = source.index('{', start)
    depth = 0
    for pos in range(opening, len(source)):
        depth += (source[pos] == '{') - (source[pos] == '}')
        if not depth:
            return source[start:pos + 1]
    raise ValueError(signature)

fixture = r'''
#include <StatsSaveNotice.h>
#include <ReaderSession.h>
#include <algorithm>
#include <map>
#include <vector>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <memory>
#include <string>
#define LOG_INF(...) ((void)0)
#define LOG_ERR(...) ((void)0)
uint32_t retained=0;
StatsSaveNotice& settingsSaveNotice(){static StatsSaveNotice n(retained);return n;}
unsigned long clockMs=0;
unsigned long millis(){return clockMs;}
namespace trustedtime { int trustedNow(){return 500+millis()/1000;} }
namespace pluginevents {
 enum class Event {ReaderOpen,ReaderSession,ReaderExit};
 struct Var {const char* key;const char* value;};
 struct Record {Event type;std::map<std::string,std::string> values;};
 std::vector<Record> events;
 bool anySubscriber(Event){return true;}
 void emit(Event type,const Var* vars,size_t count){
   Record record{type,{}};
   for(size_t i=0;i<count;++i)record.values.emplace(vars[i].key,vars[i].value);
   events.push_back(std::move(record));
 }
}
struct KOReaderDocumentId{static std::string calculate(const std::string&){return std::string(32,'a');}};
struct {std::string openEpubPath;int readerActivityLoadCount=0;void saveToFile(){}} APP_STATE;
struct {int calls=0;void addBook(auto&&...){++calls;}} RECENT_BOOKS;
struct ScreenshotInfo{int progressPercent=25,endProgressPercent=26;};
struct Activity{void onExit(){}};
struct GfxRenderer{enum class Orientation{Portrait};};
StatsSaveNotice& statsSaveNotice(){return settingsSaveNotice();}
struct RenderLock {};
enum class ReadingStatsFrame {EndOfBook,Page,Unavailable};
struct FontCache {void releaseSdFontCaches(){}};
struct Renderer {void clearScreen(){} void displayBuffer(){} void setOrientation(GfxRenderer::Orientation){}
 FontCache* getFontCacheManager(){return nullptr;}};
struct EndOfBookOptions {explicit EndOfBookOptions(Renderer&){} void loadOnce(const std::string&){} void render(Renderer&,int){}};
template<class T,class... A>std::unique_ptr<T> makeUniqueNoThrow(A&&... args){return std::make_unique<T>(args...);}
struct Stats {void onRender(ReadingStatsFrame){} bool finish(){return true;}};
struct ReaderActivity : Activity {
 std::atomic<bool> pluginPageSeen{false};bool pluginOpenSent=false,bookRemembered=false,overlay=false;
 std::atomic<bool> settingsNoticeRenderReady{false},homeButtonFeedbackVisible{false},pageRendered{false},endOfBookOptionsReady{false};
 std::atomic<uint32_t> shownSettingsNotice{0};
 uint32_t renderedPageGeneration=0;
 std::unique_ptr<EndOfBookOptions> endOfBookOptions;
 Renderer renderer;int mappedInput=0,updates=0,notices=0;bool drawSuccess=false,end=false,popup=false;
 std::string bookPath="book.epub";ReaderSession readerSession;Stats readingStats;
 void requestUpdate(){++updates;}bool isAtEndOfBook()const{return end;}
 void onEndOfBookRendered(){}void markPageRendered(){++renderedPageGeneration;pageRendered=true;}
 int progress=1000;int getProgressBasisPoints(){return progress;}bool inputOverPage(){return overlay;}
 bool formatPopupVisible(){return popup;}
 void renderBook(){if(drawSuccess)markPageRendered();}
 void showNextReaderNotice(bool covered){if(!covered&&settingsSaveNotice().pending()){++notices;shownSettingsNotice=settingsSaveNotice().pending();}}
 void rememberBook();void rememberBookOnceRendered();void emitReaderOpenIfReady();
 void flushReaderSession();void prepareForSleep();void onExit();void finishReaderGestures(){}
 std::string getBookTitle(){return "Book";}std::string getBookAuthor(){return {};}std::string getBookThumbBmpPath(){return {};}
 ScreenshotInfo getScreenshotInfo(){return {};}
 void pollSettingsSaveWarning();void render(RenderLock&&);
};
'''
body = r'''
int main(){
 ReaderActivity r;settingsSaveNotice().recordFailure();
 r.render(RenderLock{});for(int i=0;i<100;++i)r.pollSettingsSaveWarning();
 assert(r.updates==0&&r.notices==0&&!r.settingsNoticeRenderReady);
 r.drawSuccess=true;r.render(RenderLock{});assert(r.notices==1&&r.settingsNoticeRenderReady);
 settingsSaveNotice().recordFailure();r.pollSettingsSaveWarning();assert(r.updates==1);
 r.drawSuccess=false;r.render(RenderLock{});assert(r.notices==1&&!r.settingsNoticeRenderReady);
 for(int i=0;i<100;++i)r.pollSettingsSaveWarning();assert(r.updates==1);
 r.drawSuccess=true;r.render(RenderLock{});assert(r.notices==2&&r.settingsNoticeRenderReady);

 using namespace pluginevents;
 // A saved-items list may update Recents before the book has drawn a page.
 ReaderActivity saved;saved.rememberBook();assert(RECENT_BOOKS.calls==1);
 saved.render(RenderLock{});saved.rememberBookOnceRendered();saved.prepareForSleep();saved.onExit();
 assert(events.empty());
 ReaderActivity covered;covered.drawSuccess=true;covered.overlay=true;covered.render(RenderLock{});
 covered.rememberBookOnceRendered();covered.onExit();assert(events.empty());
 ReaderActivity end;end.end=true;end.render(RenderLock{});end.rememberBookOnceRendered();end.onExit();assert(events.empty());

 ReaderActivity book;book.drawSuccess=true;book.render(RenderLock{});
 assert(events.empty()); // Rendering only updates scalars.
 book.rememberBookOnceRendered();book.rememberBookOnceRendered();
 assert(events.size()==1 && events[0].type==Event::ReaderOpen && events[0].values.at("book")=="book.epub");
 book.readerSession.noteTurn(true,true);clockMs=12000;book.progress=2000;book.render(RenderLock{});
 book.readerSession.noteTurn(true,true);clockMs=15000;book.drawSuccess=false;book.render(RenderLock{});
 clockMs=65000;book.drawSuccess=true;book.render(RenderLock{});
 assert(book.readerSession.durationSeconds()==12);
 book.prepareForSleep();book.onExit();
 assert(events.size()==3 && events[1].type==Event::ReaderSession && events[2].type==Event::ReaderExit);
 assert(events[1].values.size()==8 && events[1].values.at("duration_seconds")=="12");
 assert(events[1].values.at("start_progress_bp")=="1000" && events[1].values.at("end_progress_bp")=="2000");
 assert(events[2].values.at("percent")=="25" && events[2].values.at("end_percent")=="26");
 // Teardown can win the race with the first main-loop poll.
 events.clear();ReaderActivity fast;fast.drawSuccess=true;fast.render(RenderLock{});fast.onExit();
 assert(events.size()==2 && events[0].type==Event::ReaderOpen && events[1].type==Event::ReaderExit);
 events.clear();ReaderActivity sleep;sleep.drawSuccess=true;sleep.render(RenderLock{});sleep.prepareForSleep();
 assert(events.size()==1 && events[0].type==Event::ReaderOpen);sleep.onExit();assert(events.size()==2);

}
'''
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp)
    (path / 'test.cpp').write_text(fixture + extract('void ReaderActivity::pollSettingsSaveWarning()') +
                                   extract('void ReaderActivity::render(RenderLock&&)') +
                                   ''.join(extract('void ReaderActivity::'+name+'()') for name in
                                        ('rememberBook', 'rememberBookOnceRendered', 'emitReaderOpenIfReady',
                                         'flushReaderSession', 'prepareForSleep', 'onExit')) + body)
    subprocess.run(['c++', '-std=c++20', '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
                    '-I', str(root / 'src/activities/reader'), str(path / 'test.cpp'), str(root/'src/activities/reader/ReaderSession.cpp'), '-o', str(path / 'test')],
                   check=True)
    subprocess.run([str(path / 'test')], check=True)
print('Reader warning recovery, session accounting, and plugin open/session/exit ordering passed')
