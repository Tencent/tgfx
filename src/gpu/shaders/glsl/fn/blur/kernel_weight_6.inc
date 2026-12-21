// Reads one half-kernel weight from the six packed slots a 1D blur with maxSigma 10 reaches: the
// tap range covers offsets 0 through 20, so the table needs six vec4 slots. The slot and the lane
// are picked with compile-time index chains rather than a dynamic index into a uniform array,
// which SwiftShader miscompiles (it silently reads zeros and drops the blur). The offset is a
// float so a runtime value (the IR loop counter) flows through it; the int fold happens here.
// This form drops the generic operator's slot-count guard and its unreached parameters: six slots
// are the whole table, so every branch is reachable and nothing has to fold away at run time.
//@op KernelWeight6
float tgfxKernelWeight6(vec4 kernelSlot0, vec4 kernelSlot1, vec4 kernelSlot2, vec4 kernelSlot3,
                        vec4 kernelSlot4, vec4 kernelSlot5, float offset) {
  int kernelOffset = abs(int(offset));
  int kernelSlot = kernelOffset / 4;
  vec4 kernelValues = kernelSlot0;
  if (kernelSlot == 1) {
    kernelValues = kernelSlot1;
  }
  if (kernelSlot == 2) {
    kernelValues = kernelSlot2;
  }
  if (kernelSlot == 3) {
    kernelValues = kernelSlot3;
  }
  if (kernelSlot == 4) {
    kernelValues = kernelSlot4;
  }
  if (kernelSlot == 5) {
    kernelValues = kernelSlot5;
  }
  int kernelLane = kernelOffset - kernelSlot * 4;
  float weight = kernelValues.x;
  if (kernelLane == 1) {
    weight = kernelValues.y;
  }
  if (kernelLane == 2) {
    weight = kernelValues.z;
  }
  if (kernelLane == 3) {
    weight = kernelValues.w;
  }
  return weight;
}
