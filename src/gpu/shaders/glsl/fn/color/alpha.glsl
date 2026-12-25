// The alpha-only modulation: the texel's alpha scales every channel of the input. One call so
// the product is a value a bytecode route can name.
//@op
vec4 AlphaModulate(vec4 texel, vec4 inputColor) {
  return vec4(texel.a) * inputColor;
}

// Pure pointwise fragment: the alpha step function. See ops/ColorMatrix.glsl for the rules.
//@op
vec4 AlphaThreshold(vec4 color, highp float threshold) {
  vec4 result = vec4(0.0);
  if (color.a > 0.0) {
    result.rgb = color.rgb / color.a;
    result.a = step(threshold, color.a);
    result = clamp(result, 0.0, 1.0);
  }
  return result;
}

// The color multiplied by another color's alpha: the premultiplied operand the blend formulas
// read, spelled as its own call so every argument a call site passes is a name or a literal.
//@op
vec4 MulAlpha(vec4 color, vec4 alphaSource) {
  return color * alphaSource.a;
}
