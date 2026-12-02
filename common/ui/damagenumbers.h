#pragma once

#include <Tempest/Matrix4x4>
#include <Tempest/Painter>

#include <cstdint>

class Npc;

// Damage the hero deals or takes, rising over the victim in the game font
class DamageNumbers final {
  public:
    static void onHit(const Npc& victim, const Npc& attacker, int32_t value);
    static void paint(Tempest::Painter& p, const Tempest::Matrix4x4& vp, int w, int h, float scale);
  };
