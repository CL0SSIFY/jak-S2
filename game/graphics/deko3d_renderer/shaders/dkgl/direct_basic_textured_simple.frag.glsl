// HAND-WRITTEN variant of direct_basic_textured.frag.glsl (AI-assisted), like the _fast one next to
// it: NOT owned by scripts/ai/dkgl_gen_shaders.py, keep in sync with the base file.
// Same colour for the common Jak X HUD / sky draw: texture coordinates in ST (no UV), texture alpha
// used (tcc), modulate, no fog, no GS scissor. DirectRenderer checks every vertex of the draw before
// it asks for this shader (dkgl::set_direct_simple).
// This one keeps the alpha test.
#version 310 es
precision highp float;
precision highp int;
layout(std140, binding = 7) uniform FragParams {
  float alpha_min;
  float _pad_alpha_min_0;
  float _pad_alpha_min_1;
  float _pad_alpha_min_2;
  float alpha_max;
  float _pad_alpha_max_0;
  float _pad_alpha_max_1;
  float _pad_alpha_max_2;
  float color_mult;
  float _pad_color_mult_0;
  float _pad_color_mult_1;
  float _pad_color_mult_2;
  float alpha_mult;
  float _pad_alpha_mult_0;
  float _pad_alpha_mult_1;
  float _pad_alpha_mult_2;
  float alpha_sub;
  float _pad_alpha_sub_0;
  float _pad_alpha_sub_1;
  float _pad_alpha_sub_2;
  float ta0;
  float _pad_ta0_0;
  float _pad_ta0_1;
  float _pad_ta0_2;
  int scissor_enable;
  float _pad_scissor_enable_0;
  float _pad_scissor_enable_1;
  float _pad_scissor_enable_2;
  bool greater;
  float _pad_greater_0;
  float _pad_greater_1;
  float _pad_greater_2;
  vec4 game_sizes;
  vec4 fog_color;
};

out vec4 color;

layout(location = 0) in vec4 fragment_color;
layout(location = 1) in vec3 tex_coord;
layout(location = 5) flat in uint use_uv;
layout(location = 3) in vec4 gs_scissor;  // unused: only bound when scissor is off

// game width, game height, viewport width, viewport height

layout(location = 4) flat in uvec4 tex_info;
layout(location = 2) in float fog;

layout(binding = 20) uniform highp sampler2D tex_T20;

void main() {
  vec4 T0 = texture(tex_T20, tex_coord.xy / tex_coord.z);
  if (T0.w == 0.) {
    T0.w = ta0;
  }
  color = fragment_color * T0 * 2.;
  color.xyz *= color_mult;
  color.w *= alpha_mult;
  if (greater) {
    if (color.a <= alpha_min || color.a > alpha_max) {
      discard;
    }
  } else {
    if (color.a < alpha_min || color.a >= alpha_max) {
      discard;
    }
  }
}
