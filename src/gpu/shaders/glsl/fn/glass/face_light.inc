// The angular edge-light response both geometry paths share: the light-facing edge with
// coefficient 1 and the back-side rim with 0.6.
//@export
float tgfxGlassFaceLight(vec2 n, vec2 l) {
  float d = dot(n, l);
  return smoothstep(0.35, 1.0, d) + 0.6 * smoothstep(0.35, 1.0, -d);
}
