in vec2 position;
out vec4 colors[2];
out vec2 uv;
layout(std140) uniform Shared {
  vec3 tint;
  float opacity;
  mat3 transform;
  float weights[2];
};

void main() {
  gl_Position = vec4(transform * vec3(position, 1), 1);
  colors[0] = vec4(tint * weights[0], opacity);
  colors[1] = vec4(tint * weights[1], opacity);
  uv = position * 0.5 + 0.5;
}
