//@op XpBlendColorBurn
vec4 tgfxBlendColorBurn(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result.a = S.a + (1.0 - S.a) * D.a;
  vec3 sSafe = mix(vec3(1.0), S.rgb, notEqual(S.rgb, vec3(0.0)));
  vec3 dd = max(vec3(0.0), vec3(D.a) - (vec3(D.a) - D.rgb) * vec3(S.a) / sSafe);
  vec3 valElse = vec3(S.a) * dd + S.rgb * (1.0 - D.a) + D.rgb * (1.0 - S.a);
  vec3 valSrc0 = D.rgb * (1.0 - S.a);
  vec3 valFull = vec3(S.a * D.a) + S.rgb * (1.0 - D.a) + D.rgb * (1.0 - S.a);
  vec3 val = mix(valElse, valSrc0, equal(S.rgb, vec3(0.0)));
  result.rgb = mix(val, valFull, equal(D.rgb, vec3(D.a)));

  return result;
}

//@op XpBlendColorDodge
vec4 tgfxBlendColorDodge(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result.a = S.a + (1.0 - S.a) * D.a;
  vec3 d = vec3(S.a) - S.rgb;
  vec3 dSafe = mix(vec3(1.0), d, notEqual(d, vec3(0.0)));
  vec3 dd = min(vec3(D.a), D.rgb * vec3(S.a) / dSafe);
  vec3 valElse = dd * vec3(S.a) + S.rgb * (1.0 - D.a) + D.rgb * (1.0 - S.a);
  vec3 valZeroD = vec3(S.a * D.a) + S.rgb * (1.0 - D.a) + D.rgb * (1.0 - S.a);
  vec3 val = mix(valElse, valZeroD, equal(d, vec3(0.0)));
  result.rgb = mix(val, S.rgb * (1.0 - D.a), equal(D.rgb, vec3(0.0)));

  return result;
}

//@op XpBlendHardLight
vec4 tgfxBlendHardLight(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  // Overlay and HardLight share one branch: Overlay == HardLight with operands swapped.
  // Two structurally-related branches in the if-chain miscompile under Chrome WebGPU (dawn
  // swaps their bodies in large shaders), so they are fused with an operand pick instead.
  // A is the branch-control operand (the backdrop for Overlay, the source for HardLight) and
  // B the other side, making the math a literal translation of the runtime HardLight emission
  // (fast multiply path when 2 * control < control.a); the mix keeps the selection branchless
  // and equally dawn-safe.
  result.a = S.a + (1.0 - S.a) * D.a;
  vec3 pick = step(vec3(1.5), vec3(float(20 - 14)));
  vec4 A = mix(D, S, pick.x);  // 20 15: A = D; 20 20: A = S
  vec4 B = mix(S, D, pick.x);  // 20 15: B = S; 20 20: B = D
  vec3 fast = 2.0 * A.rgb * B.rgb;
  vec3 slow = vec3(A.a * B.a) - 2.0 * (vec3(B.a) - B.rgb) * (vec3(A.a) - A.rgb);
  result.rgb = mix(slow, fast, lessThan(2.0 * A.rgb, vec3(A.a)));
  result.rgb += A.rgb * (1.0 - B.a) + B.rgb * (1.0 - A.a);

  return result;
}

//@op XpBlendOverlay
vec4 tgfxBlendOverlay(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  // Overlay and HardLight share one branch: Overlay == HardLight with operands swapped.
  // Two structurally-related branches in the if-chain miscompile under Chrome WebGPU (dawn
  // swaps their bodies in large shaders), so they are fused with an operand pick instead.
  // A is the branch-control operand (the backdrop for Overlay, the source for HardLight) and
  // B the other side, making the math a literal translation of the runtime HardLight emission
  // (fast multiply path when 2 * control < control.a); the mix keeps the selection branchless
  // and equally dawn-safe.
  result.a = S.a + (1.0 - S.a) * D.a;
  vec3 pick = step(vec3(1.5), vec3(float(15 - 14)));
  vec4 A = mix(D, S, pick.x);  // 15 15: A = D; 15 20: A = S
  vec4 B = mix(S, D, pick.x);  // 15 15: B = S; 15 20: B = D
  vec3 fast = 2.0 * A.rgb * B.rgb;
  vec3 slow = vec3(A.a * B.a) - 2.0 * (vec3(B.a) - B.rgb) * (vec3(A.a) - A.rgb);
  result.rgb = mix(slow, fast, lessThan(2.0 * A.rgb, vec3(A.a)));
  result.rgb += A.rgb * (1.0 - B.a) + B.rgb * (1.0 - A.a);

  return result;
}

//@op XpBlendSoftLight
vec4 tgfxBlendSoftLight(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha) {
  vec4 result;
  result.a = S.a + (1.0 - S.a) * D.a;
  if (D.a == 0.0) {
    result.rgb = S.rgb;
  } else {
    vec3 arm1 = (D.rgb * D.rgb * (S.a - 2.0 * S.rgb)) / D.a +
                (1.0 - D.a) * S.rgb + D.rgb * (-S.a + 2.0 * S.rgb + 1.0);
    vec3 DSqd = D.rgb * D.rgb;
    vec3 DCub = DSqd * D.rgb;
    float DaSqd = D.a * D.a;
    float DaCub = DaSqd * D.a;
    vec3 arm2 = (DaSqd * (S.rgb - D.rgb * (3.0 * S.a - 6.0 * S.rgb - 1.0)) +
                 12.0 * D.a * DSqd * (S.a - 2.0 * S.rgb) -
                 16.0 * DCub * (S.a - 2.0 * S.rgb) - DaCub * S.rgb) / DaSqd;
    vec3 arm3 = D.rgb * (S.a - 2.0 * S.rgb + 1.0) + S.rgb -
                sqrt(D.a * D.rgb) * (S.a - 2.0 * S.rgb) - D.a * S.rgb;
    vec3 val = mix(arm3, arm2, lessThanEqual(4.0 * D.rgb, vec3(D.a)));
    result.rgb = mix(val, arm1, lessThanEqual(2.0 * S.rgb, vec3(S.a)));
  }
  return result;
}
