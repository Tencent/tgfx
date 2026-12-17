// The non-antialiased coverage of a smoothed rounded rectangle fill. Only the inside/outside sign
// matters, so every corner form evaluates implicit equations and no distance solver runs.
//@op SmoothRRectDrawFillNonAA

float tgfxSmoothRRectDrawFillNonAA(vec2 localCoord, vec4 bounds, vec4 xRadii, vec4 yRadii,
                                   vec4 coeffs, vec3 arcCoeffs) {
  TgfxSmoothCornerRegion region = tgfxSmoothCornerRegionAt(localCoord, bounds, xRadii, yRadii, coeffs);
  highp float rx = dot(region.inCorner, xRadii);
  highp float dist;
  if (rx > 0.0) {
    highp float ry = dot(region.inCorner, yRadii);
    highp vec2 q = vec2(dot(region.inCorner, region.dx), dot(region.inCorner, region.dy));
    bool isCircle = abs(rx - ry) <= 0.000244140625;
    dist = isCircle ? tgfxSmoothCornerCircleDistFillNonAA(q, rx, coeffs, arcCoeffs)
                    : tgfxSmoothCornerEllipseDistFillNonAA(q, vec2(rx, ry), coeffs, arcCoeffs);
  } else {
    highp vec2 d0 = localCoord - bounds.xy;
    highp vec2 d1 = bounds.zw - localCoord;
    dist = -min(min(d0.x, d0.y), min(d1.x, d1.y));
  }
  return step(dist, 0.0);
}
