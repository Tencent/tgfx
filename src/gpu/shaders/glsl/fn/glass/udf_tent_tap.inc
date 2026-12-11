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
