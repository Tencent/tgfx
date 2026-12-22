// The fragment position in each corner frame, with the vertex at the origin and the x/y axes
// pointing into the shape along the edges. The order matches the radii: TL, TR, BR, BL. inCorner is
// 1.0 for each corner whose region, extended by smoothing to transitionStart along both edges,
// contains the fragment; RRect limits the transitionStart sum of the two corners on each edge to
// the edge length, so adjacent regions never overlap. A zero-radius corner has no corner region,
// but step() still accepts fragments past its vertex, so those are cleared. The prefix-sum
// one-hot collapse keeps the first hit when adjacent regions share a fragment on their boundary.
struct TgfxSmoothCornerRegion {
  vec4 inCorner;
  highp vec4 dx;
  highp vec4 dy;
};


//@export
TgfxSmoothCornerRegion tgfxSmoothCornerRegionAt(highp vec2 localCoord, highp vec4 bounds,
                                                highp vec4 xRadii, highp vec4 yRadii,
                                                highp vec4 coeffs) {
  TgfxSmoothCornerRegion region;
  highp vec4 cornersX = vec4(bounds.x, bounds.z, bounds.z, bounds.x);
  highp vec4 cornersY = vec4(bounds.y, bounds.y, bounds.w, bounds.w);
  region.dx = (vec4(localCoord.x) - cornersX) * vec4(1.0, -1.0, -1.0, 1.0);
  region.dy = (vec4(localCoord.y) - cornersY) * vec4(1.0, 1.0, -1.0, -1.0);
  region.inCorner = step(region.dx, xRadii * coeffs.x) * step(region.dy, yRadii * coeffs.x);
  region.inCorner *= vec4(greaterThan(xRadii, vec4(0.0))) * vec4(greaterThan(yRadii, vec4(0.0)));
  highp vec4 prefixSum = vec4(0.0, region.inCorner.x, region.inCorner.x + region.inCorner.y,
                              region.inCorner.x + region.inCorner.y + region.inCorner.z);
  region.inCorner *= step(prefixSum, vec4(0.5));
  return region;
}

// The implicit equation of a smooth-corner transition curve, negative inside the shape. The result
// is not a distance, and its sign is meaningful only in the region where the caller selected this
// curve. The curve is the cubic Bezier with control points
//   B0 = (transitionStart, 0), B1 = (transitionStart - 2*step, 0),
//   B2 = (transitionStart - 3*step, 0), B3 = (transitionStart - 3*step - arcOffsetAlong, arcOffsetCross)
// whose parametric form is
//   X(t) = transitionStart - 6*step*t + 3*step*t^2 - arcOffsetAlong*t^3
//   Y(t) = arcOffsetCross*t^3
// With a = y / arcOffsetCross and b = (x - transitionStart + arcOffsetAlong*y / arcOffsetCross) /
// (3*step), the implicit equation is f(q) = a^2 - 6*b*a - 8*a - b^3.

//@export
highp float tgfxSmoothCornerTransitionImplicit(highp vec2 q, highp float transitionStart,
                                               highp float step, highp float arcOffsetAlong,
                                               highp float arcOffsetCross) {
  highp float a = q.y / arcOffsetCross;
  highp float b = (q.x - transitionStart + arcOffsetAlong * q.y / arcOffsetCross) / (3.0 * step);
  return a * a - 6.0 * b * a - 8.0 * a - b * b * b;
}
