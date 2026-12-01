"""Run the production saved-progress reader against fault-injected files."""
from pathlib import Path
import struct
import subprocess
import zlib
import tempfile

root = Path(__file__).resolve().parents[1]
stubs = r'''
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#include <HalStorage.h>
inline int chapterReads=0;
namespace FsHelpers {
inline bool hasReflowableBookExtension(const std::string& p){return p=="test.epub";}
inline bool hasXtcExtension(const std::string& p){return p=="test.xtc";}
}
template<class T,class... A>std::unique_ptr<T> makeUniqueNoThrow(A&&... args){return std::make_unique<T>(static_cast<A&&>(args)...);}
struct Epub {
 Epub(const std::string&,const char*){} bool load(bool,bool){return true;}
 std::string getCachePath()const{return "cache";} int getSpineItemsCount()const{return 4;}
 unsigned getBookSize()const{return 100;} float calculateProgress(int,float f)const{return .25f+f/2;}
 bool copyChapterTitleForSpine(int, char* out, size_t cap)const{++chapterReads;if(cap>1){out[0]='C';out[1]=0;return true;}return false;}
};
struct Xtc {
 Xtc(const std::string&,const char*){} bool load(){return true;}
 std::string getCachePath()const{return "cache";} unsigned getPageCount()const{return 10;}
 int calculateProgress(unsigned page)const{return static_cast<int>(page*10);}
};
#define LOG_ERR(...)
'''
main = r'''
#include "stub.h"
#include "BookProgress.h"
#include "activities/reader/EpubSavedPosition.h"
#include <cassert>
int main(){
 Storage.record.emplace(); auto& fakeBytes=*Storage.record; auto& shortRead=Storage.shortRead; auto& canOpen=Storage.canOpen;
 fakeBytes={1,0,1,0}; assert(loadBookProgress("test.epub")==25);
 fakeBytes={1,0,1,0,2,0}; assert(loadBookProgress("test.epub")==50);
 char chapter[8]{};assert(loadBookProgress("test.epub",chapter,sizeof(chapter))==50 && chapter[0]=='C' && chapterReads==1);
 fakeBytes={1,0,1,0,2,0,0,0,0,0}; assert(loadBookProgress("test.epub")==50);
 fakeBytes.push_back(0);assert(loadBookProgress("test.epub")==-1);
 fakeBytes={1,0,1};assert(loadBookProgress("test.epub")==-1);
 fakeBytes={1,0,1,0,2,0};shortRead=true;assert(loadBookProgress("test.epub")==-1);shortRead=false;
 fakeBytes={4,0,0,0};assert(loadBookProgress("test.epub")==100);
 chapter[0]='X';assert(loadBookProgress("test.epub",chapter,sizeof(chapter))==100 && chapter[0]==0 && chapterReads==1);
 fakeBytes={5,0,0,0};assert(loadBookProgress("test.epub")==-1);
 fakeBytes={5,0,0,0};assert(loadBookProgress("test.xtc")==50);
 fakeBytes={10,0,0,0};assert(loadBookProgress("test.xtc")==100);
 fakeBytes={11,0,0,0};assert(loadBookProgress("test.xtc")==-1);
 fakeBytes={255,255,255,255};assert(loadBookProgress("test.xtc")==-1);
 fakeBytes={5,0,0,0,0};assert(loadBookProgress("test.xtc")==-1);
 fakeBytes={5,0,0,0};shortRead=true;assert(loadBookProgress("test.xtc")==-1);shortRead=false;
 canOpen=false;assert(loadBookProgress("test.xtc")==-1);
 // CROSSINK_CASES
}
'''
# Encode fixtures independently of the firmware decoder.
def record(page, seq, *, offset=None):
    data = struct.pack("<HHHIBBI", 1, page, 8, offset or 0, 0xC5, int(offset is not None), seq)
    return data + struct.pack("<I", zlib.crc32(data))


def literal(data):
    return "std::vector<uint8_t>{" + ",".join(map(str, data)) + "}"


crossink = r"""
 const auto early = EARLY, late = LATE, tied = TIED, halfway = HALFWAY, wrap = WRAP;
 const auto load = [](auto& fields) { return epubposition::load("/cache",fields); };
 using Result = epubposition::Result;
 progress_record::Fields saved;
 Storage.canOpen=true;
 Storage.record=early; Storage.backup=late;
 assert(load(saved)==Result::Loaded && saved.pageNumber==6 && saved.hasVisibleTextOffset && saved.visibleTextOffset==0);
 assert(loadBookProgress("test.epub")==63);
 Storage.independent=false;
 assert(load(saved)==Result::Unavailable && loadBookProgress("test.epub")==-1);
 Storage.independent=true;
 Storage.record=late; Storage.backup=early;
 assert(load(saved)==Result::Loaded && saved.pageNumber==6);
 Storage.record=early; Storage.backup=wrap;
 assert(load(saved)==Result::Loaded && saved.pageNumber==2 && !saved.hasVisibleTextOffset);
 for(auto other:{tied,halfway}){
   Storage.backup=other;
   saved.pageNumber=123;
   assert(load(saved)==Result::Unavailable && saved.pageNumber==123);
 }
 Storage.backup=early;
 assert(load(saved)==Result::Loaded && saved.pageNumber==2);
 Storage.backup=late; (*Storage.record)[19]^=1;
 assert(load(saved)==Result::Loaded && saved.pageNumber==6);
 Storage.record.reset();
 assert(load(saved)==Result::Loaded && saved.pageNumber==6);
 (*Storage.backup)[16]^=1;
 assert(load(saved)==Result::Unavailable);
 Storage.backup=late;
 Storage.record=std::vector<uint8_t>{1,0,1,0};
 assert(load(saved)==Result::Loaded && saved.pageNumber==1 && !saved.hasPageCount);
 Storage.record=std::vector<uint8_t>{1,0,1,0,8,0};
 Storage.closeOk=false;
 assert(load(saved)==Result::Unavailable);
 Storage.closeOk=true; Storage.locked=false;
 assert(load(saved)==Result::Unavailable);
 Storage.locked=true;
 Storage.backup=Storage.record; Storage.record.reset();
 assert(load(saved)==Result::Missing);
"""
for key, data in {"EARLY":record(2,0), "LATE":record(6,1,offset=0), "TIED":record(6,0),
                  "HALFWAY":record(6,0x80000000), "WRAP":record(6,0xFFFFFFFF)}.items():
    crossink=crossink.replace(key,literal(data))
main = main.replace("// CROSSINK_CASES", crossink)
with tempfile.TemporaryDirectory() as directory:
    directory = Path(directory)
    (directory / 'stub.h').write_text(stubs)
    for name in ['Epub.h','FsHelpers.h','Logging.h','Memory.h','Xtc.h']:
        (directory / name).write_text('#include "stub.h"\n')
    (directory / 'main.cpp').write_text(main)
    subprocess.run([
        "c++", "-std=c++20", "-I", str(directory),
        "-I", str(root / "test/progress_migration/stubs"),
        "-I", str(root / "src"), "-I", str(root / "src/util"),
        str(root / "src/activities/reader/EpubSavedPosition.cpp"),
        str(root / "src/util/BookProgress.cpp"), str(directory / "main.cpp"),
        "-o", str(directory / "test"),
    ], check=True)
    subprocess.run([str(directory / 'test')],check=True)
print('Progress reader rejects malformed and out-of-range records')
