precision mediump float;
in vec2 vertexColor;
uniform sampler2D sTexture;
uniform sampler2D sOriginalTexture;
layout(std140) uniform Args {
  vec4 useOriginalTexture;
};
out vec4 tgfx_FragColor;

void main() {
  vec4 color = texture(sTexture, vertexColor);
  if (useOriginalTexture.x > 0.5) {
    color = texture(sOriginalTexture, vertexColor);
  }
  tgfx_FragColor = color;
}
