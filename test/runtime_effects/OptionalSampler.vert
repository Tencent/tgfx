in vec2 aPosition;
out vec2 vertexColor;

void main() {
  gl_Position = vec4(aPosition, 0.0, 1.0);
  vertexColor = aPosition * 0.5 + 0.5;
}
