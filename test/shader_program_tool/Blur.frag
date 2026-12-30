in vec4 colors[2];
in vec2 uv;
uniform sampler2D sourceImage;
out vec4 fragColor;

void main() {
  vec2 d = vec2(1.0 / float(textureSize(sourceImage, 0).x), 0.0);
  fragColor = texture(sourceImage, uv - d) * colors[0] + texture(sourceImage, uv + d) * colors[1];
}
