"""Compare the production text measurement walk with its glyph draw calls."""
import os
import subprocess
import tempfile
from pathlib import Path

repo = Path(__file__).resolve().parents[1]
src = (repo / "lib/GfxRenderer/GfxRenderer.cpp").read_text()
header = (repo / "lib/GfxRenderer/GfxRenderer.h").read_text()


def method(signature):
    start = src.index(signature)
    return src[start:src.index("\n}", start) + 2]


bound = header[header.index("  struct TextVerticalBounds"):header.index("  // Logical screen orientation")]
fixture = r"""
#include <algorithm>
#include <cassert>
#include <map>
#include <string>
#include <vector>
#include "Utf8.h"
#include "EpdFontData.h"
#define LOG_ERR(...) ((void)0)
namespace BidiUtils {
enum class BidiBaseDir {AUTO, LTR, RTL};
bool isTransparentMark(uint32_t cp){return cp==0x05b4;}
}
const char* resolveVisualText(const char* s,std::string&,BidiUtils::BidiBaseDir){return s;}
struct EpdFontFamily {
  enum Style { REGULAR=0, SUP=4, SUB=8, SMALL_CAPS=16 };
  std::map<uint32_t,EpdGlyph> glyphs;
  bool hasCodepoint(uint32_t cp)const{return glyphs.count(cp);}
  const EpdGlyph* getGlyph(uint32_t cp, Style=REGULAR)const {
    auto it=glyphs.find(cp);return it==glyphs.end()?nullptr:&it->second;
  }
  const EpdGlyph*getGlyphMetrics(uint32_t cp,EpdGlyph&,Style s)const{return getGlyph(cp,s);}
  int getKerning(uint32_t,uint32_t,Style)const{return 0;}
  uint32_t applyLigatures(uint32_t cp,const char*& next,Style)const{
    if (cp=='f' && *next=='i'){++next;return 0xfb01;}return cp;
  }
};
struct Cache{bool scanning=false;int scans=0;bool isScanning(){return scanning;}
  void recordText(const char*,int,EpdFontFamily::Style){++scans;}};
struct GfxRenderer{
  std::map<int,EpdFontFamily>fontMap;
  Cache*fontCacheManager_=nullptr;int renderMode=0;
  mutable bool metadataOnly=false;mutable std::vector<std::pair<int,int>> ink;
  int resolveTextFontId(int id,const char* text,EpdFontFamily::Style)const{return *text=='~'?2:id;}
  int getFontAscenderSize(int id)const{return id==2?18:10;}
  int getLineHeight(int id)const{return id==2?24:14;}
  void ensureSdGlyphsResident(int,const char*,EpdFontFamily::Style,bool metadata)const{metadataOnly=metadata;}
  void drawText(int,int,int,const char*,bool,EpdFontFamily::Style,BidiUtils::BidiBaseDir,int8_t)const;
  void drawOrMeasureText(int,int,int,const char*,bool,EpdFontFamily::Style,BidiUtils::BidiBaseDir,int8_t,TextVerticalBounds*)const;
  void renderCharScaled(const EpdFontFamily& f,uint32_t cp,int,int y,bool,EpdFontFamily::Style s,int n,int d)const {
    auto*g=f.getGlyph(cp,s);if(g && g->width && g->height){
      int top=y-g->top*n/d;ink.push_back({top,top+(g->height*n+d-1)/d});
    }
  }
};
enum class TextRotation {None};
template<TextRotation> void renderCharImpl(const GfxRenderer&r,int,const EpdFontFamily&f,uint32_t cp,int,int y,bool,EpdFontFamily::Style s){
  auto*g=f.getGlyph(cp,s);if(g && g->width && g->height)r.ink.push_back({y-g->top,y-g->top+g->height});
}
"""
fixture = fixture.replace("  std::map<int,EpdFontFamily>fontMap;", bound + "\n  std::map<int,EpdFontFamily>fontMap;")
main = r"""
int main(){
  GfxRenderer r;Cache cache;r.fontCacheManager_=&cache;
  for(int id:{1,2}){
    for(uint32_t cp:{'h','H','f','l','j','g','(',')','[',']','a','A','~',' '}) {
      EpdGlyph g{};g.top=cp=='A'?11:7;g.height=cp=='g'?10:7;g.width=cp==' '?0:5;g.advanceX=96;
      r.fontMap[id].glyphs[cp]=g;
    }
    EpdGlyph accent{};accent.top=14;accent.width=2;accent.height=3;
    r.fontMap[id].glyphs[0x0301]=accent;r.fontMap[id].glyphs[0x05b4]=accent;
    accent.top=9;accent.height=12;r.fontMap[id].glyphs[0xfb01]=accent;
  }
  const auto dir=BidiUtils::BidiBaseDir::AUTO;
  for(auto style:{EpdFontFamily::REGULAR,EpdFontFamily::SUP,EpdFontFamily::SUB,EpdFontFamily::SMALL_CAPS})
    for(auto text:{""," ","?","h","A","a","fig","g\xcc\x81","h\xd6\xb4","~g","fi"}){
      r.ink.clear();cache.scanning=true;
      auto b=r.getTextVerticalBounds(1,text,style,dir,2);
      assert(r.ink.empty() && cache.scans==0);
      if (*text=='~')assert(r.metadataOnly);
      cache.scanning=false;
      r.drawText(1,5,30,text,true,style,dir,2);
      if(r.ink.empty()){assert(b.top==0 && b.bottom==0);continue;}
      int top=r.ink[0].first,bottom=r.ink[0].second;
      for(auto [a,z]:r.ink){top=std::min(top,a);bottom=std::max(bottom,z);}
      assert(b.top==top-30 && b.bottom==bottom-30);
    }
  GfxRenderer::TextVerticalBounds body,extent;
  assert(r.getLatinBodyBounds(1,body,extent));assert(body.top==3 && body.bottom==10);
  assert(extent.bottom==13);r.fontMap[1].glyphs.erase('h');assert(!r.getLatinBodyBounds(1,body,extent));
}
"""
defs = src[src.index("constexpr int SMALL_CAPS_SCALE_NUM"):src.index("}  // namespace")]
defs += method("constexpr int trackingBetween")
for signature in ("void GfxRenderer::drawText(", "GfxRenderer::TextVerticalBounds GfxRenderer::getTextVerticalBounds(",
                  "bool GfxRenderer::getLatinBodyBounds(", "void GfxRenderer::drawOrMeasureText("):
    defs += "\n" + method(signature)
with tempfile.TemporaryDirectory() as scratch:
    program = Path(scratch) / "bounds.cpp"
    executable = Path(scratch) / "bounds"
    program.write_text(fixture + defs + main)
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-I", str(repo / "lib/Utf8"),
                    "-I", str(repo / "lib/EpdFont"), str(program), str(repo / "lib/Utf8/Utf8.cpp"),
                    "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
