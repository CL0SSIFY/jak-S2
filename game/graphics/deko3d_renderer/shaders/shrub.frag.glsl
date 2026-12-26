#version 310 es
precision highp float;
precision highp int;

layout(std140, binding = 7) uniform FragParams {
  float alpha_min;
  float alpha_max;
  float fade_bias;   // Jak X (AI-assisted): plants fade out with the distance, 0 = off
  float fade_slope;
  vec4 fog_color;
  int gfx_hack_no_tex;
};


out vec4 color;

in vec4 fragment_color;
in vec3 tex_coord;
in float fogginess;
layout(binding = 0) uniform sampler2D tex_T0;



void main() {
  if (gfx_hack_no_tex == 0) {
    vec4 T0 = texture(tex_T0, tex_coord.xy);
    color = fragment_color * T0;
  } else {
    color = fragment_color;
  }

  // 1 / gl_FragCoord.w = the depth from the camera
  color.a *= clamp(1.0 + fade_bias - fade_slope / gl_FragCoord.w, 0.0, 1.0);

  if (color.a < alpha_min || color.a > alpha_max) {
    discard;
  }

  color.xyz = mix(color.xyz, fog_color.rgb, clamp(fogginess * fog_color.a, 0., 1.));
}
