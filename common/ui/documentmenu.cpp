#include "documentmenu.h"
#include "safearea.h"

#include "world/objects/interactive.h"
#include "world/objects/npc.h"
#include "utils/gthfont.h"
#include "utils/keycodec.h"
#include "gothic.h"

using namespace Tempest;

DocumentMenu::DocumentMenu(const KeyCodec& key)
  :keycodec(key) {
  setFocusPolicy(NoFocus);
  cursor = Resources::loadTexture("U.TGA");
  }

bool DocumentMenu::PageMask::isOpaque(int x, int y) const {
  if(!valid || x<0 || y<0 || x>=w || y>=h)
    return false;
  const size_t bit = size_t(y)*size_t(w)+size_t(x);
  return (opaque[bit>>3] & (uint8_t(1)<<(bit&7)))!=0;
  }

void DocumentMenu::show(const DocumentMenu::Show &doc) {
  document = doc;
  pageMasks.clear();
  pageMasks.reserve(document.pages.size());
  for(auto& i:document.pages) {
    PageMask mask;
    auto pm = Resources::loadTexturePixmap((i.flg&F_Backgr) ? i.img : document.img);
    if(!pm.isEmpty() && pm.w()>0 && pm.h()>0 && pm.format()==TextureFormat::RGBA8) {
      mask.w = int(pm.w());
      mask.h = int(pm.h());
      const size_t pixels = size_t(mask.w)*size_t(mask.h);
      mask.opaque.assign((pixels+7)/8,0);
      const auto* rgba = static_cast<const uint8_t*>(pm.data());
      for(size_t p=0;p<pixels;++p) {
        if(rgba[p*4+3]>=32)
          mask.opaque[p>>3] |= uint8_t(1)<<(p&7);
        }
      mask.valid = true;
      }
    pageMasks.push_back(std::move(mask));
    }
  active   = true;
  update();
  }

void DocumentMenu::close() {
  if(!active)
    return;
  active=false;
  pageMasks.clear();

  if(auto pl = Gothic::inst().player())
    pl->setInteraction(nullptr);
  }

void DocumentMenu::keyDownEvent(KeyEvent &e) {
  if(!active){
    e.ignore();
    return;
    }

  if(e.key!=Event::K_ESCAPE && keycodec.tr(e)!=KeyCodec::Inventory){
    e.ignore();
    return;
    }
  close();
  }

void DocumentMenu::keyUpEvent(KeyEvent&) {
  }

void DocumentMenu::computeLayout(float& scale, float& k, int& x, int& y) const {
  scale = Gothic::interfaceScale(this);
  float mw = 0, mh = 0;
  for(auto& i:document.pages) {
    auto back = Resources::loadTexture((i.flg&F_Backgr) ? i.img : document.img);
    if(!back)
      continue;
    mw += float(back->w())*scale;
    mh = std::max(mh,float(back->h())*scale);
    }

  k = std::min(1.f,float(800.f+float(document.margins.xMargin()))*scale/std::max(mw,1.f));
  x = SafeArea::center(w(),int(k*mw),margins().left,margins().right);
  y = SafeArea::center(h(),int(mh),margins().top,margins().bottom);
  }

bool DocumentMenu::hasPageAt(Point pos) const {
  if(!active)
    return false;

  float scale = 0, k = 0;
  int   x = 0, y = 0;
  computeLayout(scale,k,x,y);

  for(size_t idx=0;idx<document.pages.size();++idx) {
    auto& i    = document.pages[idx];
    auto  back = Resources::loadTexture((i.flg&F_Backgr) ? i.img : document.img);
    if(!back)
      continue;
    const int pw = int(k*scale*float(back->w()));
    const int ph = int(  scale*float(back->h()));
    if(Rect(x,y,pw,ph).contains(pos)) {
      if(idx>=pageMasks.size() || !pageMasks[idx].valid)
        return true;
      const int tx = int(int64_t(pos.x-x)*pageMasks[idx].w/std::max(pw,1));
      const int ty = int(int64_t(pos.y-y)*pageMasks[idx].h/std::max(ph,1));
      if(pageMasks[idx].isOpaque(tx,ty))
        return true;
      }
    x += pw;
    }
  return false;
  }

void DocumentMenu::paintEvent(PaintEvent &e) {
  if(!active)
    return;

  float scale = 0, k = 0;
  int   x = 0, y = 0;
  computeLayout(scale,k,x,y);
  auto  pl = Gothic::inst().player();

  Painter p(e);
  for(auto& i:document.pages) {
    const GthFont* fnt = nullptr;
    if(i.flg&F_Font)
      fnt = &Resources::font(i.font, Resources::FontType::Normal, scale); else
      fnt = &Resources::font(document.font, Resources::FontType::Normal, scale);
    if(fnt==nullptr)
      fnt = &Resources::font(scale);
    auto back = Resources::loadTexture((i.flg&F_Backgr) ? i.img : document.img);
    if(!back)
      continue;

    auto mgr = (i.flg&F_Margin) ? i.margins : document.margins;
    mgr.left   = int(float(mgr.left)  *scale);
    mgr.right  = int(float(mgr.right) *scale);
    mgr.top    = int(float(mgr.top)   *scale);
    mgr.bottom = int(float(mgr.bottom)*scale);

    const int w = int(k*scale*float(back->w()));
    const int h = int(  scale*float(back->h()));

    p.setBrush(*back);
    p.drawRect(x,y,w,h,
               0,0,back->w(),back->h());

    p.setBrush(Color(0.04f,0.04f,0.04f,1));

    fnt->drawText(p,x+mgr.left,
                  y+mgr.top+fnt->pixelSize(),
                  w - mgr.xMargin(),
                  h - mgr.yMargin(),
                  i.text, Tempest::AlignLeft);

    if(document.showPlayer && cursor!=nullptr && pl!=nullptr) {
      auto  pos = pl->position();
      float wx  = (pos.x-float(document.wbounds.x))/float(document.wbounds.w);
      float wy  = (pos.z-float(document.wbounds.y))/float(document.wbounds.h);

      p.setBrush(*cursor);
      int cx = x+int(wx*float(w));
      int cy = y+int(wy*float(h));

      p.pushState();
      p.translate(cx,cy);
      p.rotate(-pl->rotation()-90);
      p.drawRect(-cursor->w()/2,-cursor->h()/2, cursor->w(),cursor->h());
      p.popState();
      }
    x+=w;
    }
  }
