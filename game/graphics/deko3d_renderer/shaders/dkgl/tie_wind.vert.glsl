#version 310 es
precision highp float;
precision highp int;
layout(std140, binding = 7) uniform VertParams {
  vec4 hvdf_offset;
  mat4 camera;
  float fog_constant;
  float _pad_fog_constant_0;
  float _pad_fog_constant_1;
  float _pad_fog_constant_2;
  float fog_min;
  float _pad_fog_min_0;
  float _pad_fog_min_1;
  float _pad_fog_min_2;
  float fog_max;
  float _pad_fog_max_0;
  float _pad_fog_max_1;
  float _pad_fog_max_2;
  int decal;
  float _pad_decal_0;
  float _pad_decal_1;
  float _pad_decal_2;
};

layout (location = 0) in vec3 position_in;
layout (location = 1) in vec3 tex_coord_in;
layout (location = 2) in int time_of_day_index;






// GLES has no 1D textures/samplers at all -- the C++ side now creates this as a GL_TEXTURE_2D
// with height 1, so indexing needs an explicit y=0 via ivec2 below.
layout(binding = 10) uniform highp sampler2D tex_T10;


layout(location = 0) out vec4 fragment_color;
layout(location = 1) out vec3 tex_coord;
layout(location = 2) out float fogginess;

void main() {
  vec4 transformed = -camera[3];
  transformed -= camera[0] * position_in.x;
  transformed -= camera[1] * position_in.y;
  transformed -= camera[2] * position_in.z;
  float Q = fog_constant / transformed.w;

  fogginess = 255. - clamp(-transformed.w + hvdf_offset.w, fog_min, fog_max);

  // perspective divide!
  transformed.xyz *= Q;
  // offset
  transformed.xyz += hvdf_offset.xyz;
  // correct xy offset
  transformed.xy -= (2048.);
  // correct z scale
  transformed.z /= (8388608.);
  transformed.z -= 1.;
  // correct xy scale
  transformed.x /= (256.);
  transformed.y /= -(128.);
  // hack
  transformed.xyz *= transformed.w;
  // scissoring area adjust
  transformed.y *= (512.0 / 448.0) * 1.0;
  gl_Position = transformed;

  // time of day lookup
  fragment_color = texelFetch(tex_T10, ivec2(time_of_day_index, 0), 0);
  // color adjustment
  fragment_color *= 2.;
  fragment_color.a *= 2.;

  if (decal == 1) {
    // tfrag/tie always use TCC=RGB, so even with decal, alpha comes from fragment.
    fragment_color.xyz = vec3(1.0, 1.0, 1.0);
  }

  tex_coord = tex_coord_in;
}