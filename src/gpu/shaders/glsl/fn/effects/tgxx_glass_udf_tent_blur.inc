// The UDF tent-blur kernel: the pairwise-bilinear tap walk (alternating sides, weights falling
// off linearly to the radius), the packed-field decode (RGBA8 dot for the fine field, alpha for
// the coarse one) and the result packing (24-bit fract encode for the fine field, clamped alpha
// for the edge-light one). The compile-time variant flags arrive as int constants so the branches
// fold in the driver.
//
// Every tap is read the way the source's own texture effect would read it. The source's sampling
// travels with the call: a plain read samples directly, and a tiled read (repeat, mirror,
// clamp-to-border) goes through the same shared tiling functions, so the border handling and the
// seam blend are applied at every tap. This is the one form the kernel takes; a source whose
// sampling those functions cannot describe is refused by the processor instead of being read as
// a bare texture.
//@function tgxxGlassUDFTentBlur
//@op GlassUDFTentBlur
//@frag
vec4 tgxxGlassUDFTentBlur(sampler2D sourceSampler, highp vec2 texCoord, float Radius,
                          vec2 Step, int maxRadius, int refractionPacked,
                          int edgeLight, int tiledSource, int tiledModeX, int tiledModeY,
                          highp vec4 tiledSubset, highp vec4 tiledClamp,
                          highp vec2 tiledDimension, int seamBlend, int borderPass) {
  vec2 offset = Step;
  float radius = Radius;
  float sum = 0.0;
  float total = 0.0;
  // RGBA8 unpack constants: dot(rgb, UNPACK24) recovers the original float.
  const vec3 UNPACK24 = vec3(1.0, 1.0/255.0, 1.0/65025.0);
  // Pairwise bilinear sampling: combine adjacent positions (k, k+1) into a single texture fetch
  // via hardware bilinear filtering. The tent kernel's linear weights make this exact. The fixed
  // upper bound satisfies GLSL ES 1.0's constant-loop constraint; the actual exit is the
  // weight<=0 break at radius+1 iterations.
  int k = 1;
  float s = 1.0;
  for (int j = 0; j <= maxRadius; ++j) {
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
    if (weight <= 0.0) { break; }
    total += weight;
    highp vec2 sampleCoord = texCoord + offset * offsetValue;
    vec4 tempColor = vec4(0.0);
    if (tiledSource != 0) {
      TiledCoord tiled = tiledMapCoord(vec3(sampleCoord, 1.0), false, tiledModeX, tiledModeY,
                                       tiledSubset, tiledClamp, tiledDimension);
      tempColor = texture(sourceSampler, tiled.mapped);
      if (seamBlend != 0) {
        tempColor = tiledSeamBlend(sourceSampler, tempColor, tiledModeX, tiledModeY, tiledClamp,
                                   tiledDimension, tiled.inCoord, tiled.subsetCoord,
                                   tiled.clampedCoord, 0);
      }
      if (borderPass != 0) {
        tempColor = tiledApplyBorder(tempColor, tiledModeX, tiledModeY, tiledSubset, tiled.inCoord,
                                     tiled.subsetCoord, tiled.clampedCoord);
      }
    } else {
      tempColor = texture(sourceSampler, sampleCoord);
    }
    if (refractionPacked != 0) {
      sum += dot(tempColor.rgb, UNPACK24) * weight;
    } else {
      sum += tempColor.a * weight;
    }
    if (j > 0) {
      if (s < 0.0) { k += 2; }
      s = -s;
    }
  }
  float result = sum / total;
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
