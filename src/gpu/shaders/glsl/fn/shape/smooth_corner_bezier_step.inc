// One Gauss-Newton step toward the parameter of the nearest point on the cubic
//   B(t) = (1-t)^3*B0 + 3(1-t)^2*t*B1 + 3(1-t)*t^2*B2 + t^3*B3
// The step is t' = t - dot(B(t) - q, B'(t)) / dot(B'(t), B'(t)), with B(t) - q expanded in powers
// of t as d0 + d1*t + d2*t^2 + d3*t^3 and both values evaluated with Horner's scheme. The updated
// parameter is not clamped to [0, 1].

highp float tgfxSmoothCornerBezierStep(highp float t, highp vec2 d0, highp vec2 d1, highp vec2 d2,
                                       highp vec2 d3) {
  highp vec2 a2 = d2 + t * d3;
  highp vec2 a1 = d1 + t * a2;
  highp vec2 b2 = a2 + t * d3;
  highp vec2 offset = d0 + t * a1;
  highp vec2 deriv = a1 + t * b2;
  return t - dot(deriv, offset) / max(dot(deriv, deriv), 1.1755e-38);
}
