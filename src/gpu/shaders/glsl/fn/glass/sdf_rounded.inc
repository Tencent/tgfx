// The glass shape's refraction direction for the rounded-rect form with edge lighting on: the SDF,
// the edge band weight, the Figma-profile offset distance, and the corner-compensated blend of the
// gradient and center directions. The body is the text route's emission, translated line for line;
// the text route emits the light block only when the light is enabled, so this variant carries it
// unconditionally.
//@op GlassSDFRounded
vec4 tgfxGlassSDFRounded(vec4 inputColor, highp vec4 GlassShapeP0, highp vec4 GlassShapeP1,
                         highp vec2 GlassLightDir) {
  vec2 glassUV = inputColor.xy;
  glassUV = vec2(glassUV.x, 1.0 - glassUV.y);
  float halfW = GlassShapeP0.x;
  float halfH = GlassShapeP0.y;
  vec2 glassPixel = glassUV * vec2(halfW * 2.0, halfH * 2.0);
  float px = glassPixel.x - halfW;
  float py = glassPixel.y - halfH;
  float cornerRadius = GlassShapeP0.z;
  float dx = abs(px) - halfW + cornerRadius;
  float dy = abs(py) - halfH + cornerRadius;
  float outside = length(max(vec2(dx, dy), vec2(0.0)));
  float outerSDF = outside + min(max(dx, dy), 0.0) - cornerRadius;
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
  vec2 absP = abs(vec2(px, py));
  float refractionDistance = GlassShapeP0.w;
  float r_effective = min(min(halfW, halfH), max(cornerRadius, refractionDistance));
  vec2 cornerCenter = vec2(halfW - r_effective, halfH - r_effective);
  vec2 relToCorner = absP - cornerCenter;
  float compensation = max(-min(relToCorner.x, relToCorner.y), 0.0);
  vec2 grad = relToCorner + vec2(compensation);
  float qx = absP.x - cornerCenter.x;
  float qy = absP.y - cornerCenter.y;
  float straightHalfW = max(cornerCenter.x, 0.0001);
  float straightHalfH = max(cornerCenter.y, 0.0001);
  float cornerWeightX = smoothstep(0.0, straightHalfW, absP.x);
  float cornerWeightY = smoothstep(0.0, straightHalfH, absP.y);
  float cornerWeight = (qx > 0.0 && qy > 0.0) ? 1.0 : ((qx > qy) ? cornerWeightY : cornerWeightX);
  effectiveSplay = min(cornerWeight + GlassShapeP1.y, 1.0);
  // Keep a fallback direction so the analytical edge light still evaluates on degenerate gradient
  // pixels; only the direction computation is gated below, not the light response.
  vec2 refractDir = vec2(0.0);
  float gradientLength = length(grad);
  if (gradientLength > 0.000001) {
    vec2 gradientDir = -vec2(sign(px) * grad.x, sign(py) * grad.y) / gradientLength;
    float centerDistance = length(vec2(px, py));
    vec2 centerDir = centerDistance > 0.001 ? -vec2(px, py) / centerDistance : gradientDir;
    refractDir = mix(gradientDir, centerDir, effectiveSplay);
    float refractLength = length(refractDir);
    refractDir = refractLength < 0.000001 ? gradientDir : refractDir / refractLength;
  }
  // The edge light does not depend on the gradient direction, so it is evaluated outside the gate
  // above: degenerate gradient pixels keep a zero refraction (refractDir stays (0, 0)) but still
  // receive the analytical highlight.
  // The face light blends axis-aligned normals with the corner arc's normal, so straight edges
  // light like flat faces and corners light like the quarter circle they follow.
  float lightCornerRadius = min(min(halfW, halfH), cornerRadius);
  float lightQx = abs(px) - (halfW - lightCornerRadius);
  float lightQy = abs(py) - (halfH - lightCornerRadius);
  float faceMix = smoothstep(-0.5 * edgeBand, 0.5 * edgeBand, lightQx - lightQy);
  float faceX = tgfxGlassFaceLight(vec2(sign(px), 0.0), GlassLightDir);
  float faceY = tgfxGlassFaceLight(vec2(0.0, sign(py)), GlassLightDir);
  float faceResponse = faceMix * faceX + (1.0 - faceMix) * faceY;
  vec2 arcVec = sign(vec2(px, py)) * vec2(lightQx, lightQy);
  float arcLen = length(arcVec);
  float arcResponse = 0.0;
  if (arcLen > 0.000001) {
    arcResponse = tgfxGlassFaceLight(arcVec / arcLen, GlassLightDir);
  }
  float arcWeight =
      smoothstep(0.0, 0.5 * edgeBand, lightQx) * smoothstep(0.0, 0.5 * edgeBand, lightQy);
  float faceLightValue = mix(faceResponse, arcResponse, arcWeight);
  float edgeLight = edgeWeight * faceLightValue;
  // bandRamp keeps the height squared as one term: dot * (h * h) * 0.05 rounds differently from
  // the inline dot * h * h * 0.05, and the text route multiplied the ramp as a single term.
  float bandRamp = heightT * heightT;
  float darkTerm = dot(refractDir, GlassLightDir) * bandRamp * 0.05;
  float lightResponse = edgeLight + darkTerm;
  return vec4(refractDir, offsetDist, lightResponse);
}

