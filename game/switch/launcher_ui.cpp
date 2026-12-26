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
constexpr int kTileW = 408, kTileH = 572;
constexpr int kTileGap = 40, kTileY = 250;
constexpr int kTileX0 = (kScreenW - (kNumGames * kTileW + (kNumGames - 1) * kTileGap)) / 2;
constexpr int kTileRadius = 12;
constexpr int kMargin = 72;
constexpr int kRingGap = 7, kRingWidth = 6, kRingRadius = kTileRadius + kRingGap + kRingWidth;
constexpr int kShadow = 28;
constexpr uint8_t kAccent[3] = {64, 196, 255};  // selection outline
const char* const kGameIds[kNumGames] = {"jak1", "jak2", "jak3", "jakx"};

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

// ---- runtime text (AI-assisted) ------------------------------------------------------------
// Glyph atlases baked by gen_launcher_assets.py (Noto Sans, Latin-1 + a few extras).
struct Font {
  Image atlas;  // R = coverage
  const LauncherGlyph* glyphs = nullptr;
  int count = 0, ascent = 0, descent = 0;
  std::vector<int> index;  // codepoint -> glyph, -1 = none
  int line_h() const { return ascent + descent; }
  const LauncherGlyph* find(uint32_t cp) const {
    if (cp < index.size() && index[cp] >= 0) {
      return &glyphs[index[cp]];
    }
    return cp == '?' ? nullptr : find('?');
  }
};

Font make_font(const unsigned char* png, size_t n, const LauncherGlyph* glyphs, int count,
               int ascent, int descent) {
  Font f;
  f.atlas = decode(png, n);
  f.glyphs = glyphs;
  f.count = count;
  f.ascent = ascent;
  f.descent = descent;
  f.index.assign(0x2030, -1);
  for (int i = 0; i < count; i++) {
    if (glyphs[i].cp < f.index.size()) {
      f.index[glyphs[i].cp] = i;
    }
  }
  return f;
}

// UTF-8 -> codepoints; invalid bytes become '?'.
std::vector<uint32_t> utf8(const std::string& s) {
  std::vector<uint32_t> out;
  for (size_t i = 0; i < s.size();) {
    const unsigned char c = s[i];
    int n = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
    if (n < 0 || i + n >= s.size() + (n == 0 ? 1 : 0)) {
      out.push_back('?');
      i++;
      continue;
    }
    uint32_t cp = n == 0 ? c : c & (0x3f >> n);
    bool ok = true;
    for (int k = 1; k <= n; k++) {
      const unsigned char cc = s[i + k];
      ok &= (cc & 0xc0) == 0x80;
      cp = (cp << 6) | (cc & 0x3f);
    }
    out.push_back(ok ? cp : '?');
    i += ok ? n + 1 : 1;
  }
  return out;
}

int text_width(const Font& f, const std::vector<uint32_t>& cps) {
  int w = 0;
  for (uint32_t cp : cps) {
    if (const auto* g = f.find(cp)) {
      w += g->adv;
    }
  }
  return w;
}

int text_width(const Font& f, const std::string& s) {
  return text_width(f, utf8(s));
}

// Draws `s` with its top at y (line box top = ascent line). max_w > 0 cuts it with an ellipsis.
// Returns the drawn width.
int draw_text(uint32_t* dst, int stride, const Font& f, const std::string& s, int x, int y,
              const uint8_t rgb[3], int alpha = 255, int max_w = 0) {
  std::vector<uint32_t> cps = utf8(s);
  if (max_w > 0 && text_width(f, cps) > max_w) {
    const int ell = text_width(f, std::vector<uint32_t>{0x2026});
    while (!cps.empty() && text_width(f, cps) + ell > max_w) {
      cps.pop_back();
    }
    while (!cps.empty() && cps.back() == ' ') {
      cps.pop_back();
    }
    cps.push_back(0x2026);
  }
  const int x0 = x;
  for (uint32_t cp : cps) {
    const auto* g = f.find(cp);
    if (!g) {
      continue;
    }
    for (int j = 0; j < g->h; j++) {
      const int dy = y + g->yoff + j;
      if (dy < 0 || dy >= kScreenH) {
        continue;
      }
      uint32_t* row = dst + (size_t)dy * stride;
      const uint32_t* srow = f.atlas.px.data() + (size_t)(g->y + j) * f.atlas.w + g->x;
      for (int i = 0; i < g->w; i++) {
        const int dx = x + g->xoff + i;
        if (dx < 0 || dx >= kScreenW) {
          continue;
        }
        const int a = (int)(srow[i] & 255) * alpha / 255;
        if (a == 0) {
          continue;
        }
        const uint32_t d = row[dx];
        int c[3];
        for (int k = 0; k < 3; k++) {
          const int dv = (d >> (k * 8)) & 255;
          c[k] = dv + (((int)rgb[k] - dv) * a) / 255;
        }
        row[dx] = pack(c[0], c[1], c[2], 255);
      }
    }
    x += g->adv;
  }
  return x - x0;
}

