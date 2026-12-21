// The approximate signed distance to an ellipse, negative inside. With f(q) the implicit ellipse
// equation and grad f(q) its gradient, the first-order displacement that lands q on the ellipse is
// d = f(q) / |grad f(q)|, which approaches the true distance as q nears the ellipse.

highp float tgfxSmoothCornerEllipseSampsonDist(highp vec2 q, highp vec2 radii) {
  highp vec2 safeRadii = max(radii, vec2(1e-6));
  highp vec2 offset = q / safeRadii;
  highp float fq = dot(offset, offset) - 1.0;
  highp vec2 grad = 2.0 * offset / safeRadii;
  return fq / max(length(grad), 1e-20);
}