// The glass shape's refraction direction for the rounded-rect form with edge lighting off: the SDF
// and the Figma-profile offset distance, without the light block. The text route emits the light
// block only when the light is enabled, so this variant drops it together with the light direction
// and the edge band weight that only that block reads, and returns a zero light response.
//@op GlassSDFRoundedNoEdgeLight
vec4 tgfxGlassSDFRoundedNoEdgeLight(vec4 inputColor, highp vec4 GlassShapeP0,
                                    highp vec4 GlassShapeP1) {
  vec2 glassUV = inputColor.xy;
  glassUV = vec2(glassUV.x, 1.0 - glassUV.y);
  float halfW = GlassShapeP0.x;
  float halfH = GlassShapeP0.y;
  vec2 glassPixel = glassUV * vec2(halfW * 2.0, halfH * 2.0);
  float px = glassPixel.x - halfW;
  float py = glassPixel.y - halfH;
  float cornerRadius = GlassShapeP0.z;
  float dx = abs(px) - halfW + cornerRadius;
  float dy = abs(py) - halfH + cornerRadius;
  float outside = length(max(vec2(dx, dy), vec2(0.0)));
  float outerSDF = outside + min(max(dx, dy), 0.0) - cornerRadius;
  // An unordered distance must also leave the pixel transparent.
  if (!(outerSDF < 0.0)) {
    return vec4(0.0);
  }
  float edgeDist = -outerSDF;
  float rd = max(GlassShapeP0.w, 0.0001);
  float heightT = clamp((rd - edgeDist) / rd, 0.0, 1.0);
  float offsetDist = min(GlassShapeP1.x * rd * pow(heightT, 3.5), 0.999 * rd);
  float effectiveSplay = GlassShapeP1.y;
  vec2 absP = abs(vec2(px, py));
  float refractionDistance = GlassShapeP0.w;
  float r_effective = min(min(halfW, halfH), max(cornerRadius, refractionDistance));
  vec2 cornerCenter = vec2(halfW - r_effective, halfH - r_effective);
  vec2 relToCorner = absP - cornerCenter;
  float compensation = max(-min(relToCorner.x, relToCorner.y), 0.0);
  vec2 grad = relToCorner + vec2(compensation);
  float qx = absP.x - cornerCenter.x;
  float qy = absP.y - cornerCenter.y;
  float straightHalfW = max(cornerCenter.x, 0.0001);
  float straightHalfH = max(cornerCenter.y, 0.0001);
  float cornerWeightX = smoothstep(0.0, straightHalfW, absP.x);
  float cornerWeightY = smoothstep(0.0, straightHalfH, absP.y);
  float cornerWeight = (qx > 0.0 && qy > 0.0) ? 1.0 : ((qx > qy) ? cornerWeightY : cornerWeightX);
  effectiveSplay = min(cornerWeight + GlassShapeP1.y, 1.0);
  vec2 refractDir = vec2(0.0);
  float gradientLength = length(grad);
  if (gradientLength > 0.000001) {
    vec2 gradientDir = -vec2(sign(px) * grad.x, sign(py) * grad.y) / gradientLength;
    float centerDistance = length(vec2(px, py));
    vec2 centerDir = centerDistance > 0.001 ? -vec2(px, py) / centerDistance : gradientDir;
    refractDir = mix(gradientDir, centerDir, effectiveSplay);
    float refractLength = length(refractDir);
    refractDir = refractLength < 0.000001 ? gradientDir : refractDir / refractLength;
  }
  return vec4(refractDir, offsetDist, 0.0);
}
