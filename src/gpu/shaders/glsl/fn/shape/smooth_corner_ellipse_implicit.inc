// The implicit ellipse equation f(q) = (x / radii.x)^2 + (y / radii.y)^2 - 1, negative inside the
// ellipse. The result is not a distance, and only its sign is meaningful.

highp float tgfxSmoothCornerEllipseImplicit(highp vec2 q, highp vec2 radii) {
  highp vec2 safeRadii = max(radii, vec2(1e-6));
  highp vec2 offset = q / safeRadii;
  return dot(offset, offset) - 1.0;
}