// Word wrap into at most max_lines lines of max_w px (the last one ellipsized). Returns lines.
std::vector<std::string> wrap(const Font& f, const std::string& s, int max_w, int max_lines) {
  std::vector<std::string> lines;
  std::string cur;
  size_t i = 0;
  while (i <= s.size()) {
    size_t j = s.find_first_of(" \n", i);
    if (j == std::string::npos) {
      j = s.size();
    }
    const std::string word = s.substr(i, j - i);
    const std::string cand = cur.empty() ? word : cur + " " + word;
    if (!cur.empty() && text_width(f, cand) > max_w) {
      lines.push_back(cur);
      cur = word;
    } else {
      cur = cand;
    }
    if (j < s.size() && s[j] == '\n') {
      lines.push_back(cur);
      cur.clear();
    }
    i = j + 1;
  }
  if (!cur.empty()) {
    lines.push_back(cur);
  }
  if ((int)lines.size() > max_lines) {
    lines.resize(max_lines);
    lines.back() += " \xE2\x80\xA6";  // the draw call ellipsizes to fit
  }
  return lines;
}

// Straight-alpha blend of a solid colour over a rounded rectangle.
void fill_rrect(uint32_t* dst, int stride, int x, int y, int w, int h, int r, const uint8_t rgb[3],
                int alpha) {
  const float hw = w * 0.5f, hh = h * 0.5f;
  for (int j = 0; j < h; j++) {
    const int dy = y + j;
    if (dy < 0 || dy >= kScreenH) {
      continue;
    }
    uint32_t* row = dst + (size_t)dy * stride;
    for (int i = 0; i < w; i++) {
      const int dx = x + i;
      if (dx < 0 || dx >= kScreenW) {
        continue;
      }
      const float d = rr_dist(i + 0.5f - hw, j + 0.5f - hh, hw, hh, (float)r);
      const int a = (int)(std::clamp(0.5f - d, 0.f, 1.f) * alpha);
      if (a == 0) {
        continue;
      }
      const uint32_t p = row[dx];
      int c[3];
      for (int k = 0; k < 3; k++) {
        const int dv = (p >> (k * 8)) & 255;
        c[k] = dv + (((int)rgb[k] - dv) * a) / 255;
      }
      row[dx] = pack(c[0], c[1], c[2], 255);
    }
  }
}

// Ring (stroke) of a rounded rectangle; a circle is w == h == 2r.
void stroke_rrect(uint32_t* dst, int stride, int x, int y, int w, int h, int r, float width,
                  const uint8_t rgb[3], int alpha) {
  const float hw = w * 0.5f, hh = h * 0.5f;
  for (int j = 0; j < h; j++) {
    uint32_t* row = dst + (size_t)(y + j) * stride;
    for (int i = 0; i < w; i++) {
      const float d = rr_dist(i + 0.5f - hw, j + 0.5f - hh, hw, hh, (float)r);
      const float cov = std::clamp(0.5f - d, 0.f, 1.f) * std::clamp(d + width + 0.5f, 0.f, 1.f);
      const int a = (int)(cov * alpha);
      if (a == 0) {
        continue;
      }
      const uint32_t p = row[x + i];
      int c[3];
      for (int k = 0; k < 3; k++) {
        const int dv = (p >> (k * 8)) & 255;
        c[k] = dv + (((int)rgb[k] - dv) * a) / 255;
      }
      row[x + i] = pack(c[0], c[1], c[2], 255);
    }
  }
}

