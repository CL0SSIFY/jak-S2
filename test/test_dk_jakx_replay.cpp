// Jak X (AI-assisted): host replay of the native tfrag / tie / shrub CPU halves on one Jak X frame.
// DK_JAKX_REPLAY_DIR = a folder with dk_replay.dma (FixedChunkDmaCopier dump of one frame) and
// counts.txt ("bucket draws triangles name" per line, what the OpenGL renderer drew for that same
// frame). Needs out/jakx/fr3. Skipped without the folder.

#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "common/versions/versions.h"

#include "game/graphics/deko3d_renderer/ShrubDk.h"
#include "game/graphics/deko3d_renderer/TFragmentDk.h"
#include "game/graphics/deko3d_renderer/TieDk.h"
#include "game/graphics/opengl_renderer/background/background_common.h"
#include "game/graphics/opengl_renderer/buckets.h"

#include "gtest/gtest.h"

bool dk_replay_load_from(const std::string& dir,
                         const char* game,
                         std::vector<u8>* chain,
                         u32* start_offset);  // test_dk_tfrag_replay.cpp

TEST(JakXPlants, DistanceTable) {
  float fade_start = 0, gone = 0;
  ASSERT_TRUE(dkshrub::plant_distance("kcro-cattails-04-strip.mb", &fade_start, &gone));
  EXPECT_FLOAT_EQ(fade_start, 100.f * 4096.f);
  EXPECT_FLOAT_EQ(gone, 200.f * 4096.f);
  EXPECT_FALSE(dkshrub::plant_distance("not-a-plant.mb", &fade_start, &gone));
}

namespace {
struct Count {
  int draws = 0;
  int tris = 0;
};
int level_bucket(jakx::BucketId a, jakx::BucketId b, int level) {
  return (int)a + ((int)b - (int)a) * level;
}
std::map<int, int> draws_per_range(const dktf::FrameDraws& f) {
  std::map<int, int> out;
  for (const auto& d : f.draws) {
    out[d.range]++;
  }
  return out;
}
}  // namespace

