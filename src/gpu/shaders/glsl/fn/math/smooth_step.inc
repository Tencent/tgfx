// The visibility ramp the grain attenuation uses: the builtin keeps the same edge handling the
// GLSL text route had, which a hand-written clamp-and-polynomial would not reproduce bit for bit.
//@op SmoothStep
float tgfxSmoothStep(highp float edge0, highp float edge1, highp float x) {
  return smoothstep(edge0, edge1, x);
}
