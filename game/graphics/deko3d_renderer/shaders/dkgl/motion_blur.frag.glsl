#version 310 es
precision highp float;
precision highp int;
layout(std140, binding = 7) uniform FragParams {
  vec4 rect;
  vec2 pixel;
  float _pad_pixel_0;
  float _pad_pixel_1;
  vec2 blur_size;
  float _pad_blur_size_0;
  float _pad_blur_size_1;
  float amount;
  float _pad_amount_0;
  float _pad_amount_1;
  float _pad_amount_2;
};

out vec4 out_color;
layout(location = 0) in vec2 tex;

layout(binding = 0) uniform highp sampler2D tex_T0;





const float PASS_WEIGHTS[4] = float[4](0.125, 0.25, 0.375, 0.5);
const float MASK_SIZE = 110.8;

void main() {
#if __VERSION__ < 400
    // Switch (AI-assisted): second pass. The first one already stored colour and blend strength.
    if (pixel.x == 0.0) {
        out_color = texture(tex_T0, rect.xy + tex * rect.zw);
        return;
    }
#endif
    vec2 from_center = tex * 2.0 - 1.0;
    float dist = max(abs(from_center.x), abs(from_center.y));
    vec2 dir = dist > 0.0 ? from_center / dist : vec2(0.0);

    vec2 mask_pos = abs(tex - 0.5) * blur_size / MASK_SIZE;
    float mask = max(mask_pos.x, mask_pos.y) > 1.0 ? 1.0 : smoothstep(0.43, 1.05, length(mask_pos));

#if __VERSION__ < 400
    // Switch (AI-assisted): the texture is a smooth half-size copy, so two neighbouring reads of the
    // loop below are one read between them (their weights are always 0.875 : 0.125).
    if (mask <= 0.0) {
        out_color = vec4(texture(tex_T0, rect.xy + tex * rect.zw).rgb, 0.0);  // no blur here
        return;
    }
    const float PAIR_WEIGHTS[8] = float[8](0.234375, 0.078125, 0.140625, 0.046875,
                                           0.234375, 0.078125, 0.140625, 0.046875);
    vec3 blurred = vec3(0.0);
    for (int k = 0; k < 8; k++) {
        vec2 uv = clamp(tex - (float(k) * 2.0 + 0.125) * pixel * dir, 0.0, 1.0);
        blurred += PAIR_WEIGHTS[k] * texture(tex_T0, rect.xy + uv * rect.zw).rgb;
    }
#else
    vec3 blurred = vec3(0.0);
    for (int i = 0; i < 16; i++) {
        float weight = 1.0;
        for (int p = 0; p < 4; p++) {
            weight *= ((i >> p) & 1) != 0 ? PASS_WEIGHTS[p] : 1.0 - PASS_WEIGHTS[p];
        }
        vec2 uv = clamp(tex - float(i) * pixel * dir, 0.0, 1.0);
        blurred += weight * texture(tex_T0, rect.xy + uv * rect.zw).rgb;
    }
#endif

    out_color = vec4(blurred, mask * amount);
}
