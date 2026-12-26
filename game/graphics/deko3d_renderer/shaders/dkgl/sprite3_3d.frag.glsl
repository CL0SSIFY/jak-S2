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
};

out vec4 color;

layout(location = 0) flat in vec4 fragment_color;
layout(location = 1) in vec3 tex_coord;
layout(location = 2) flat in uvec2 tex_info;

layout(binding = 0) uniform highp sampler2D tex_T0;



void main() {
  vec4 T0 = texture(tex_T0, tex_coord.xy);
  if (tex_info.y == 0u) {
    T0.w = 1.0;
  }
  color = fragment_color * T0;

  if (color.a < alpha_min || color.a > alpha_max) {
    discard;
  }
}
