"""Exercise the actual sleep-time automatic statistics backup decision."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / 'src/main.cpp').read_text()
sleep = source.index('  activityManager.goToSleep(fromTimeout);')
start = source.index('#if defined(CROSSPOINT_EXPERIMENTAL_STATS_BACKUP)', sleep)
end = source.index('#endif', start)
assert sleep < start < end < source.index('  if (!Storage.prepareForDeepSleep())', end)
block = source[start:end + len('#endif')]
shutdown_start = source.index('  if (!Storage.prepareForDeepSleep())', end)
shutdown_end = source.index('  powerManager.startDeepSleep(gpio, wakeOnHeldButton);', shutdown_start)
shutdown = source[shutdown_start:source.index(';', shutdown_end) + 1]
code = r'''
#include <cassert>
#define CROSSPOINT_EXPERIMENTAL_STATS_BACKUP 1
struct ReadingStatsDate {int value=0;};
struct ReadingStatsDateTime {ReadingStatsDate date;};
struct Settings {bool trackReadingStats=true,autoBackupStats=true;} SETTINGS;
bool clockOk=true;int calls=0,errors=0,lastDate=-1;bool fail=false;
bool getCurrentLocalReadingStatsDateTime(ReadingStatsDateTime& now){now.date.value=10;return clockOk;}
namespace statsbackup {
enum class AutomaticBackupResult {Saved,AlreadyPresent,Unavailable};
AutomaticBackupResult createAutomaticDeviceBackup(ReadingStatsDate d){lastDate=d.value;++calls;return fail?AutomaticBackupResult::Unavailable:AutomaticBackupResult::Saved;}
}
#define LOG_ERR(...) (++errors)
void run(){
''' + block + r'''
}
bool deepSleepInProgress=true, wakePowerReleasePending=false, pressed=true;
int messages=0, pauses=0, homes=0, stops=0, powers=0, renderer=0;
struct HalGPIO {enum {BTN_POWER}; bool isPressed(int){return pressed;}} gpio;
struct Card {bool ok=false; bool prepareForDeepSleep(){return ok;}} Storage;
struct Sensor {void deepSleep(){++stops;}} halTiltSensor, display;
struct Activity {void goHome(){++homes;}} activityManager;
struct Power {void startDeepSleep(HalGPIO&, bool){++powers;}} powerManager;
struct RenderLock {};
enum {STR_SLEEP_SD_SYNC_FAILED};
int tr(int key){return key;}
struct Ui {void drawPopup(int, int key){assert(key==STR_SLEEP_SD_SYNC_FAILED);++messages;}} GUI;
void delay(int ms){assert(ms>0);++pauses;}
#define LOG_DBG(...)
void finishSleep(bool wakeOnHeldButton){
''' + shutdown + r'''
}
int main(){
 finishSleep(false);
 assert(!deepSleepInProgress && wakePowerReleasePending && messages==1 && homes==1 && pauses==1);
 assert(stops==0 && powers==0);
 pressed=false;deepSleepInProgress=true;finishSleep(false);
 assert(!wakePowerReleasePending && !deepSleepInProgress && homes==2 && powers==0);
 Storage.ok=true;deepSleepInProgress=true;finishSleep(false);
 assert(stops==2 && powers==1 && homes==2 && messages==2);
 errors=0;
 SETTINGS.trackReadingStats=false;run();assert(calls==0);
 SETTINGS.trackReadingStats=true;SETTINGS.autoBackupStats=false;run();assert(calls==0);
 SETTINGS.autoBackupStats=true;clockOk=false;run();assert(calls==1 && lastDate==0);
 clockOk=true;run();assert(calls==2 && errors==0 && lastDate==10);
 fail=true;run();assert(calls==3 && errors==1);
}
'''
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory)
    (path / 'test.cpp').write_text(code)
    subprocess.run(['c++', '-std=c++20', str(path / 'test.cpp'), '-o', str(path / 'test')], check=True)
    subprocess.run([str(path / 'test')], check=True)
print('Sleep backup respects tracking, backup preference, dated and undated operation, and failure reporting')
