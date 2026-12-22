// The glass shape's refraction direction for the ellipse form with edge lighting on: the
// normalized-distance SDF, the edge band weight, the Figma-profile offset distance, and the ellipse
// gradient blended with the center direction. The body is the text route's emission, translated
// line for line; the text route emits the light block only when the light is enabled, so this
// variant carries it unconditionally.
//@op GlassSFDEllipse
vec4 tgfxGlassSFDEllipse(vec4 inputColor, highp vec4 GlassShapeP0, highp vec4 GlassShapeP1,
                         highp vec2 GlassLightDir) {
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
  float edgeBand = tgfxGlassEdgeBand(GlassShapeP1.w);
  float edgeWeight = tgfxGlassEdgeBandWeight(edgeDist, edgeBand);
  float rd = max(GlassShapeP0.w, 0.0001);
  float heightT = clamp((rd - edgeDist) / rd, 0.0, 1.0);
  float offsetDist = min(GlassShapeP1.x * rd * pow(heightT, 3.5), 0.999 * rd);
  float effectiveSplay = GlassShapeP1.y;
  // Keep a fallback direction so the analytical edge light still evaluates on degenerate gradient
  // pixels; only the direction computation is gated below, not the light response.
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
  // The edge light does not depend on the gradient direction, so it is evaluated outside the gate
  // above: degenerate gradient pixels keep a zero refraction (refractDir stays (0, 0)) but still
  // receive the analytical highlight.
  vec2 ellipseNormal = vec2(px / (halfW * halfW), py / (halfH * halfH));
  float ellipseLen = length(ellipseNormal);
  float faceLight = 0.0;
  if (ellipseLen > 0.000001) {
    faceLight = tgfxGlassFaceLight(ellipseNormal / ellipseLen, GlassLightDir);
  }
  float edgeLight = edgeWeight * faceLight;
  // bandRamp keeps the height squared as one term: dot * (h * h) * 0.05 rounds differently from
  // the inline dot * h * h * 0.05, and the text route multiplied the ramp as a single term.
  float bandRamp = heightT * heightT;
  float darkTerm = dot(refractDir, GlassLightDir) * bandRamp * 0.05;
  float lightResponse = edgeLight + darkTerm;
  return vec4(refractDir, offsetDist, lightResponse);
}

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
