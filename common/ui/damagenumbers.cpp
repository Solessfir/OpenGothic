#include "damagenumbers.h"

#include <Tempest/Application>

#include <algorithm>
#include <cmath>
#include <mutex>
#include <vector>

#include "utils/gthfont.h"
#include "utils/string_frm.h"
#include "world/objects/npc.h"
#include "gothic.h"
#include "resources.h"

using namespace Tempest;

namespace {

struct Entry {
  Vec3     pos;
  int32_t  value = 0;
  uint64_t start = 0;
  float    drift = 0;
  bool     taken = false;
  };

constexpr uint64_t lifeTime   = 1200;
constexpr size_t   maxEntries = 40;

std::mutex         entriesSync;
std::vector<Entry> entries;
uint32_t           counter = 0;

}

void DamageNumbers::onHit(const Npc& victim, const Npc& attacker, int32_t value) {
  if(value<=0 || Gothic::settingsGetI("GAME","damageNumbers")==0)
    return;
  const bool taken = victim.isPlayer();
  if(!taken && !attacker.isPlayer())
    return;

  Entry e;
  e.pos   = victim.centerPosition();
  e.pos.y += 60.f;
  e.value = value;
  e.start = Application::tickCount();
  e.taken = taken;

  std::lock_guard<std::mutex> guard(entriesSync);
  // Spread the numbers of quick hits sideways, so they do not cover each other
  e.drift = float(int(counter%5)-2)*14.f;
  ++counter;
  entries.push_back(e);
  if(entries.size()>maxEntries)
    entries.erase(entries.begin());
  }

void DamageNumbers::paint(Painter& p, const Matrix4x4& vp, int w, int h, float scale) {
  const uint64_t now = Application::tickCount();

  std::lock_guard<std::mutex> guard(entriesSync);
  entries.erase(std::remove_if(entries.begin(),entries.end(),[now](const Entry& e) { return now-e.start>lifeTime; }),
                entries.end());

  for(auto& e:entries) {
    const float t     = float(now-e.start)/float(lifeTime);
    const float rise  = 140.f*(1.f-(1.f-t)*(1.f-t));
    const float alpha = t<0.6f ? 1.f : std::max(0.f,1.f-(t-0.6f)/0.4f);

    auto  pos = e.pos;
    float pw  = 1.f;
    pos.y += rise;
    pos.x += e.drift*t;
    vp.project(pos.x,pos.y,pos.z,pw);
    if(pw<=0.f)
      continue;
    pos /= pw;
    if(std::abs(pos.x)>1.2f || std::abs(pos.y)>1.2f)
      continue;

    GthFont fnt = Resources::font(e.taken ? Resources::FontType::Red : Resources::FontType::Normal,1.5f*scale);
    fnt.fade(alpha);
    string_frm text(e.taken ? "-" : "",e.value);
    const auto ts = fnt.textSize(text);
    fnt.drawText(p,int((0.5f*pos.x+0.5f)*float(w))-ts.w/2,int((0.5f*pos.y+0.5f)*float(h)),text);
    }
  }
