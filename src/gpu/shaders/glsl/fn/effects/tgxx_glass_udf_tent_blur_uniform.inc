// The uniform-control-flow UDF tent blur. The processor derives the exact positive-tap bound from
// the radius and passes it as a call-site constant, so the loop has no data-dependent break and
// every implicit-lod read stays in uniform control flow. The weights, merged-tap offsets and
// result packing match tgxxGlassUDFTentBlur exactly.
//@op GlassUDFTentBlurUniform
vec4 tgxxGlassUDFTentBlurUniform(sampler2D sourceSampler, highp vec2 texCoord, float Radius,
                                 vec2 Step, int lastTap, int refractionPacked, int edgeLight,
                                 int tiledSource, int tiledModeX, int tiledModeY,
                                 highp vec4 tiledSubset, highp vec4 tiledClamp,
                                 highp vec2 tiledDimension, int seamBlend, int borderPass,
                                 int readSwizzle) {
  vec2 offset = Step;
  float radius = Radius;
  float sum = 0.0;
  float total = 0.0;
  int k = 1;
  float s = 1.0;
  for (int j = 0; j <= lastTap; ++j) {
    float offsetValue;
    float weight;
    if (j == 0) {
      offsetValue = 0.0;
      weight = radius;
    } else {
      float w1 = max(0.0, radius - float(k));
      float w2 = max(0.0, radius - float(k + 1));
      weight = w1 + w2;
      offsetValue = (weight > 0.0) ? s * (float(k) + w2 / weight) : 0.0;
    }
    total += weight;
    highp vec2 sampleCoord = texCoord + offset * offsetValue;
    vec4 tempColor = vec4(0.0);
    if (tiledSource != 0) {
      TiledCoord tiled = tiledMapCoord(vec3(sampleCoord, 1.0), false, tiledModeX, tiledModeY,
                                       tiledSubset, tiledClamp, tiledDimension);
      tempColor = texture(sourceSampler, tiled.mapped);
      if (seamBlend != 0) {
        tempColor = tiledSeamBlendUniform(sourceSampler, tempColor, tiledModeX, tiledModeY,
                                          tiledClamp, tiledDimension, tiled.inCoord,
                                          tiled.subsetCoord, tiled.clampedCoord);
      }
      if (borderPass != 0) {
        tempColor = tiledApplyBorder(tempColor, tiledModeX, tiledModeY, tiledSubset, tiled.inCoord,
                                     tiled.subsetCoord, tiled.clampedCoord);
      }
    } else {
      tempColor = texture(sourceSampler, sampleCoord);
    }
    tempColor = tgfxReadSwizzle(tempColor, readSwizzle);
    sum += tgxxGlassUDFTentContribution(tempColor, weight, refractionPacked);
    if (j > 0) {
      if (s < 0.0) { k += 2; }
      s = -s;
    }
  }
  return tgxxGlassUDFTentPack(sum / total, edgeLight);
}
