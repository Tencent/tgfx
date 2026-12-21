// The glass shape's refraction direction for the ellipse form with edge lighting off: the
// normalized-distance SDF and the Figma-profile offset distance, without the light block. The text
// route emits the light block only when the light is enabled, so this variant drops it together
// with the light direction and the edge band weight that only that block reads, and returns a zero
// light response.
//@op GlassSFDEllipseNoEdgeLight
vec4 tgfxGlassSFDEllipseNoEdgeLight(vec4 inputColor, highp vec4 GlassShapeP0,
                                    highp vec4 GlassShapeP1) {
  vec2 glassUV = inputColor.xy;
  glassUV = vec2(glassUV.x, 1.0 - glassUV.y);
  float halfW = GlassShapeP0.x;
  float halfH = GlassShapeP0.y;
  vec2 glassPixel = glassUV * vec2(halfW * 2.0, halfH * 2.0);
  float px = glassPixel.x - halfW;
  float py = glassPixel.y - halfH;
  float normalizedDist = length(vec2(px / halfW, py / halfH));
  float gradientLength0 = length(vec2(px / (halfW * halfW), py / (halfH * halfH)));
  float outerSDF = gradientLength0 < 0.000001
                       ? -min(halfW, halfH)
                       : normalizedDist * (normalizedDist - 1.0) / gradientLength0;
  // An unordered distance must also leave the pixel transparent.
  if (!(outerSDF < 0.0)) {
    return vec4(0.0);
  }
  float edgeDist = -outerSDF;
  float rd = max(GlassShapeP0.w, 0.0001);
  float heightT = clamp((rd - edgeDist) / rd, 0.0, 1.0);
  float offsetDist = min(GlassShapeP1.x * rd * pow(heightT, 3.5), 0.999 * rd);
  float effectiveSplay = GlassShapeP1.y;
  vec2 refractDir = vec2(0.0);
  vec2 sdfGradient = vec2(px / (halfW * halfW), py / (halfH * halfH));
  float gradientLength = length(sdfGradient);
  if (gradientLength > 0.000001) {
    vec2 gradientDir = -sdfGradient / gradientLength;
    float centerDistance = length(vec2(px, py));
    vec2 centerDir = centerDistance > 0.001 ? -vec2(px, py) / centerDistance : gradientDir;
    refractDir = mix(gradientDir, centerDir, effectiveSplay);
    float refractLength = length(refractDir);
    refractDir = refractLength < 0.000001 ? gradientDir : refractDir / refractLength;
  }
  return vec4(refractDir, offsetDist, 0.0);
}
