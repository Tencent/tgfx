// The signed distance from q to the cubic over t in [0, 1], negative inside the shape. Each of the
// seeds 0, 0.5 and 1 runs the Gauss-Newton steps and is clamped afterwards. The endpoints are not
// compared on their own, so the caller ensures the nearest point to q is not an endpoint. The
// iteration count is a literal: a fill reads distances only inside the antialiasing ramp, while a
// stroke reads them farther out and takes one more step. The result also carries the unnormalized curve normal at the nearest point.

highp vec3 tgfxSmoothCornerBezierDistNormal3(highp vec2 q, highp vec2 b0, highp vec2 b1,
                                             highp vec2 b2, highp vec2 b3) {
  highp vec2 d3 = -b0 + 3.0 * b1 - 3.0 * b2 + b3;
  highp vec2 d2 = 3.0 * b0 - 6.0 * b1 + 3.0 * b2;
  highp vec2 d1 = -3.0 * b0 + 3.0 * b1;
  highp vec2 d0 = b0 - q;
  highp float nearestDistSq = 1.0e38;
  highp float nearestT = 0.0;
  highp float seed = 0.0;
  for (int i = 0; i < 3; i++) {
    highp float t = seed;
    for (int j = 0; j < 3; j++) {
      t = tgfxSmoothCornerBezierStep(t, d0, d1, d2, d3);
    }
    t = clamp(t, 0.0, 1.0);
    highp vec2 diff = ((d3 * t + d2) * t + d1) * t + d0;
    highp float distSq = dot(diff, diff);
    if (distSq < nearestDistSq) {
      nearestDistSq = distSq;
      nearestT = t;
    }
    seed += 0.5;
  }
  highp vec2 nearestDiff = ((d3 * nearestT + d2) * nearestT + d1) * nearestT + d0;
  highp vec2 nearestDeriv = (3.0 * d3 * nearestT + 2.0 * d2) * nearestT + d1;
  highp float side = nearestDeriv.y * nearestDiff.x - nearestDeriv.x * nearestDiff.y;
  return vec3(sqrt(nearestDistSq) * (side > 0.0 ? 1.0 : -1.0),
              vec2(nearestDeriv.y, -nearestDeriv.x));
}
