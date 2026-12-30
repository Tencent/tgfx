precision highp float;
uniform sampler2D sourceImage;
layout(std140) uniform Params {
  vec2 offset;
  float gain;
};
out vec4 fragColor;

void main() {
  // Map output pixel centres back to the input, including a clipped filter origin.
  vec2 uv = (gl_FragCoord.xy - offset) / vec2(textureSize(sourceImage, 0));
  vec4 color = texture(sourceImage, uv);
  fragColor = vec4(clamp(color.rgb * gain, vec3(0.0), vec3(color.a)), color.a);
}
