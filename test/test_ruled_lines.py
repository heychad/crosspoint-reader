"""Compare the production one-bit ruler with a per-pixel reference."""
import os
from pathlib import Path
import subprocess
import tempfile

repo = Path(__file__).resolve().parents[1]
gfx = (repo / "lib/GfxRenderer/GfxRenderer.cpp").read_text()


def function(signature):
    start = gfx.index(signature)
    return gfx[start:gfx.index("\n}", start) + 2]


definitions = "\n".join(function(signature) for signature in [
    "static inline void rotateCoordinates(",
    "bool GfxRenderer::isPixelBlack(",
    "bool GfxRenderer::hasBlackPixels(",
    "void GfxRenderer::drawRuledLine(",
    "void GfxRenderer::drawPixel(",
])
fixture = r"""
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#define LOG_ERR(...) ((void)0)
struct GfxRenderer {
  enum Orientation {Portrait, LandscapeClockwise, PortraitInverted, LandscapeCounterClockwise};
  enum RenderMode {BW, Gray};
  Orientation orientation = Portrait;
  RenderMode renderMode = BW;
  const int panelWidth=80, panelHeight=64, panelWidthBytes=10;
  std::array<uint8_t,640> panel, strip;
  uint8_t *frameBuffer=panel.data(), *_stripBuf=strip.data();
  bool scanning=false, _stripActive=false;
  int _stripY0=7, _stripRows=32;
  int clipLeft_=0, clipRight_=80, clipTop_=0, clipBottom_=80;
  bool isFontCacheScanning() const {return scanning;}
  bool portrait() const {return orientation==Portrait || orientation==PortraitInverted;}
  int getScreenWidth() const {return portrait()?panelHeight:panelWidth;}
  int getScreenHeight() const {return portrait()?panelWidth:panelHeight;}
  int getWriteOriginY() const {return _stripActive?_stripY0:0;}
  int getWriteRows() const {return _stripActive?_stripRows:panelHeight;}
  uint8_t* getWriteTarget() const {return _stripActive?_stripBuf:frameBuffer;}
  bool isPixelBlack(int,int) const;
  bool hasBlackPixels(int,int,int,int) const;
  void drawPixel(int,int,bool=true) const;
  void drawRuledLine(int,int,int,uint8_t) const;
};
"""
oracle = r"""
int main() {
  for (int orientation=0; orientation<4; ++orientation)
    for (bool band : {false,true})
      for (int y : {-1,0,8,32,62,79,80})
        for (int shade=0; shade<=4; ++shade)
          for (int pass=0; pass<3; ++pass) {
            GfxRenderer r;
            r.orientation=static_cast<GfxRenderer::Orientation>(orientation);
            r.renderMode=pass==1?GfxRenderer::Gray:GfxRenderer::BW;
            r.scanning=pass==2;
            r._stripActive=band;
            r.panel.fill(255);
            r.strip.fill(255);
            int left=(y%2==0)?3:-3, right=r.getScreenWidth()+2;
            for(int x : {2,8,15,31,34,66})
              for(int dy : {-2,1}) r.drawPixel(x,y+dy);
            const auto sourcePanel=r.panel, sourceStrip=r.strip;
            auto expectedPanel=sourcePanel, expectedStrip=sourceStrip;
            auto& expected=band?expectedStrip:expectedPanel;
            const auto& source=band?sourceStrip:sourcePanel;
            auto physical=[&](int x,int ly,int& index,int& mask) {
              if (x<0 || ly<0 || x>=r.getScreenWidth() || ly>=r.getScreenHeight()) return false;
              int px,py;
              rotateCoordinates(r.orientation,x,ly,&px,&py,r.panelWidth,r.panelHeight);
              py-=r.getWriteOriginY();
              if (py<0 || py>=r.getWriteRows()) return false;
              index=py*r.panelWidthBytes+px/8; mask=128>>(px%8);
              return true;
            };
            if (shade>=1 && shade<=3 && pass==0)
              for(int x=std::max(0,left); x<std::min(right,r.getScreenWidth()); x+=1<<(3-shade)) {
                bool ink=false;
                int index,mask;
                for(int dx=-2; dx<=2; ++dx)
                  for(int dy=-2; dy<=2; ++dy)
                    if(physical(x+dx,y+dy,index,mask) && !(source[index]&mask)) ink=true;
                if(!ink && physical(x,y,index,mask)) expected[index]&=~mask;
              }
            r.drawRuledLine(left,right,y,shade);
            assert(expectedPanel==r.panel && expectedStrip==r.strip);
          }
}
"""
with tempfile.TemporaryDirectory() as scratch:
    program = Path(scratch) / "ruled.cpp"
    executable = Path(scratch) / "ruled"
    program.write_text(fixture + definitions + oracle)
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", str(program), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
