// The non-antialiased coverage of a smoothed rounded rectangle stroke. The contour distance still
// has to be accurate out to the stroke width, so this variant keeps the cubic distance solver and
// only the coverage ramp turns into a hard step.
//@op SmoothRRectDrawStrokeNonAA

highp float tgfxSmoothRRectDrawStrokeNonAA(highp vec2 localCoord, highp vec4 bounds,
                                           highp vec4 xRadii, highp vec4 yRadii,
                                           highp vec4 coeffs, highp vec3 arcCoeffs,
                                           highp float halfStrokeWidth) {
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
  return step(dist, 0.0);
}
