#include "launcher_ui.h"

// Only the multi-game NRO (and the host preview, -DLAUNCHER_UI_PREVIEW) needs this.
#if defined(SWITCH_GAME_MULTI) || defined(LAUNCHER_UI_PREVIEW)

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

// Private copy of stb_image: SDL2 links its own non-static one, so keep ours internal.
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_GIF
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#include "third-party/stb_image/stb_image.h"

#include "game/switch/launcher/launcher_assets.h"

namespace launcher {
namespace {

// Layout (1920x1080). Tile size must match scripts/switch/gen_launcher_assets.py.
constexpr int kTileW = 456, kTileH = 640;
constexpr int kTileGap = 44, kTileY = 222;
constexpr int kTileX0 = (kScreenW - (kNumGames * kTileW + (kNumGames - 1) * kTileGap)) / 2;
constexpr int kTileRadius = 12;
constexpr int kMargin = 72;
constexpr int kRingGap = 7, kRingWidth = 6, kRingRadius = kTileRadius + kRingGap + kRingWidth;
constexpr int kShadow = 28;
constexpr uint8_t kAccent[3] = {64, 196, 255};  // selection outline
const char* const kGameIds[kNumGames] = {"jak1", "jak2", "jak3"};

struct Image {
  int w = 0, h = 0;
  std::vector<uint32_t> px;  // R | G<<8 | B<<16 | A<<24
  bool ok() const { return w > 0; }
};

inline uint32_t pack(int r, int g, int b, int a) {
  return (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | ((uint32_t)a << 24);
}

Image from_stbi(unsigned char* data, int w, int h) {
  Image im;
  if (!data) {
    return im;
  }
  im.w = w;
  im.h = h;
  im.px.resize((size_t)w * h);
  std::memcpy(im.px.data(), data, im.px.size() * 4);
  stbi_image_free(data);
  return im;
}

Image decode(const unsigned char* bytes, size_t n) {
  int w = 0, h = 0, c = 0;
  unsigned char* data = stbi_load_from_memory(bytes, (int)n, &w, &h, &c, 4);  // sets w, h first
  return from_stbi(data, w, h);
}

Image load_file(const char* path) {
  int w = 0, h = 0, c = 0;
  // Covers are user files: check the size before decoding so a huge or corrupt image can't
  // cost hundreds of MB; anything unusual just falls back to the built-in tile.
  if (!stbi_info(path, &w, &h, &c) || w <= 0 || h <= 0 || w > 4096 || h > 4096) {
    return Image{};
  }
  unsigned char* data = stbi_load(path, &w, &h, &c, 4);
  return from_stbi(data, w, h);
}

// Scale `src` to cover dw x dh (crop the overflow, centred), bilinear.
Image cover_fit(const Image& src, int dw, int dh) {
  Image out;
  out.w = dw;
  out.h = dh;
  out.px.resize((size_t)dw * dh);
  const float s = std::max((float)dw / src.w, (float)dh / src.h);
  const float ox = (src.w * s - dw) * 0.5f, oy = (src.h * s - dh) * 0.5f;
  for (int y = 0; y < dh; y++) {
    const float sy = std::clamp((y + oy + 0.5f) / s - 0.5f, 0.f, (float)src.h - 1);
    const int y0 = (int)sy, y1 = std::min(y0 + 1, src.h - 1);
    const float fy = sy - y0;
    for (int x = 0; x < dw; x++) {
      const float sx = std::clamp((x + ox + 0.5f) / s - 0.5f, 0.f, (float)src.w - 1);
      const int x0 = (int)sx, x1 = std::min(x0 + 1, src.w - 1);
      const float fx = sx - x0;
      const uint32_t p00 = src.px[y0 * src.w + x0], p10 = src.px[y0 * src.w + x1];
      const uint32_t p01 = src.px[y1 * src.w + x0], p11 = src.px[y1 * src.w + x1];
      int ch[4];
      for (int k = 0; k < 4; k++) {
        const int sh = k * 8;
        const float a = ((p00 >> sh) & 255) * (1 - fx) + ((p10 >> sh) & 255) * fx;
        const float b = ((p01 >> sh) & 255) * (1 - fx) + ((p11 >> sh) & 255) * fx;
        ch[k] = (int)(a * (1 - fy) + b * fy + 0.5f);
      }
      out.px[y * dw + x] = pack(ch[0], ch[1], ch[2], ch[3]);
    }
  }
  return out;
}

// Signed distance to a rounded rectangle centred at the origin (half size hw, hh, radius r).
inline float rr_dist(float px, float py, float hw, float hh, float r) {
  const float qx = std::fabs(px) - hw + r, qy = std::fabs(py) - hh + r;
  const float ox = std::max(qx, 0.f), oy = std::max(qy, 0.f);
  return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.f) - r;
}

void round_corners(Image& im, int r) {
  const float hw = im.w * 0.5f, hh = im.h * 0.5f;
  for (int y = 0; y < im.h; y++) {
    if (y >= r && y < im.h - r) {
      continue;  // only the corner rows can be affected
    }
    for (int x = 0; x < im.w; x++) {
      const float d = rr_dist(x + 0.5f - hw, y + 0.5f - hh, hw, hh, (float)r);
      const float cov = std::clamp(0.5f - d, 0.f, 1.f);
      uint32_t& p = im.px[y * im.w + x];
      p = (p & 0x00ffffff) | ((uint32_t)((p >> 24) * cov) << 24);
    }
  }
}

Image make_shadow() {
  Image im;
  im.w = kTileW + 2 * kShadow;
  im.h = kTileH + 2 * kShadow;
  im.px.resize((size_t)im.w * im.h);
  const float hw = kTileW * 0.5f, hh = kTileH * 0.5f;
  for (int y = 0; y < im.h; y++) {
    for (int x = 0; x < im.w; x++) {
      const float d = rr_dist(x + 0.5f - im.w * 0.5f, y + 0.5f - im.h * 0.5f - 8, hw, hh, kTileRadius);
      const float t = std::clamp(1.f - d / kShadow, 0.f, 1.f);
      im.px[y * im.w + x] = pack(0, 0, 0, (int)(t * t * 120));
    }
  }
  return im;
}

Image make_ring() {
  const int pad = kRingGap + kRingWidth;
  Image im;
  im.w = kTileW + 2 * pad;
  im.h = kTileH + 2 * pad;
  im.px.resize((size_t)im.w * im.h);
  const float hw = im.w * 0.5f, hh = im.h * 0.5f;
  for (int y = 0; y < im.h; y++) {
    for (int x = 0; x < im.w; x++) {
      const float d = rr_dist(x + 0.5f - hw, y + 0.5f - hh, hw, hh, kRingRadius);
      // inside the outer edge and outside (outer - width)
      const float cov = std::clamp(0.5f - d, 0.f, 1.f) * std::clamp(d + kRingWidth + 0.5f, 0.f, 1.f);
      im.px[y * im.w + x] = pack(kAccent[0], kAccent[1], kAccent[2], (int)(cov * 255));
    }
  }
  return im;
}

struct Assets {
  Image tile[kNumGames], title[kNumGames], sub[kNumGames], loading[kNumGames];
  Image hints, not_installed, avatar, credit, shadow, ring;
  std::vector<uint32_t> background;
  bool up = false;
} g;

void build_background() {
  g.background.resize((size_t)kScreenW * kScreenH);
  // Quiet charcoal gradient with a faint lift behind the tile row.
  for (int y = 0; y < kScreenH; y++) {
    const float t = (float)y / (kScreenH - 1);
    for (int x = 0; x < kScreenW; x++) {
      const float dx = (x - kScreenW * 0.40f) / (kScreenW * 0.75f);
      const float dy = (y - kScreenH * 0.45f) / (kScreenH * 0.80f);
      const float glow = std::max(0.f, 1.f - (dx * dx + dy * dy)) * 10.f;
      // ordered dither breaks up banding on the shallow gradient
      const float dith = (((x ^ y) & 3) - 1.5f) * 0.35f;
      const float r = 46 - 22 * t + glow + dith, gg = 47 - 22 * t + glow + dith,
                  b = 53 - 23 * t + glow * 1.1f + dith;
      g.background[y * kScreenW + x] = pack((int)r, (int)gg, (int)b, 255);
    }
  }
}

// Alpha-blend `im` (straight alpha) at (x, y), optionally scaling its RGB by `bright`.
void blit(uint32_t* dst, int stride, const Image& im, int x, int y, float bright = 1.f,
          float alpha = 1.f) {
  if (!im.ok()) {
    return;
  }
  const int bm = (int)(bright * 256), am = (int)(alpha * 256);
  for (int j = 0; j < im.h; j++) {
    const int dy = y + j;
    if (dy < 0 || dy >= kScreenH) {
      continue;
    }
    uint32_t* row = dst + (size_t)dy * stride;
    const uint32_t* srow = im.px.data() + (size_t)j * im.w;
    for (int i = 0; i < im.w; i++) {
      const int dx = x + i;
      if (dx < 0 || dx >= kScreenW) {
        continue;
      }
      const uint32_t s = srow[i];
      const int a = (int)((s >> 24) * am) >> 8;
      if (a == 0) {
        continue;
      }
      const uint32_t d = row[dx];
      int c[3];
      for (int k = 0; k < 3; k++) {
        const int sv = ((int)((s >> (k * 8)) & 255) * bm) >> 8;
        const int dv = (d >> (k * 8)) & 255;
        c[k] = dv + (((std::min(sv, 255) - dv) * a) >> 8);
      }
      row[dx] = pack(c[0], c[1], c[2], 255);
    }
  }
}

void fill_dim(uint32_t* dst, int stride, int keep_256) {
  for (int y = 0; y < kScreenH; y++) {
    uint32_t* row = dst + (size_t)y * stride;
    for (int x = 0; x < kScreenW; x++) {
      const uint32_t p = row[x];
      row[x] = pack(((p & 255) * keep_256) >> 8, (((p >> 8) & 255) * keep_256) >> 8,
                    (((p >> 16) & 255) * keep_256) >> 8, 255);
    }
  }
}

void hline(uint32_t* dst, int stride, int x0, int x1, int y, int a) {
  uint32_t* row = dst + (size_t)y * stride;
  for (int x = x0; x < x1; x++) {
    const uint32_t d = row[x];
    int c[3];
    for (int k = 0; k < 3; k++) {
      const int dv = (d >> (k * 8)) & 255;
      c[k] = dv + (((255 - dv) * a) >> 8);
    }
    row[x] = pack(c[0], c[1], c[2], 255);
  }
}

}  // namespace

bool init(const char* covers_dir) {
#define DEC(name) decode(k_launcher_##name, sizeof(k_launcher_##name))
  g.tile[0] = DEC(tile_jak1);
  g.tile[1] = DEC(tile_jak2);
  g.tile[2] = DEC(tile_jak3);
  g.title[0] = DEC(title_jak1);
  g.title[1] = DEC(title_jak2);
  g.title[2] = DEC(title_jak3);
  g.sub[0] = DEC(sub_jak1);
  g.sub[1] = DEC(sub_jak2);
  g.sub[2] = DEC(sub_jak3);
  g.loading[0] = DEC(loading_jak1);
  g.loading[1] = DEC(loading_jak2);
  g.loading[2] = DEC(loading_jak3);
  g.hints = DEC(hints);
  g.not_installed = DEC(not_installed);
  g.avatar = DEC(avatar);
  g.credit = DEC(credit);
#undef DEC
  for (int i = 0; i < kNumGames; i++) {
    if (covers_dir) {
      for (const char* ext : {"jpg", "jpeg", "png"}) {
        char path[256];
        std::snprintf(path, sizeof(path), "%s/%s.%s", covers_dir, kGameIds[i], ext);
        Image c = load_file(path);
        if (c.ok()) {
          g.tile[i] = cover_fit(c, kTileW, kTileH);
          break;
        }
      }
    }
    if (g.tile[i].ok() && (g.tile[i].w != kTileW || g.tile[i].h != kTileH)) {
      g.tile[i] = cover_fit(g.tile[i], kTileW, kTileH);
    }
    round_corners(g.tile[i], kTileRadius);
  }
  g.shadow = make_shadow();
  g.ring = make_ring();
  build_background();
  g.up = g.tile[0].ok() && g.title[0].ok() && g.hints.ok();
  return g.up;
}

void draw(uint32_t* px, int stride, const State& s) {
  for (int y = 0; y < kScreenH; y++) {
    std::memcpy(px + (size_t)y * stride, &g.background[(size_t)y * kScreenW], kScreenW * 4);
  }
  const int sel = std::clamp(s.selected, 0, kNumGames - 1);

  // Header: avatar left, title + subtitle centred.
  blit(px, stride, g.avatar, kMargin, 44);
  const Image& t = g.title[sel];
  blit(px, stride, t, (kScreenW - t.w) / 2, 40);
  const Image& st = g.sub[sel];
  blit(px, stride, st, (kScreenW - st.w) / 2, 40 + t.h + 2);

  // Tile row.
  for (int i = 0; i < kNumGames; i++) {
    const int x = kTileX0 + i * (kTileW + kTileGap);
    blit(px, stride, g.shadow, x - kShadow, kTileY - kShadow);
    const bool inst = s.installed[i];
    blit(px, stride, g.tile[i], x, kTileY, inst ? 1.f : 0.38f);
    if (!inst) {
      const Image& p = g.not_installed;
      blit(px, stride, p, x + (kTileW - p.w) / 2, kTileY + kTileH - p.h - 28);
    }
    if (i == sel) {
      const int pad = kRingGap + kRingWidth;
      blit(px, stride, g.ring, x - pad, kTileY - pad);
    }
  }

  // Footer: hairline, credit left, button hints right.
  const int fy = 962;
  hline(px, stride, kMargin, kScreenW - kMargin, fy, 26);
  blit(px, stride, g.credit, kMargin, fy + 34);
  blit(px, stride, g.hints, kScreenW - kMargin - g.hints.w, fy + 26);

  if (s.loading) {
    fill_dim(px, stride, 70);
    const Image& l = g.loading[sel];
    blit(px, stride, l, (kScreenW - l.w) / 2, (kScreenH - l.h) / 2);
  }
}

void shutdown() {
  g = Assets{};
}

}  // namespace launcher
#endif
