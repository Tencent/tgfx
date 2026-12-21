// The coefficients of the retained arc C2 with unit radius, computed once per vertex: x and y are
// the sine and cosine of the angle the tangent turns through along C1, and z is the handle length
// of the cubic Bezier that approximates C2.
//@op SmoothCornerArcCoeffs
//@vert

highp vec3 tgfxSmoothCornerArcCoeffs(highp float smoothness) {
  highp float s = clamp(smoothness, 0.0, 1.0);
  highp float turnAngle = 3.14159265359 * 0.25 * s;
  highp float arcSweep = 3.14159265359 * 0.5 * (1.0 - s);
  highp float arcHandle = (4.0 / 3.0) * tan(arcSweep * 0.25);
  return vec3(sin(turnAngle), cos(turnAngle), arcHandle);
}
