// The power the grain attenuation uses: one scalar base and exponent, spelled through the
// language builtin so every backend computes the value the GLSL text route computes.
//@op Pow
float tgfxPow(highp float base, highp float exponent) {
  return pow(base, exponent);
}
