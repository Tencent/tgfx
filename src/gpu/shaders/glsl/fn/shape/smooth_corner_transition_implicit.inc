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

highp float tgfxSmoothCornerTransitionImplicit(highp vec2 q, highp float transitionStart,
                                               highp float step, highp float arcOffsetAlong,
                                               highp float arcOffsetCross) {
  highp float a = q.y / arcOffsetCross;
  highp float b = (q.x - transitionStart + arcOffsetAlong * q.y / arcOffsetCross) / (3.0 * step);
  return a * a - 6.0 * b * a - 8.0 * a - b * b * b;
}
