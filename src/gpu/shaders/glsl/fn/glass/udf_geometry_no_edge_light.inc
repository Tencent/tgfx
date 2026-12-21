// The UDF geometry kernel with edge lighting off: the fine mask's packed height, the finite
// gradient and the refraction direction blend, without the edge-light taps. The text route emits
// the edge block only when the light is enabled, so this variant drops it together with the four
// parameters only that block reads. The face light still rides the refraction direction and lands
// on a zero edge weight, which is what the text route's skipped block produces.
//@op GlassUDFGeometryNoEdgeLight
vec4 tgfxGlassUDFGeometryNoEdgeLight(sampler2D maskSampler, vec4 inputColor,
                                     highp vec4 GlassShapeP0, highp vec4 GlassShapeP1,
                                     highp vec4 GlassFineMaskUV, highp float GlassGradientRadius,
                                     highp vec2 GlassLightDir, int maskReadSwizzle) {
  vec2 glassUV = inputColor.xy;
  glassUV = vec2(glassUV.x, 1.0 - glassUV.y);
  float halfW = GlassShapeP0.x;
  float halfH = GlassShapeP0.y;
  vec2 glassPixel = glassUV * vec2(halfW * 2.0, halfH * 2.0);
  float px = glassPixel.x - halfW;
  float py = glassPixel.y - halfH;
  // The fine mask packs the refraction height into RGB with 24-bit precision.
  const vec3 UNPACK24 = vec3(1.0, 1.0/255.0, 1.0/65025.0);
  vec2 maskUV = vec2(glassUV.x, 1.0 - glassUV.y);
  vec2 fineUV = maskUV * GlassFineMaskUV.xy + GlassFineMaskUV.zw;
  vec4 packedCenter = tgfxReadSwizzle(texture(maskSampler, fineUV), maskReadSwizzle);
  float height = dot(packedCenter.rgb, UNPACK24);
  vec2 gradientStep = vec2(max(GlassGradientRadius, 0.0001));
  vec2 gradientUVStep = gradientStep * vec2(0.5 / halfW, 0.5 / halfH) * GlassFineMaskUV.xy;
  vec4 packedRight =
      tgfxReadSwizzle(texture(maskSampler, fineUV + vec2(gradientUVStep.x, 0.0)), maskReadSwizzle);
  vec4 packedUp =
      tgfxReadSwizzle(texture(maskSampler, fineUV - vec2(0.0, gradientUVStep.y)), maskReadSwizzle);
  float deltaRight = dot(packedRight.rgb, UNPACK24) - height;
  float deltaUp = dot(packedUp.rgb, UNPACK24) - height;
  vec2 gradient = vec2(deltaRight, deltaUp) / gradientStep;
  float gradientLength = length(gradient);
  float gradientSignal = max(abs(deltaRight), abs(deltaUp));
  float gradientWeight = smoothstep(0.001, 0.005, gradientSignal);
  vec4 outputColor = vec4(0.0);
  if (gradientLength > 0.000001 && gradientWeight > 0.000001) {
    vec2 gradientDir = gradient / gradientLength;
    float centerDistance = length(vec2(px, py));
    vec2 centerDir = centerDistance > 0.001 ? -vec2(px, py) / centerDistance : gradientDir;
    vec2 refractDir = mix(gradientDir, centerDir, GlassShapeP1.y);
    float refractLength = length(refractDir);
    refractDir = refractLength < 0.000001 ? gradientDir : refractDir / refractLength;
    float normalizedThickness = clamp(GlassShapeP1.z / max(min(halfW, halfH), 0.0001), 0.0, 1.0);
    // This UDF-only shallow-depth curve is intentional and scale-invariant. An external K scales
    // both glassThickness and minHalf, leaving normalizedThickness and therefore depthScale
    // unchanged. The SDF path does not use this profile.
    float depthScale = smoothstep(0.0, 0.1, normalizedThickness);
    float distance = GlassShapeP1.z * GlassShapeP1.x * depthScale * gradientWeight;
    // Proximity can raise the profile above the physical bound; the refraction pass clamps the
    // final displacement to maxDisplacement, which also sizes the background-filter outset.
    float proximity = (1.0 - height * height) * (1.0 - height * height) * 1.2;
    // The face light rides the refraction direction here: the fine mask carries no normals, so
    // the flow direction is the only signal the band light can follow.
    float nDotL = dot(-refractDir, GlassLightDir);
    float faceLight = smoothstep(0.35, 1.0, nDotL) + 0.6 * smoothstep(0.35, 1.0, -nDotL);
    outputColor = vec4(refractDir, distance * proximity, 0.0);
  }
  return outputColor;
}
