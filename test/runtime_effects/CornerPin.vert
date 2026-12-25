in vec2 aPosition;
in vec3 aTextureCoord;
out vec3 vertexColor;

void main() {
  vec3 position = vec3(aPosition, 1);
  gl_Position = vec4(position.xy, 0, 1);
  vertexColor = aTextureCoord;
}
