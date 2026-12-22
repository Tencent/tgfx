// Advances the merged tent walk's pair index and side sign after one positive-weight tap.
//@op GlassUDFTentAdvance
vec2 tgfxGlassUDFTentAdvance(float j, float k, float s) {
  if (j > 0.0) {
    if (s < 0.0) {
      k += 2.0;
    }
    s = -s;
  }
  return vec2(k, s);
}

// One source color's weighted contribution to a tent pass that reads the coarse edge-light field:
// the alpha channel times the tap weight. The text route emits this form only when the pass reads
// an unpacked source, so this operator carries it alone.
//@op GlassUDFTentContributionAlpha
float tgfxGlassUDFTentContributionAlpha(vec4 color, float weight) {
  return color.a * weight;
}

// One source color's weighted contribution to a tent pass that reads the packed fine field: the
// 24-bit RGB decode times the tap weight. The text route emits this form only when the pass
// decodes a packed source, so this operator carries it alone.
//@op GlassUDFTentContributionPacked
float tgfxGlassUDFTentContributionPacked(vec4 color, float weight) {
  const vec3 UNPACK24 = vec3(1.0, 1.0 / 255.0, 1.0 / 65025.0);
  return dot(color.rgb, UNPACK24) * weight;
}

// Packs one normalized tent result into the coarse field: the edge-light pass carries one 8-bit
// value in alpha. The text route emits this form only for the edge-light field, so this operator
// carries it alone.
//@op GlassUDFTentPackEdgeLight
vec4 tgfxGlassUDFTentPackEdgeLight(float result) {
  return vec4(0.0, 0.0, 0.0, clamp(result, 0.0, 1.0));
}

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

// One merged tent tap's weight and offset. The caller keeps k and s across iterations, exactly as
// the retired text route did; this function carries only the per-iteration arithmetic.
//@op GlassUDFTentTap
vec2 tgfxGlassUDFTentTap(float radius, float k, float s, float j) {
  float offsetValue;
  float weight;
  if (j == 0.0) {
    offsetValue = 0.0;
    weight = radius;
  } else {
    float w1 = max(0.0, radius - k);
    float w2 = max(0.0, radius - (k + 1.0));
    weight = w1 + w2;
    offsetValue = (weight > 0.0) ? s * (k + w2 / weight) : 0.0;
  }
  return vec2(weight, offsetValue);
}
