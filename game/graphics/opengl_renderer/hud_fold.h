#pragma once
/*!
 * @file hud_fold.h
 * Which double-drawn pictures of the HUD can be drawn once (Jak X on Switch, AI-assisted).
 *
 * With "alpha test fails -> colour only" the DirectRenderer draws everything twice: the solid
 * pixels with depth writes, then the faint ones without. Drawing once with depth writes gives the
 * same colours; only the depth under the faint pixels differs, and that shows only when something
 * drawn later at the same place lies BEHIND this picture.
 */
#include <algorithm>
#include <vector>

namespace hud_fold {

struct Batch {
  float x0, y0, x1, y1;
  float zmin, zmax;
  bool self_ok;  // nothing inside this draw lies behind an earlier part of it
};

inline bool overlap(const Batch& a, const Batch& b) {
  return a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1;
}

/*! Vert needs xyzf[0..2]; the vertices are triangles. */
template <typename Vert>
Batch make_batch(const Vert* v, int count) {
  Batch all{1e9f, 1e9f, -1e9f, -1e9f, 1e9f, -1e9f, true};
  for (int i = 0; i + 2 < count; i += 3) {
    Batch t{1e9f, 1e9f, -1e9f, -1e9f, 1e9f, -1e9f, true};
    for (int k = i; k < i + 3; k++) {
      t.x0 = std::min(t.x0, v[k].xyzf[0]);
      t.x1 = std::max(t.x1, v[k].xyzf[0]);
      t.y0 = std::min(t.y0, v[k].xyzf[1]);
      t.y1 = std::max(t.y1, v[k].xyzf[1]);
      t.zmin = std::min(t.zmin, v[k].xyzf[2]);
      t.zmax = std::max(t.zmax, v[k].xyzf[2]);
    }
    if (i > 0 && t.zmin < all.zmax && overlap(t, all)) {
      all.self_ok = false;
    }
    all.x0 = std::min(all.x0, t.x0);
    all.x1 = std::max(all.x1, t.x1);
    all.y0 = std::min(all.y0, t.y0);
    all.y1 = std::max(all.y1, t.y1);
    all.zmin = std::min(all.zmin, t.zmin);
    all.zmax = std::max(all.zmax, t.zmax);
  }
  return all;
}

/*! One flag per batch, in draw order: true = one draw gives the same picture. */
inline void decide(const std::vector<Batch>& batches, std::vector<bool>* fold) {
  // tags that float in the world (over other cars) share the depth range with later buckets
  constexpr float kHudDepth = 0.9f;
  fold->assign(batches.size(), false);
  for (size_t i = 0; i < batches.size(); i++) {
    const Batch& a = batches[i];
    bool ok = a.self_ok && a.zmin >= kHudDepth;
    for (size_t j = i + 1; j < batches.size() && ok; j++) {
      ok = !(batches[j].zmin < a.zmax && overlap(a, batches[j]));
    }
    (*fold)[i] = ok;
  }
}

}  // namespace hud_fold
