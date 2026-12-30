precision mediump float;
in vec4 colors[2];
in vec4 lastColor;
out vec4 tgfx_FragColor;

void main() {
  tgfx_FragColor = lastColor + colors[0] * 0.0 + colors[1] * 0.0;
}
