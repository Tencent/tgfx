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
