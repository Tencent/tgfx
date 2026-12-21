// The antialiased coverage of a smoothed rounded rectangle stroke. The stroke band is the set of
// points whose distance to the contour is at most halfStrokeWidth, so the contour distance is
// shifted before the coverage ramp reads it.
//@op SmoothRRectDrawStrokeAA

highp float tgfxSmoothRRectDrawStrokeAA(highp vec2 localCoord, highp vec4 bounds,
                                        highp vec4 xRadii, highp vec4 yRadii, highp vec4 coeffs,
                                        highp vec3 arcCoeffs, highp float halfStrokeWidth) {
  TgfxSmoothCornerRegion region = tgfxSmoothCornerRegionAt(localCoord, bounds, xRadii, yRadii, coeffs);
  highp float rx = dot(region.inCorner, xRadii);
  highp float dist;
  if (rx > 0.0) {
    highp float ry = dot(region.inCorner, yRadii);
    highp vec2 q = vec2(dot(region.inCorner, region.dx), dot(region.inCorner, region.dy));
    bool isCircle = abs(rx - ry) <= 0.000244140625;
    dist = isCircle ? tgfxSmoothCornerCircleDistStroke(q, rx, coeffs, arcCoeffs)
                    : tgfxSmoothCornerEllipseDistStroke(q, vec2(rx, ry), coeffs, arcCoeffs);
  } else {
    highp vec2 d0 = localCoord - bounds.xy;
    highp vec2 d1 = bounds.zw - localCoord;
    dist = -min(min(d0.x, d0.y), min(d1.x, d1.y));
  }
  dist = abs(dist) - halfStrokeWidth;
  return clamp(0.5 - dist, 0.0, 1.0);
}
