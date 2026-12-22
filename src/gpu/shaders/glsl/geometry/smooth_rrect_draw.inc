// The antialiased coverage of a smoothed rounded rectangle fill. The geometry carries the axis
// scales, so the distance is already in the frame the coverage ramp is defined in.
//@op SmoothRRectDrawFillAA

highp float tgfxSmoothRRectDrawFillAA(highp vec2 localCoord, highp vec4 bounds, highp vec4 xRadii,
                                      highp vec4 yRadii, highp vec4 coeffs, highp vec3 arcCoeffs) {
  TgfxSmoothCornerRegion region = tgfxSmoothCornerRegionAt(localCoord, bounds, xRadii, yRadii, coeffs);
  highp float rx = dot(region.inCorner, xRadii);
  highp float dist;
  if (rx > 0.0) {
    highp float ry = dot(region.inCorner, yRadii);
    highp vec2 q = vec2(dot(region.inCorner, region.dx), dot(region.inCorner, region.dy));
    bool isCircle = abs(rx - ry) <= 0.000244140625;
    dist = isCircle ? tgfxSmoothCornerCircleDistFillAA(q, rx, coeffs, arcCoeffs)
                    : tgfxSmoothCornerEllipseDistFillAA(q, vec2(rx, ry), coeffs, arcCoeffs);
  } else {
    highp vec2 d0 = localCoord - bounds.xy;
    highp vec2 d1 = bounds.zw - localCoord;
    dist = -min(min(d0.x, d0.y), min(d1.x, d1.y));
  }
  return clamp(0.5 - dist, 0.0, 1.0);
}

// The non-antialiased coverage of a smoothed rounded rectangle fill. Only the inside/outside sign
// matters, so every corner form evaluates implicit equations and no distance solver runs.
//@op SmoothRRectDrawFillNonAA

highp float tgfxSmoothRRectDrawFillNonAA(highp vec2 localCoord, highp vec4 bounds,
                                         highp vec4 xRadii, highp vec4 yRadii, highp vec4 coeffs,
                                         highp vec3 arcCoeffs) {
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

// The antialiased coverage of a smoothed rounded rectangle stroke whose geometry keeps the unscaled
// local frame. The distances are computed in that frame, so the coverage ramp needs them converted
// into the scaled frame: scaled distance = local distance / |invScale * unitNormal|. Only the
// length of invScale * normal is used, so the normal's sign does not matter.
//@op SmoothRRectDrawStrokeUnscaledAA

highp float tgfxSmoothRRectDrawStrokeUnscaledAA(highp vec2 localCoord, highp vec4 bounds,
                                                highp vec4 xRadii, highp vec4 yRadii,
                                                highp vec4 coeffs, highp vec3 arcCoeffs,
                                                highp float halfStrokeWidth, highp vec2 invScale) {
  TgfxSmoothCornerRegion region = tgfxSmoothCornerRegionAt(localCoord, bounds, xRadii, yRadii, coeffs);
  highp float rx = dot(region.inCorner, xRadii);
  highp float dist;
  highp vec2 normal;
  if (rx > 0.0) {
    highp float ry = dot(region.inCorner, yRadii);
    highp vec2 q = vec2(dot(region.inCorner, region.dx), dot(region.inCorner, region.dy));
    bool isCircle = abs(rx - ry) <= 0.000244140625;
    highp vec3 distNormal =
        isCircle ? tgfxSmoothCornerCircleDistStrokeNormal(q, rx, coeffs, arcCoeffs)
                 : tgfxSmoothCornerEllipseDistStrokeNormal(q, vec2(rx, ry), coeffs, arcCoeffs);
    dist = distNormal.x;
    normal = distNormal.yz;
  } else {
    highp vec2 d0 = localCoord - bounds.xy;
    highp vec2 d1 = bounds.zw - localCoord;
    highp float edgeX = min(d0.x, d1.x);
    highp float edgeY = min(d0.y, d1.y);
    dist = -min(edgeX, edgeY);
    normal = edgeX <= edgeY ? vec2(1.0, 0.0) : vec2(0.0, 1.0);
  }
  dist = abs(dist) - halfStrokeWidth;
  highp float normalLength = max(length(normal), 1.1755e-38);
  dist /= length(invScale * normal) / normalLength;
  return clamp(0.5 - dist, 0.0, 1.0);
}
