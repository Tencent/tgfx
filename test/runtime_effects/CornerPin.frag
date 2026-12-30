precision mediump float;
in vec3 vertexColor;
uniform sampler2D sTexture;
out vec4 tgfx_FragColor;

void main() {
  tgfx_FragColor = texture(sTexture, vertexColor.xy / vertexColor.z);
}