TEST(JakXReplay, NativeWorldDrawsWhatOpenGLDraws) {
  using B = jakx::BucketId;
  const char* dir = std::getenv("DK_JAKX_REPLAY_DIR");
  std::vector<u8> chain;
  u32 start = 0;
  if (!dir || !dk_replay_load_from(dir, "jakx", &chain, &start)) {
    GTEST_SKIP() << "no Jak X frame (DK_JAKX_REPLAY_DIR)";
  }
  std::map<int, Count> gl;
  std::ifstream in(std::string(dir) + "/counts.txt");
  for (std::string line; std::getline(in, line);) {
    std::istringstream s(line);
    int bucket;
    Count c;
    s >> bucket >> c.draws >> c.tris;
    gl[bucket] = c;
  }
  ASSERT_FALSE(gl.empty());

  dktf::set_game(GameVersion::JakX);
  dktie::set_game(GameVersion::JakX);
  dkshrub::set_game(GameVersion::JakX);
  dktf::capture_chain(chain.data(), start);
  dktie::capture_chain(chain.data(), start);
  dkshrub::capture_chain(chain.data(), start);
  for (int i = 0; i < 4; i++) {
    dktf::build_frame(nullptr);
    dktie::build_frame(nullptr);
    dkshrub::build_frame(nullptr);
  }

  const auto& tf = dktf::frame_draws();
  const auto& tie = dktie::frame_draws();
  const auto& sh = dkshrub::frame_draws();
  auto ntf = draws_per_range(tf), ntie = draws_per_range(tie), nsh = draws_per_range(sh);
  int gl_tf_tris = 0, gl_draws = 0;
  for (int n = 0; n < jakx::BACKGROUND_LEVEL_MAX; n++) {
    const int normal = level_bucket(B::TFRAG_L0_TFRAG_VP0, B::TFRAG_L1_TFRAG_VP0, n);
    const int trans = level_bucket(B::TFRAG_L0_ALPHA_VP0, B::TFRAG_L1_ALPHA_VP0, n);
    // OpenGL counts the second draw of an alpha-failed one too, the native list flags it
    int second[12] = {};
    for (const auto& d : tf.draws) {
      second[d.range] += d.afail_second;
    }
    EXPECT_EQ(ntf[n] + second[n], gl[normal].draws) << "tfrag level " << n;
    EXPECT_EQ(ntf[6 + n] + second[6 + n], gl[trans].draws) << "tfrag trans level " << n;
    gl_tf_tris += gl[normal].tris + gl[trans].tris;
    const std::pair<B, B> kTie[6] = {{B::TIE_L0_TFRAG_VP0, B::TIE_L1_TFRAG_VP0},
                                     {B::ETIE_L0_TFRAG_VP0, B::ETIE_L1_TFRAG_VP0},
                                     {B::TIE_L0_ALPHA_VP0, B::TIE_L1_ALPHA_VP0},
                                     {B::ETIE_L0_ALPHA_VP0, B::ETIE_L1_ALPHA_VP0},
                                     {B::TIE_L0_WATER_VP0, B::TIE_L1_WATER_VP0},
                                     {B::ETIE_L0_WATER_VP0, B::ETIE_L1_WATER_VP0}};
    for (int k = 0; k < 6; k++) {
      const int b = level_bucket(kTie[k].first, kTie[k].second, n);
      EXPECT_EQ(ntie[6 * n + k], gl[b].draws) << "tie level " << n << " category " << k;
      gl_draws += gl[b].draws;
    }
    const int shrub = level_bucket(B::SHRUB_L0_SHRUB_VP0, B::SHRUB_L1_SHRUB_VP0, n);
    EXPECT_LE(nsh[n], gl[shrub].draws) << "shrub level " << n;  // OpenGL does not cull plants
    std::printf("jakx level %d: ground %d+%d, plants %d of %d\n", n, ntf[n], ntf[6 + n], nsh[n],
                gl[shrub].draws);
  }
  EXPECT_EQ((int)tf.tris, gl_tf_tris);
  EXPECT_GT(tf.draws.size(), 0u);
  EXPECT_EQ(tf.dropped + tie.dropped + sh.dropped, 0u);
  for (const auto* f : {&tf, &tie, &sh}) {
    for (const auto& c : f->cams) {
      EXPECT_FLOAT_EQ(c.hvdf_off.x(), 2048.f);  // one view: centred, so no camera shift
      EXPECT_FLOAT_EQ(c.hvdf_off.y(), 2048.f);
    }
    for (const auto& d : f->draws) {
      EXPECT_NE(d.vert_gpu, 0u);
      EXPECT_NE(d.tod_id, 0u);
      EXPECT_LT(d.cam, f->cams.size());
    }
  }
  int occ = 0;
  for (int n = 0; n < jakx::BACKGROUND_LEVEL_MAX; n++) {
    occ += dktf::occlusion_string(n) != nullptr;
  }
  std::printf("jakx: ground %zu draws %u tris, buildings %zu draws (%d in OpenGL) %u tris, plants "
              "%zu draws %u tris, fog %u %u %u, %d levels with occlusion\n",
              tf.draws.size(), tf.tris, tie.draws.size(), gl_draws, tie.tris, sh.draws.size(),
              sh.tris, tf.fog_rgba[0], tf.fog_rgba[1], tf.fog_rgba[2], occ);
  // plant distance: a longer one never draws less, and every plant that is left out is beyond it
  u32 last = 0;
  for (float scale : {0.25f, 1.f, 1.5f, 100.f, 0.f}) {
    dkshrub::set_distance_scale(scale);
    dkshrub::build_frame(nullptr);
    const u32 tris = dkshrub::frame_draws().tris;
    std::printf("jakx: plants at %.2f x the PS2 distance: %u tris\n", scale, tris);
    EXPECT_GE(tris, last);
    last = tris;
    for (const auto& d : dkshrub::frame_draws().draws) {
      EXPECT_EQ(d.fade_slope > 0.f, scale > 0.f);  // every plant type is in the table
    }
  }
  dkshrub::set_distance_scale(1.5f);
  dktf::set_game(GameVersion::Jak1);  // the other replay tests expect the default tables
  dktie::set_game(GameVersion::Jak1);
  dkshrub::set_game(GameVersion::Jak1);
}
