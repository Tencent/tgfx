// Packs one normalized tent result into the field its pass produces.
//@op GlassUDFTentPack
vec4 tgfxGlassUDFTentPack(float result, int edgeLight) {
  if (edgeLight != 0) {
    // The coarse field carries one 8-bit value in alpha.
    return vec4(0.0, 0.0, 0.0, clamp(result, 0.0, 1.0));
  }
  // Encode the fine field into RGB with true 24-bit precision; the fract chain pre-compensates
  // the 8-bit rounding of the following channel. The upper clamp is required because fract(1.0)
  // == 0.0 and interior UDF samples are exactly 1.0.
  float fineValue = clamp(result, 0.0, 1.0 - 1.0 / 16581375.0);
  vec3 enc = fract(vec3(1.0, 255.0, 65025.0) * fineValue);
  enc.x -= enc.y / 255.0;
  enc.y -= enc.z / 255.0;
  return vec4(enc, 0.0);
}
