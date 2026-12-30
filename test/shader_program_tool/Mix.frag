in vec2 uv;
in vec4 colors[2];
layout(std140) uniform Shared {
  vec3 tint;
  float opacity;
  mat3 transform;
  float weights[2];
};
struct Light {
  vec3 direction;
  float intensity;
};
layout(std140) uniform Params {
  float exposure;
  Light lights[2];
};
uniform sampler2D sourceImage;
uniform sampler2D extraImage;
out vec4 fragColor;

void main() {
  vec2 coord = uv + lights[1].direction.xy;
  vec4 color = texture(sourceImage, coord) * colors[0] + texture(extraImage, coord) * colors[1];
  fragColor = color * exp2(exposure) * opacity * lights[0].intensity;
}
