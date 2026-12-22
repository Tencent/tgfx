in vec2 aPosition;
in vec4 aColor;
out vec4 vertexColor;

void main() {
  gl_Position = vec4(aPosition, 0.0, 1.0);
  vertexColor = aColor;
}
