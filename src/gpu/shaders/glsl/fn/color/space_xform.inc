// The transfer-function evaluation, one channel at a time. Each channel takes a scalar ternary,
// the arithmetic the runtime text emitted: a vector mix() evaluates both arms and re-rounds the
// selected one, which shows up as a one-step difference once the color reaches 8-bit output.
vec3 tgfxTransferTF(vec3 x, vec4 tf0, vec4 tf1, int tfType) {
  float A = tf0[1], B = tf0[2], C = tf0[3];
  float D = tf1[0], E = tf1[1], F = tf1[2];
  vec3 v = abs(x);
  for (int i = 0; i < 3; i++) {
    float xi = v[i];
    if (tfType == 0) {
      float G = tf0[0];
      xi = (xi < D) ? (C * xi) + F : pow(A * xi + B, G) + E;
    } else if (tfType == 1) {
      float xC = pow(xi, C);
      xi = pow(max(A + B * xC, 0.0) / (D + E * xC), F);
    } else if (tfType == 2) {
      xi = (xi * A <= 1.0) ? pow(xi * A, B) : exp((xi - E) * C) + D;
      xi *= (F + 1.0);
    } else {
      xi /= (F + 1.0);
      xi = (xi <= 1.0) ? A * pow(xi, B) : C * log(xi - D) + E;
    }
    v[i] = xi;
  }
  return sign(x) * v;
}

vec4 tgfxApplyColorSpaceXform(vec4 color, int flags, vec4 srcTF0, vec4 srcTF1, int srcTFType,
                               highp vec4 srcOOTF, highp mat3 colorXform, highp vec4 dstOOTF,
                               vec4 dstTF0, vec4 dstTF1, int dstTFType) {
  vec4 outColor = color;
  if ((flags & 1) != 0) {
    float csAlpha = outColor.a;
    outColor = (csAlpha > 0.0) ? vec4(outColor.rgb / csAlpha, csAlpha) : vec4(0.0);
  }
  if ((flags & 2) != 0) {
    outColor.rgb = tgfxTransferTF(outColor.rgb, srcTF0, srcTF1, srcTFType);
  }
  if ((flags & 32) != 0) {
    float csSrcY = dot(outColor.rgb, srcOOTF.rgb);
    // The same association the runtime text spelled, (color * sign) * pow: grouping the two
    // factors first rounds differently by one step.
    outColor.rgb = outColor.rgb * sign(csSrcY) * pow(abs(csSrcY), srcOOTF.a);
  }
  if ((flags & 4) != 0) {
    outColor.rgb = colorXform * outColor.rgb;
  }
  if ((flags & 64) != 0) {
    float csDstY = dot(outColor.rgb, dstOOTF.rgb);
    outColor.rgb = outColor.rgb * sign(csDstY) * pow(abs(csDstY), dstOOTF.a);
  }
  if ((flags & 8) != 0) {
    outColor.rgb = tgfxTransferTF(outColor.rgb, dstTF0, dstTF1, dstTFType);
  }
  if ((flags & 16) != 0) {
    outColor.rgb *= outColor.a;
  }
  return outColor;
}

// The FP-tree entry for the color-space transform: the chain function's math with every input as a
// call argument, so a whole-program IR call can reach it. The body stays a single forward, so the
// transfer and gamut math keeps exactly one implementation.
//@op ColorSpaceXform
vec4 tgfxColorSpaceXform(vec4 color, int flags, vec4 srcTF0,
                         vec4 srcTF1, int srcTFType, highp vec4 srcOOTF,
                         highp mat3 colorXform, highp vec4 dstOOTF,
                         vec4 dstTF0, vec4 dstTF1, int dstTFType) {
  return tgfxApplyColorSpaceXform(color, flags, srcTF0, srcTF1, srcTFType, srcOOTF, colorXform,
                                   dstOOTF, dstTF0, dstTF1, dstTFType);
}
