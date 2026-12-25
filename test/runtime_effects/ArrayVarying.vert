in vec2 aPosition;
// The next varying must start at location 2, after both array elements.
out vec4 colors[2];
out vec4 lastColor;

void main() {
  gl_Position = vec4(aPosition, 0.0, 1.0);
  colors[0] = vec4(1.0, 0.0, 0.0, 1.0);
  colors[1] = vec4(0.0, 1.0, 0.0, 1.0);
  lastColor = vec4(0.0, 0.0, 1.0, 1.0);
}