constexpr uint8_t kWhite[3] = {240, 243, 248};
constexpr uint8_t kMuted[3] = {150, 156, 170};
constexpr uint8_t kPanel[3] = {16, 17, 20};

struct Assets {
  Image tile[kNumGames], title[kNumGames], sub[kNumGames], loading[kNumGames];
  Image hints, hints_mods, not_installed, avatar, credit, shadow, ring;
  Font body, bold, small;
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

// ---- mods menu (AI-assisted) ----------------------------------------------------------------
constexpr int kListX = kMargin, kListW = 1040;
constexpr int kListTop = 262, kListBottom = 930;
constexpr int kRowH = 64, kHeadH = 58;
constexpr int kPanelX = kListX + kListW + 48, kPanelW = kScreenW - kMargin - kPanelX;

struct Row {
  enum Kind { Header, Mod, Pack, Note } kind;
  int item;  // index into mods / packs (Header/Note: -1)
  std::string text;
};

std::vector<Row> menu_rows(const ModMenu& m) {
  std::vector<Row> rows;
  rows.push_back({Row::Header, -1, "MODS"});
  for (int i = 0; i < (int)m.mods.size(); i++) {
    rows.push_back({Row::Mod, i, ""});
  }
  rows.push_back({Row::Header, -1, "TEXTURE PACKS"});
  if (m.packs.empty()) {
    rows.push_back({Row::Note, -1, "None installed. Add texture packs with the SD tool on your PC."});
  }
  for (int i = 0; i < (int)m.packs.size(); i++) {
    rows.push_back({Row::Pack, i, ""});
  }
  if (m.mods.size() <= 1) {
    rows.insert(rows.begin() + 2,
                {Row::Note, -1, "No mods installed. Add mods with the SD tool on your PC."});
  }
  return rows;
}

int row_h(const Row& r) {
  return r.kind == Row::Header ? kHeadH : kRowH;
}

void draw_menu(uint32_t* px, int stride, const State& s, int sel) {
  const ModMenu& m = s.menu;
  const Image& t = g.title[sel];
  blit(px, stride, g.avatar, kMargin, 44);
  blit(px, stride, t, (kScreenW - t.w) / 2, 40);
  const std::string sub = "Mods and texture packs";
  draw_text(px, stride, g.body, sub, (kScreenW - text_width(g.body, sub)) / 2, 40 + t.h + 4,
            kMuted);

  // "Untested" warning across the top of the menu.
  {
    constexpr uint8_t kAmber[3] = {255, 184, 64};
    const int wy = 196, wh = 50;
    fill_rrect(px, stride, kMargin, wy, kScreenW - 2 * kMargin, wh, 12, kAmber, 34);
    stroke_rrect(px, stride, kMargin, wy, kScreenW - 2 * kMargin, wh, 12, 2.f, kAmber, 200);
    const int lx = kMargin + 24;
    const int bw = draw_text(px, stride, g.small, "UNTESTED", lx, wy + 8, kAmber);
    draw_text(px, stride, g.small,
              "Not tested yet: mods and texture packs may crash the game or break their saves.",
              lx + bw + 24, wy + 8, kWhite, 230, kScreenW - 2 * kMargin - (lx - kMargin) - bw - 48);
  }

  const std::vector<Row> rows = menu_rows(m);
  // Which row holds the cursor, and scroll so it stays visible.
  const int ncur = (int)m.mods.size() + (int)m.packs.size();
  const int cursor = std::clamp(m.cursor, 0, std::max(ncur - 1, 0));
  int cur_row = 0, y = 0, cur_y = 0;
  for (int i = 0; i < (int)rows.size(); i++) {
    const Row& r = rows[i];
    const int idx = r.kind == Row::Mod ? r.item : r.kind == Row::Pack ? (int)m.mods.size() + r.item : -1;
    if (idx == cursor) {
      cur_row = i;
      cur_y = y;
    }
    y += row_h(r);
  }
  const int view_h = kListBottom - kListTop;
  int scroll = 0;
  if (cur_y + kRowH > view_h) {
    scroll = cur_y + kRowH - view_h + kRowH / 2;
  }
  (void)cur_row;

  y = kListTop - scroll;
  int pack_no = 0;
  for (const Row& r : rows) {
    const int h = row_h(r);
    if (y + h <= kListTop || y >= kListBottom) {
      y += h;
      if (r.kind == Row::Pack && m.packs[r.item].on) {
        pack_no++;
      }
      continue;
    }
    switch (r.kind) {
      case Row::Header:
        draw_text(px, stride, g.small, r.text, kListX + 8, y + 22, kMuted);
        break;
      case Row::Note:
        draw_text(px, stride, g.small, r.text, kListX + 24, y + 16, kMuted, 200, kListW - 48);
        break;
      case Row::Mod:
      case Row::Pack: {
        const bool is_mod = r.kind == Row::Mod;
        const MenuItem& it = is_mod ? m.mods[r.item] : m.packs[r.item];
        const int idx = is_mod ? r.item : (int)m.mods.size() + r.item;
        if (idx == cursor) {
          fill_rrect(px, stride, kListX, y + 2, kListW, kRowH - 4, 12, kAccent, 52);
          stroke_rrect(px, stride, kListX, y + 2, kListW, kRowH - 4, 12, 3.f, kAccent, 255);
        }
        const int cy = y + kRowH / 2, bx = kListX + 22;
        if (is_mod) {  // radio button
          stroke_rrect(px, stride, bx, cy - 14, 28, 28, 14, 3.f, kWhite, 230);
          if (it.on) {
            fill_rrect(px, stride, bx + 7, cy - 7, 14, 14, 7, kAccent, 255);
          }
        } else {  // checkbox + priority number
          stroke_rrect(px, stride, bx, cy - 14, 28, 28, 6, 3.f, kWhite, 230);
          if (it.on) {
            fill_rrect(px, stride, bx + 6, cy - 8, 16, 16, 3, kAccent, 255);
          }
        }
        const int tx = bx + 52;
        int name_max = kListW - (tx - kListX) - 24;
        std::string right = it.detail;
        if (!is_mod && it.on) {
          pack_no++;
          right = "#" + std::to_string(pack_no) + (right.empty() ? "" : "   " + right);
        }
        int rw = 0;
        if (!right.empty()) {
          rw = std::min(text_width(g.small, right), 380);
          draw_text(px, stride, g.small, right, kListX + kListW - 24 - rw, cy - 17, kMuted, 255, 380);
          name_max -= rw + 24;
        }
        draw_text(px, stride, g.body, it.name, tx, cy - 24, kWhite, it.on || is_mod ? 255 : 190,
                  name_max);
        break;
      }
    }
    y += h;
  }

  // Details panel for the row under the cursor.
  fill_rrect(px, stride, kPanelX, kListTop, kPanelW, kListBottom - kListTop, 16, kPanel, 150);
  const bool on_mod = cursor < (int)m.mods.size();
  const MenuItem* it = on_mod ? (m.mods.empty() ? nullptr : &m.mods[cursor])
                              : &m.packs[cursor - (int)m.mods.size()];
  if (it) {
    const int px0 = kPanelX + 36, pw = kPanelW - 72;
    int py = kListTop + 36;
    draw_text(px, stride, g.small, on_mod ? "MOD" : "TEXTURE PACK", px0, py, kMuted);
    py += g.small.line_h() + 8;
    for (const auto& line : wrap(g.bold, it->name, pw, 2)) {
      draw_text(px, stride, g.bold, line, px0, py, kWhite, 255, pw);
      py += g.bold.line_h();
    }
    if (!it->detail.empty()) {
      draw_text(px, stride, g.small, it->detail, px0, py + 4, kMuted, 255, pw);
      py += g.small.line_h() + 4;
    }
    py += 20;
    const int lines_left = std::max(1, (kListBottom - 36 - py) / g.small.line_h());
    for (const auto& line : wrap(g.small, it->desc, pw, lines_left)) {
      draw_text(px, stride, g.small, line, px0, py, kWhite, 220, pw);
      py += g.small.line_h();
    }
    std::string state;
    if (on_mod) {
      state = it->on ? "Active. Saves and settings are kept separately for every mod."
                     : "Press A to use this one.";
      if (cursor == 0) {
        state = it->on ? "Active: vanilla game, your normal saves." : "Press A to play the vanilla game.";
      }
    } else {
      state = it->on ? "On. Uses the same saves. L / R change its priority."
                     : "Off. Press A to switch it on. Uses the same saves.";
    }
    const auto st = wrap(g.small, state, pw, 2);
    int sy = kListBottom - 36 - (int)st.size() * g.small.line_h();
    for (const auto& line : st) {
      draw_text(px, stride, g.small, line, px0, sy, it->on ? kAccent : kMuted, 255, pw);
      sy += g.small.line_h();
    }
  }

  const int fy = 962;
  hline(px, stride, kMargin, kScreenW - kMargin, fy, 26);
  blit(px, stride, g.credit, kMargin, fy + 34);
  blit(px, stride, g.hints_mods, kScreenW - kMargin - g.hints_mods.w, fy + 26);
}

}  // namespace

