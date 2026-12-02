//@function transferTF
// The transfer-function evaluation, one channel at a time. Each channel takes a scalar ternary,
// the arithmetic the runtime text emitted: a vector mix() evaluates both arms and re-rounds the
// selected one, which shows up as a one-step difference once the color reaches 8-bit output.
vec3 transferTF(vec3 x, vec4 tf0, vec4 tf1, int tfType) {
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

