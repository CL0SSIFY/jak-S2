#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include "common/dma/dma_chain_read.h"
#include "common/dma/gs.h"

#include "game/graphics/opengl_renderer/BucketRenderer.h"
#include "game/graphics/pipelines/opengl.h"

class CarTextureRenderer {
 public:
  CarTextureRenderer();
  ~CarTextureRenderer();
  CarTextureRenderer(const CarTextureRenderer&) = delete;
  CarTextureRenderer& operator=(const CarTextureRenderer&) = delete;

  void handle_direct(const DmaTransfer& data, SharedRenderState* render_state);
  void set_level(const char* name);
  void finish();
  void reset_stats() {  // once per frame
    m_layer_count = 0;
    m_frame++;
  }
  int layer_count() const { return m_layer_count; }

 private:
  void set_target(const GsFrame& frame, int game_w, int game_h, SharedRenderState* render_state);
  void draw_layer(const DmaTransfer& data, SharedRenderState* render_state);
  void end_target();

  // The game sends the paint of every car every frame, but it only changes with damage, color or
  // wheel speed. The layers of a target are collected, and only painted if they are not the ones
  // that are already in the texture (AI-assisted).
  struct Layer {
    GLuint tex;
    float rgba[4];
    bool rgb_only;
    bool blend;
    bool operator==(const Layer& o) const {
      return tex == o.tex && rgba[0] == o.rgba[0] && rgba[1] == o.rgba[1] && rgba[2] == o.rgba[2] &&
             rgba[3] == o.rgba[3] && rgb_only == o.rgb_only && blend == o.blend;
    }
  };
  struct Painted {
    std::vector<Layer> layers;
    int w = 0, h = 0;
    u32 seen_frame = 0;   // last frame the game sent this target
    u32 paint_frame = 0;  // last frame it was painted
  };
  // paint again now and then anyway, in case a layer texture itself was changed
  static constexpr u32 REPAINT_FRAMES = 60;
  void paint_target();
  void paint_layer(const Layer& layer);
  std::unordered_map<GLuint, Painted> m_painted;
  std::vector<Layer> m_layers;
  int m_target_w = 0, m_target_h = 0;
  u32 m_frame = 0;
  SharedRenderState* m_render_state = nullptr;

  GLuint m_framebuffer = 0;
  GLuint m_vao = 0;
  GLuint m_vertex_buffer = 0;

  GLuint m_target = 0;
  std::string m_level;
  bool m_saved_state = false;
  GLint m_old_viewport[4] = {0, 0, 0, 0};
  GLint m_old_framebuffer = 0;

  GsTex0 m_tex0;
  GsTest m_test;
  GsAlpha m_alpha;
  int m_layer_count = 0;
};
