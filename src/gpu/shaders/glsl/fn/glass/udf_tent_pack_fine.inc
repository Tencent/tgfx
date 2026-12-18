// Packs one normalized tent result into the fine field: the refraction pass encodes it into RGB
// with true 24-bit precision. The text route emits this encoding only for the refraction field, so
// this operator carries it alone.
//@op GlassUDFTentPackFine
vec4 tgfxGlassUDFTentPackFine(float result) {
  // The fract chain pre-compensates the 8-bit rounding of the following channel. The upper clamp
  // is required because fract(1.0) == 0.0 and interior UDF samples are exactly 1.0.
  float fineValue = clamp(result, 0.0, 1.0 - 1.0 / 16581375.0);
  vec3 enc = fract(vec3(1.0, 255.0, 65025.0) * fineValue);
  enc.x -= enc.y / 255.0;
  enc.y -= enc.z / 255.0;
  return vec4(enc, 0.0);
}
