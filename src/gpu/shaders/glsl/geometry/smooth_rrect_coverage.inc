// The analytic coverage of a smoothed rounded rectangle clip. Fragments inside a corner region take
// the distance to that corner's contour and the others take the distance to the nearest edge. The
// antialiasing mode rides the runtime flag, so one program serves both, which is the trade-off the
// plain rounded-rect coverage makes as well. The device-to-local map is always supplied, identity
// when no transform applies, so no second variant exists.
//@op SmoothRRectCoverage

vec4 tgfxSmoothRRectCoverage(highp vec4 color, highp vec2 fragCoord, highp vec4 bounds,
                             highp vec4 xRadii, highp vec4 yRadii, highp float antiAlias,
                             highp vec4 coeffs, highp vec3 arcCoeffs, highp mat3 deviceToLocal) {
  bool aa = antiAlias > 0.5;
  highp vec3 hl = deviceToLocal * vec3(fragCoord, 1.0);
  highp vec2 localCoord = hl.xy / hl.z;
  TgfxSmoothCornerRegion region = tgfxSmoothCornerRegionAt(localCoord, bounds, xRadii, yRadii, coeffs);
  highp float rx = dot(region.inCorner, xRadii);
  highp float dist;
  if (rx > 0.0) {
    highp float ry = dot(region.inCorner, yRadii);
    highp vec2 q = vec2(dot(region.inCorner, region.dx), dot(region.inCorner, region.dy));
    bool isCircle = abs(rx - ry) <= 0.000244140625;
    if (isCircle) {
      dist = aa ? tgfxSmoothCornerCircleDistFillAA(q, rx, coeffs, arcCoeffs)
                : tgfxSmoothCornerCircleDistFillNonAA(q, rx, coeffs, arcCoeffs);
    } else {
      dist = aa ? tgfxSmoothCornerEllipseDistFillAA(q, vec2(rx, ry), coeffs, arcCoeffs)
                : tgfxSmoothCornerEllipseDistFillNonAA(q, vec2(rx, ry), coeffs, arcCoeffs);
    }
  } else {
    highp vec2 d0 = localCoord - bounds.xy;
    highp vec2 d1 = bounds.zw - localCoord;
    dist = -min(min(d0.x, d0.y), min(d1.x, d1.y));
  }
  highp float coverage = aa ? clamp(0.5 - dist, 0.0, 1.0) : step(dist, 0.0);
  return color * coverage;
}
