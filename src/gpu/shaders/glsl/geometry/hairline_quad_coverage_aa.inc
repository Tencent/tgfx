// Hairline quad edge coverage with anti-aliasing, Loop-Blinn quadratic curve: u^2 - v = 0 defines the
// curve and the ramp scales with the coverage.
#ifndef TGSL_HAIRLINE_QUAD_COVERAGE_AA_INCLUDED
#define TGSL_HAIRLINE_QUAD_COVERAGE_AA_INCLUDED

//@op HairlineQuadCoverageAA

float tgfxHairlineQuadEdgeCoverageAA(vec4 hairQuadEdge, float coverageScale) {
  highp vec2 duvdx = dFdx(hairQuadEdge.xy);
  highp vec2 duvdy = dFdy(hairQuadEdge.xy);
  highp vec2 gF = vec2(2.0 * hairQuadEdge.x * duvdx.x - duvdx.y,
                       2.0 * hairQuadEdge.x * duvdy.x - duvdy.y);
  highp float edgeAlpha = hairQuadEdge.x * hairQuadEdge.x - hairQuadEdge.y;
  edgeAlpha = sqrt(edgeAlpha * edgeAlpha / dot(gF, gF));
  edgeAlpha = max(1.0 - edgeAlpha, 0.0);
  return coverageScale * edgeAlpha;
}


#endif  // TGSL_HAIRLINE_QUAD_COVERAGE_AA_INCLUDED
