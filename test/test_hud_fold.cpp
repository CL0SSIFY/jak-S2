// Jak X HUD drawn once instead of twice (AI-assisted).
#include "game/graphics/opengl_renderer/hud_fold.h"

#include "gtest/gtest.h"

namespace {
struct V {
  float xyzf[4];
};
void quad(std::vector<V>* o, float x, float y, float s, float z) {
  for (auto [dx, dy] : {std::pair{0.f, 0.f}, {0.f, s}, {s, s}, {s, s}, {s, 0.f}, {0.f, 0.f}}) {
    o->push_back({{x + dx, y + dy, z, 0}});
  }
}
hud_fold::Batch one(float x, float y, float s, float z) {
  std::vector<V> v;
  quad(&v, x, y, s, z);
  return hud_fold::make_batch(v.data(), (int)v.size());
}
}  // namespace

TEST(HudFold, Decide) {
  std::vector<bool> f;
  // a later picture behind the first one at the same place needs its exact depth
  hud_fold::decide({one(0, 0, 4, 0.99f), one(1, 1, 1, 0.95f)}, &f);
  EXPECT_EQ(f, (std::vector<bool>{false, true}));
  // in front, or somewhere else (touching edges do not overlap): one draw is enough
  hud_fold::decide({one(0, 0, 4, 0.95f), one(1, 1, 1, 0.99f)}, &f);
  EXPECT_EQ(f, (std::vector<bool>{true, true}));
  hud_fold::decide({one(0, 0, 4, 0.99f), one(4, 0, 4, 0.95f)}, &f);
  EXPECT_EQ(f, (std::vector<bool>{true, true}));
  // tags over other cars stay as they are
  hud_fold::decide({one(0, 0, 4, 0.01f)}, &f);
  EXPECT_FALSE(f[0]);
}

TEST(HudFold, InsideOneDraw) {
  std::vector<V> v;
  quad(&v, 0, 0, 4, 0.99f);
  quad(&v, 1, 1, 4, 0.995f);  // shadow, then text in front of it
  EXPECT_TRUE(hud_fold::make_batch(v.data(), (int)v.size()).self_ok);
  quad(&v, 2, 2, 4, 0.95f);  // behind both
  EXPECT_FALSE(hud_fold::make_batch(v.data(), (int)v.size()).self_ok);
}