bool init(const char* covers_dir) {
#define DEC(name) decode(k_launcher_##name, sizeof(k_launcher_##name))
  g.tile[0] = DEC(tile_jak1);
  g.tile[1] = DEC(tile_jak2);
  g.tile[2] = DEC(tile_jak3);
  g.tile[3] = DEC(tile_jakx);
  g.title[0] = DEC(title_jak1);
  g.title[1] = DEC(title_jak2);
  g.title[2] = DEC(title_jak3);
  g.title[3] = DEC(title_jakx);
  g.sub[0] = DEC(sub_jak1);
  g.sub[1] = DEC(sub_jak2);
  g.sub[2] = DEC(sub_jak3);
  g.sub[3] = DEC(sub_jakx);
  g.loading[0] = DEC(loading_jak1);
  g.loading[1] = DEC(loading_jak2);
  g.loading[2] = DEC(loading_jak3);
  g.loading[3] = DEC(loading_jakx);
  g.hints = DEC(hints);
  g.hints_mods = DEC(hints_mods);
  g.not_installed = DEC(not_installed);
  g.avatar = DEC(avatar);
  g.credit = DEC(credit);
#undef DEC
#define FONT(name)                                                                           \
  make_font(k_launcher_font_##name, sizeof(k_launcher_font_##name),                          \
            k_launcher_font_##name##_glyphs,                                                 \
            (int)(sizeof(k_launcher_font_##name##_glyphs) / sizeof(LauncherGlyph)),          \
            k_launcher_font_##name##_ascent, k_launcher_font_##name##_descent)
  g.body = FONT(body);
  g.bold = FONT(bold);
  g.small = FONT(small);
#undef FONT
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
  g.up = g.tile[0].ok() && g.title[0].ok() && g.hints.ok() && g.body.atlas.ok() &&
         g.bold.atlas.ok() && g.small.atlas.ok();
  return g.up;
}

void draw(uint32_t* px, int stride, const State& s) {
  for (int y = 0; y < kScreenH; y++) {
    std::memcpy(px + (size_t)y * stride, &g.background[(size_t)y * kScreenW], kScreenW * 4);
  }
  const int sel = std::clamp(s.selected, 0, kNumGames - 1);

  if (s.menu.open) {
    draw_menu(px, stride, s, sel);
    if (s.loading) {
      fill_dim(px, stride, 70);
      const Image& l = g.loading[sel];
      blit(px, stride, l, (kScreenW - l.w) / 2, (kScreenH - l.h) / 2);
    }
    return;
  }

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

  // AI-assisted: what the selected game will start with (mod / texture packs).
  if (s.installed[sel] && !s.status[sel].empty()) {
    const std::string& line = s.status[sel];
    const int w = std::min(text_width(g.small, line), kScreenW - 2 * kMargin);
    const int x = kTileX0 + sel * (kTileW + kTileGap) + kTileW / 2 - w / 2;
    draw_text(px, stride, g.small, line, std::clamp(x, kMargin, kScreenW - kMargin - w), kTileY + kTileH + 30,
              kAccent, 255, kScreenW - 2 * kMargin);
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
