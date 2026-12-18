/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "gpu/ProgramAssembler.h"
#include "gpu/glsl/GLSLPrinter.h"
#include "gpu/glslfront/GlslFront.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gpu/printers/WGSLDialect.h"
#include "gtest/gtest.h"

namespace tgfx {

namespace {

bool BuildStage(const std::string& source, ShaderStage stage, std::string* error) {
  ProgramIRBuilder builder;
  std::string frontError = {};
  if (!glslfront::BuildGlslStage(source, stage, &builder, &frontError)) {
    *error = "front end: " + frontError;
    if (builder.Failed()) {
      *error += " | builder: " + builder.Failure();
    }
    return false;
  }
  std::string validationError = {};
  if (!ValidateProgramIRStage(builder.IR(), stage, &validationError)) {
    *error = "validation: " + validationError;
    if (builder.Failed()) {
      *error += " | builder: " + builder.Failure();
    }
    return false;
  }
  return true;
}

}  // namespace

TEST(GlslFrontTest, LowersTheBaseTextureCopy) {
  static const char* kVertex = R"(
in vec2 aPosition;
in vec2 aTextureCoord;
out vec2 vertexColor;
void main() {
  gl_Position = vec4(aPosition.xy, 0, 1);
  vertexColor = aTextureCoord;
}
)";
  static const char* kFragment = R"(
precision mediump float;
in vec2 vertexColor;
uniform sampler2D sTexture;
out vec4 tgfx_FragColor;

void main() {
    tgfx_FragColor = texture(sTexture, vertexColor);
}
)";
  std::string error = {};
  ASSERT_TRUE(BuildStage(kVertex, ShaderStage::Vertex, &error)) << error;
  ASSERT_TRUE(BuildStage(kFragment, ShaderStage::Fragment, &error)) << error;
}

TEST(GlslFrontTest, LowersAUniformBlockAndHelperFunctions) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
uniform sampler2D sTexture;
layout(std140) uniform Args {
    float mBrightness;
    float mContrast;
};
out vec4 tgfx_FragColor;

#define EPSILON 1e-10
vec3 saturate(vec3 v) { return clamp(v, vec3(0.0), vec3(1.0)); }

vec3 HUEtoRGB(float H) {
    float R = abs(H * 6.0 - 3.0) - 1.0;
    float G = 2.0 - abs(H * 6.0 - 2.0);
    float B = 2.0 - abs(H * 6.0 - 4.0);
    return saturate(vec3(R,G,B));
}

vec3 RGBtoHCV(vec3 RGB) {
    vec4 P = (RGB.g < RGB.b) ? vec4(RGB.bg, -1.0, 2.0/3.0) : vec4(RGB.gb, 0.0, -1.0/3.0);
    vec4 Q = (RGB.r < P.x) ? vec4(P.xyw, RGB.r) : vec4(RGB.r, P.yzx);
    float C = Q.x - min(Q.w, Q.y);
    float H = abs((Q.w - Q.y) / (6.0 * C + EPSILON) + Q.z);
    return vec3(H, C, Q.x);
}

void main() {
    vec4 color = texture(sTexture, vertexColor);
    vec3 hsv = RGBtoHCV(color.rgb * mContrast + 0.5 - mContrast * 0.5);
    hsv.z *= (mBrightness + 1.0);
    vec3 rgb = HUEtoRGB(hsv.x);
    tgfx_FragColor = vec4(rgb * color.a, color.a);
}
)";
  std::string error = {};
  ASSERT_TRUE(BuildStage(kFragment, ShaderStage::Fragment, &error)) << error;
}

TEST(GlslFrontTest, LowersALoopATernaryAndLogicalTests) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
uniform sampler2D sTexture;
layout(std140) uniform Args {
    float uAmount;
    int uMirror;
};
out vec4 tgfx_FragColor;

const float sampleCount = 16.0;

void main() {
    vec2 oneStep = 1.0 / sampleCount * vertexColor * uAmount;
    vec4 color = texture(sTexture, vertexColor);
    for (int i = 1; i < 8; ++i) {
        color += texture(sTexture, vertexColor + oneStep * float(i));
    }
    float edge = color.a * vertexColor.x;
    vec4 result = (color.a > 0.0 && color.a < 0.9) ? color : vec4(0.0);
    if (uMirror != 0) {
        result = result * (1.0 - edge);
    }
    tgfx_FragColor = result / sampleCount;
}
)";
  std::string error = {};
  ASSERT_TRUE(BuildStage(kFragment, ShaderStage::Fragment, &error)) << error;
}

TEST(GlslFrontTest, LowersAFloatLoopAStructParameterAndAMainReturn) {
  static const char* kFragment = R"(
precision mediump float;
in vec2 vertexColor;
uniform sampler2D sTexture;
layout(std140) uniform Args {
    float inBlack;
    float inWhite;
    float gamma;
};
out vec4 tgfx_FragColor;

struct LevelParam {
    float inBlack;
    float inWhite;
    float gamma;
};

float level(float pixel, LevelParam param) {
    float x = (pixel * 255.0 - param.inBlack) / (param.inWhite - param.inBlack);
    return clamp(pow(x, 1.0 / param.gamma), 0.0, 1.0);
}

void main() {
    vec4 color = texture(sTexture, vertexColor);
    if (color.a == 0.0) {
        tgfx_FragColor = color;
        return;
    }
    float sum = 0.0;
    for (float i = 0.0; i <= 180.0; i += 11.25) {
        sum += level(color.r, LevelParam(inBlack, inWhite, gamma)) * (i * 0.017453);
    }
    tgfx_FragColor = vec4(sum, sum, sum, color.a);
}
)";
  std::string error = {};
  ASSERT_TRUE(BuildStage(kFragment, ShaderStage::Fragment, &error)) << error;
}

TEST(GlslFrontTest, LowersAnArrayVaryingOnBothStages) {
  static const char* kVertex = R"(
in vec2 aPosition;
in vec2 aTextureCoord;
layout(std140) uniform VertexUniforms {
    float textureOffsetH;
    float textureOffsetV;
};
out vec2 blurCoordinates[5];
void main() {
    gl_Position = vec4(aPosition.xy, 0, 1);
    vec2 singleStepOffset = vec2(textureOffsetH, textureOffsetV);
    blurCoordinates[0] = aTextureCoord.xy;
    blurCoordinates[1] = aTextureCoord.xy + singleStepOffset * 1.182425;
    blurCoordinates[2] = aTextureCoord.xy - singleStepOffset * 1.182425;
    blurCoordinates[3] = aTextureCoord.xy + singleStepOffset * 3.029312;
    blurCoordinates[4] = aTextureCoord.xy - singleStepOffset * 3.029312;
}
)";
  static const char* kFragment = R"(
precision mediump float;
uniform sampler2D sTexture;
in highp vec2 blurCoordinates[5];
out vec4 tgfx_FragColor;
void main() {
    lowp vec4 sum = vec4(0.0);
    sum += texture(sTexture, blurCoordinates[0]) * 0.398943;
    sum += texture(sTexture, blurCoordinates[1]) * 0.295963;
    sum += texture(sTexture, blurCoordinates[2]) * 0.295963;
    sum += texture(sTexture, blurCoordinates[3]) * 0.004566;
    sum += texture(sTexture, blurCoordinates[4]) * 0.004566;
    tgfx_FragColor = sum;
}
)";
  std::string error = {};
  ASSERT_TRUE(BuildStage(kVertex, ShaderStage::Vertex, &error)) << error;
  ASSERT_TRUE(BuildStage(kFragment, ShaderStage::Fragment, &error)) << error;
}

TEST(GlslFrontTest, LowersAMatrixUniformAndTwoSamplers) {
  static const char* kFragment = R"(
precision mediump float;
in highp vec2 vertexColor;
uniform sampler2D sTexture;
uniform sampler2D mapTexture;
layout(std140) uniform FilterUniforms {
    vec4 uFlags;
    mat4 uInputMatrix;
    vec2 uInputSize;
};
out vec4 tgfx_FragColor;

const float kEps = 0.0001;

void main() {
    vec2 uv = (uInputMatrix * vec4(vertexColor, 0.0, 1.0)).xy / uInputSize;
    vec4 d = mix(texture(mapTexture, uv), texture(sTexture, uv), uFlags.x);
    tgfx_FragColor = mix(vec4(0.0), d, uFlags.y) + vec4(kEps);
}
)";
  std::string error = {};
  ASSERT_TRUE(BuildStage(kFragment, ShaderStage::Fragment, &error)) << error;
}

TEST(GlslFrontTest, RefusesAConstructTheIRCannotCarry) {
  // An out parameter of a struct type has no entry value: the IR copies a struct field by field,
  // so the caller has to write one inout instead.
  static const char* kFragment = R"(
precision mediump float;
in vec2 vertexColor;
struct Shape {
    float a;
};
out vec4 tgfx_FragColor;
void pick(out Shape shape) {
    shape.a = 1.0;
}
void main() {
    Shape shape;
    shape.a = vertexColor.x;
    pick(shape);
    tgfx_FragColor = vec4(shape.a);
}
)";
  std::string error = {};
  EXPECT_FALSE(BuildStage(kFragment, ShaderStage::Fragment, &error));
  EXPECT_NE(error.find("an out parameter of a struct type has no entry value; write it inout"),
            std::string::npos)
      << error;
}
// The math builtins lower to IR math nodes, per component for a vector operand, and the forms the
// IR has no node for are composed from them: fract and mod from a floor, step from a clamp and a
// floor, length from a sum of squares.
TEST(GlslFrontTest, LowersTheMathBuiltins) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
uniform sampler2D sTexture;
layout(std140) uniform Args {
    mat4 uMatrix;
    float uEdge;
};
out vec4 tgfx_FragColor;
void main() {
    vec4 color = texture(sTexture, vertexColor);
    vec2 point = vertexColor - vec2(0.5);
    float radius = atan(point.y, point.x);
    float weight = length(point) + sqrt(color.r) + cos(radius) + sin(radius) - floor(color.g);
    weight += fract(color.b) + mod(color.r, 2.0) + step(uEdge, color.a);
    vec2 mask = step(vec2(uEdge), point);
    mat3 narrowed = mat3(uMatrix);
    tgfx_FragColor = vec4(weight * mask, (narrowed * vec3(point, 1.0)).x, color.a);
}
)";
  std::string error = {};
  ASSERT_TRUE(BuildStage(kFragment, ShaderStage::Fragment, &error)) << error;
}

// The shaders a downstream runtime effect library carries, when a directory of .glsl files is
// named through TGFX_GLSL_CORPUS_DIR. The stage is read from the source: a body that writes
// gl_Position is a vertex stage and every other file is a fragment stage.
TEST(GlslFrontTest, LowersEveryShaderInTheNamedCorpusDirectory) {
  const auto* directory = std::getenv("TGFX_GLSL_CORPUS_DIR");
  if (directory == nullptr) {
    GTEST_SKIP() << "TGFX_GLSL_CORPUS_DIR names no corpus directory";
  }
  std::vector<std::filesystem::path> files = {};
  for (const auto& entry : std::filesystem::directory_iterator(directory)) {
    if (entry.is_regular_file() && entry.path().extension() == ".glsl") {
      files.push_back(entry.path());
    }
  }
  if (files.empty()) {
    GTEST_SKIP() << "the corpus directory carries no .glsl file";
  }
  std::sort(files.begin(), files.end());
  for (const auto& file : files) {
    std::ifstream stream(file);
    std::stringstream buffer;
    buffer << stream.rdbuf();
    const auto source = buffer.str();
    const auto stage = source.find("gl_Position") != std::string::npos ? ShaderStage::Vertex
                                                                       : ShaderStage::Fragment;
    std::string error = {};
    EXPECT_TRUE(BuildStage(source, stage, &error)) << file.filename().string() << ": " << error;
  }
}
// The integer remainder, the bitwise operations, the shifts and their compound spellings, with
// the precedence GLSL gives them: a user's shader writes them the way C does.
TEST(GlslFrontTest, LowersTheIntegerOperations) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
uniform sampler2D sTexture;
layout(std140) uniform Args {
    int mSeed;
};
out vec4 tgfx_FragColor;
void main() {
    int k = mSeed;
    int r = -k % 3;
    k &= 10;
    k |= 3;
    k ^= 5;
    k <<= 2;
    k >>= 1;
    k = (k & 1) | (k << 2) ^ (k >> 1) + k % 2;
    tgfx_FragColor = texture(sTexture, vertexColor) * float(r + k);
}
)";
  std::string error = {};
  ASSERT_TRUE(BuildStage(kFragment, ShaderStage::Fragment, &error)) << error;
}

// A float remainder has no portable form; the GLSL builtin mod() is the one to write.
TEST(GlslFrontTest, RefusesAFloatRemainder) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
void main() {
    float f = vertexColor.x % 0.5;
    tgfx_FragColor = vec4(f);
}
)";
  std::string error = {};
  EXPECT_FALSE(BuildStage(kFragment, ShaderStage::Fragment, &error));
  EXPECT_NE(error.find("use mod() on floats"), std::string::npos) << error;
}

namespace {

// The float literals a stage carries, so a test can tell which branch a conditional picked.
std::vector<float> FloatConstantsOf(const tgfx::ProgramIRBuilder& builder,
                                    tgfx::ShaderStage stage) {
  std::vector<float> values = {};
  for (const auto& node : builder.IR().Stage(stage).nodes) {
    if (node.kind == tgfx::IRNodeKind::ConstFloat) {
      float value = 0.0f;
      std::memcpy(&value, &node.aux, sizeof(value));
      values.push_back(value);
    }
  }
  return values;
}

}  // namespace

// A function-like macro: its arguments land in place of its parameters, and one macro may call
// another, including a use nested inside another use's argument.
TEST(GlslFrontTest, ExpandsFunctionLikeMacros) {
  static const char* kFragment = R"(
#define SCALE(x, f) ((x) * (f))
#define TWICE(x) SCALE(x, 2.0)
#define NEST(a, b) ((a) + (b))
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
void main() {
    tgfx_FragColor = vec4(TWICE(vertexColor.x), NEST(vertexColor.y, NEST(1.0, 2.0)), 0.0, 1.0);
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;
  // The 2.0 the first macro passes and the 1.0 and 2.0 the nested use names all reach the stage.
  const auto constants = FloatConstantsOf(builder, tgfx::ShaderStage::Fragment);
  for (const auto expected : {2.0f, 1.0f, 2.0f}) {
    EXPECT_NE(std::find(constants.begin(), constants.end(), expected), constants.end()) << expected;
  }
}

// The #if family picks a branch by C's integer constant expression over the macros: arithmetic,
// comparisons, the logical, bitwise and shift operators, defined(), ?:, #elif, #else, #ifdef,
// #ifndef and nesting, with a chain inside a region that does not run never running either.
TEST(GlslFrontTest, PicksTheBranchOfAConditional) {
  static const char* kFragment = R"(
#define MODE 2
#define QUOTED 0x10
#if MODE == 1
#define LEVEL 0.25
#elif MODE == 2 && (QUOTED == 16) && (7 % 3 == 1) && (1 << 3 == 8) && (16 >> 2 == 4) && ((5 & 3) == 1) && ((5 | 3) == 7) && ((5 ^ 3) == 6) && (~0 == -1) && (-1 < 0)
#define LEVEL 0.5
#else
#define LEVEL 0.75
#endif
#if defined(NOT_THERE)
#define EXTRA 9.0
#else
#define EXTRA 3.0
#endif
#ifndef NOT_THERE
#define THIRD 4.0
#else
#define THIRD 8.0
#endif
#if 0
#if 1
#define WRONG 7.0
#endif
#else
#define FOURTH 6.0
#endif
#if 1 ? 5 > 4 : 1 / 0
#define FIFTH 1.0
#else
#define FIFTH 2.0
#endif
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
void main() {
    tgfx_FragColor = vec4(LEVEL, EXTRA, THIRD, FOURTH + FIFTH);
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;
  const auto constants = FloatConstantsOf(builder, tgfx::ShaderStage::Fragment);
  for (const auto expected : {0.5f, 3.0f, 4.0f, 6.0f, 1.0f}) {
    EXPECT_NE(std::find(constants.begin(), constants.end(), expected), constants.end()) << expected;
  }
  for (const auto unwanted : {0.25f, 0.75f, 9.0f, 8.0f, 7.0f, 2.0f}) {
    EXPECT_EQ(std::find(constants.begin(), constants.end(), unwanted), constants.end()) << unwanted;
  }
}

// A preprocessor line that does not hold fails with its reason.
TEST(GlslFrontTest, RefusesABrokenPreprocessorLine) {
  static const char* kTail =
      "precision highp float;\nout vec4 tgfx_FragColor;\n"
      "void main() { tgfx_FragColor = vec4(1.0); }\n";
  struct Case {
    std::string source;
    const char* reason;
  };
  static const Case cases[] = {
      {std::string("#if 1\n") + kTail, "has no '#endif'"},
      {std::string("#else\n") + kTail, "'#else' has no #if"},
      {std::string("#elif 1\n") + kTail, "'#elif' has no #if"},
      {std::string("#error this one is broken\n") + kTail, "#error this one is broken"},
      {std::string("#if 1\nprecision highp float;\nout vec4 c;\n#else\nprecision highp float;\n"
                   "out vec4 c;\n#else\nprecision highp float;\nout vec4 c;\n#endif\n"),
       "a second '#else'"},
      {std::string("#if 1 / 0\n") + kTail + "#endif\n", "divides by zero"},
      {std::string("#if defined(1 + 1)\n") + kTail + "#endif\n", "'defined' reads no macro name"},
      {std::string("#define 1BAD 2\n") + kTail, "#define names no macro"},
      {std::string("#define BAD(a, b ((a) * (b))\n") + kTail,
       "the parameter list of 'BAD' does not close"},
      {std::string("#include \"other.glsl\"\n") + kTail,
       "does not support the '#include' directive"},
      {std::string("#define LOOP LOOP\n") + kTail + "void use() { tgfx_FragColor = vec4(LOOP); }\n",
       "does not stop expanding"},
      {std::string("#define SCALE(a, b) ((a) * (b))\n") + kTail +
           "void use() { tgfx_FragColor = vec4(SCALE(1.0)); }\n",
       "takes 2 argument(s), not 1"},
      {std::string("#define OPEN(a) ((a) + 1.0)\n") + kTail +
           "void use() { tgfx_FragColor = OPEN(1.0",
       "does not close its argument list"},
  };
  for (const auto& entry : cases) {
    tgfx::ProgramIRBuilder builder;
    std::string error = {};
    EXPECT_FALSE(tgfx::glslfront::BuildGlslStage(entry.source, tgfx::ShaderStage::Fragment,
                                                 &builder, &error))
        << entry.source;
    EXPECT_NE(error.find(entry.reason), std::string::npos)
        << entry.source << " -> [" << error << "]";
  }
}

// A struct a shader writes the way C writes one: declared and assigned member by member, at any
// depth; assigned as a whole from another struct or from a constructor; a member of a member
// written or a component of a member selected.
TEST(GlslFrontTest, LowersStructsThatAreAssigned) {
  static const char* kFragment = R"(
struct Inner {
    float a;
};
struct Outer {
    Inner i;
    vec2 b;
};
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
void main() {
    Outer o;
    o.i.a = vertexColor.x;
    o.b = vertexColor;
    o.b.x = 0.5;
    Outer p = Outer(Inner(1.0), vertexColor.yx);
    o = p;
    tgfx_FragColor = vec4(o.i.a, o.b.xy, 1.0);
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;
}

// A member of a struct that is never assigned cannot be read, and a constructor that does not
// match the struct's fields is refused with the counts.
TEST(GlslFrontTest, RefusesAnUnassignedStructMemberAndAMismatchedConstructor) {
  struct Case {
    const char* body;
    const char* reason;
  };
  static const Case cases[] = {
      {"void main() { S s; tgfx_FragColor = vec4(s.a); }\n", "'s.a' is read before it is assigned"},
      {"void main() { S s; s = S(1.0, 2.0); tgfx_FragColor = vec4(s.a); }\n",
       "takes 1 components but its operands supply 2"},
  };
  for (const auto& entry : cases) {
    const auto source = std::string(
                            "struct S { float a; };\nprecision highp float;\n"
                            "out vec4 tgfx_FragColor;\n") +
                        entry.body;
    tgfx::ProgramIRBuilder builder;
    std::string error = {};
    EXPECT_FALSE(
        tgfx::glslfront::BuildGlslStage(source, tgfx::ShaderStage::Fragment, &builder, &error))
        << entry.body;
    EXPECT_NE(error.find(entry.reason), std::string::npos) << entry.body << " -> " << error;
  }
}

// The vector builtins the IR has no node for are composed from the ones it has: normalize and
// distance from a length, cross from three differences, reflect and refract from a dot product,
// and sign from two steps, which reads the three cases without opening a region.
TEST(GlslFrontTest, LowersTheComposedVectorBuiltins) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
uniform sampler2D sTexture;
layout(std140) uniform Args {
    float uRatio;
};
out vec4 tgfx_FragColor;
void main() {
    vec3 incident = vec3(vertexColor, 1.0);
    vec3 normal = normalize(vec3(1.0, 2.0, 3.0));
    vec3 side = cross(incident, normal);
    float reach = distance(incident.xy, normal.xy) + length(side);
    vec3 bounced = reflect(incident, normal);
    vec3 through = refract(incident, normal, uRatio);
    vec2 signs = sign(vertexColor) + vec2(sign(-vertexColor.x), sign(0.0));
    vec2 unit = normalize(vertexColor);
    tgfx_FragColor = texture(sTexture, vertexColor) * vec4(
        reach + side.z, bounced.x + through.y, signs.x + signs.y, unit.y + through.z);
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;
}

TEST(GlslFrontTest, RefusesAComposedBuiltinWithTheWrongOperands) {
  static const char* kHead =
      "precision highp float;\nin vec2 vertexColor;\n"
      "out vec4 tgfx_FragColor;\nvoid main() {\n";
  static const char* kTail = "    tgfx_FragColor = vec4(r);\n}\n";
  struct Case {
    const char* body;
    const char* reason;
  };
  static const Case cases[] = {
      {"    float r = normalize(1.0, 2.0);\n", "normalize() takes one operand"},
      {"    float r = cross(vec2(1.0), vec2(2.0)).x;\n", "cross() takes two vec3 operands"},
      {"    float r = reflect(vec3(1.0), vec4(1.0)).x;\n",
       "reflect() takes an incident and a normal of one type"},
      {"    float r = refract(vec3(1.0), vec3(1.0)).x;\n",
       "refract() takes an incident and a normal of one type, and a float ratio"},
      {"    float r = distance(vec2(1.0), vec3(1.0)).x;\n",
       "distance() takes two operands of one type"},
      {"    float r = sign(1.0, 2.0);\n", "sign() takes one operand"},
  };
  for (const auto& entry : cases) {
    const auto source = std::string(kHead) + entry.body + kTail;
    tgfx::ProgramIRBuilder builder;
    std::string error = {};
    EXPECT_FALSE(
        tgfx::glslfront::BuildGlslStage(source, tgfx::ShaderStage::Fragment, &builder, &error))
        << entry.body;
    EXPECT_NE(error.find(entry.reason), std::string::npos) << entry.body << " -> " << error;
  }
}

// A column of a matrix, by a constant index, on a value in hand and on a uniform member, and a
// matrix product, which the front end builds column by column.
TEST(GlslFrontTest, LowersMatrixColumnsAndProducts) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
layout(std140) uniform Args {
    mat4 uMatrix;
};
out vec4 tgfx_FragColor;
void main() {
    mat2 pair = mat2(vertexColor, vertexColor.yx);
    mat4 left = uMatrix;
    mat4 product = left * mat4(1.0);
    mat3 narrow = mat3(product);
    tgfx_FragColor = vec4(pair[0] + pair[1], product[3].x, narrow[0].y * uMatrix[2].z);
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;
}

TEST(GlslFrontTest, RefusesAMatrixColumnItCannotRead) {
  static const char* kHead =
      "precision highp float;\nin vec2 vertexColor;\n"
      "out vec4 tgfx_FragColor;\nvoid main() {\n";
  static const char* kTail = "    tgfx_FragColor = vec4(r);\n}\n";
  struct Case {
    const char* body;
    const char* reason;
  };
  static const Case cases[] = {
      {"    mat4 a = mat4(1.0);\n    int i = int(vertexColor.x);\n    vec4 r = a[i];\n",
       "a matrix column must be indexed by a constant"},
      {"    mat2 a = mat2(1.0);\n    vec4 r = a[2];\n",
       "a matrix column is read by a constant index inside the matrix"},
  };
  for (const auto& entry : cases) {
    const auto source = std::string(kHead) + entry.body + kTail;
    tgfx::ProgramIRBuilder builder;
    std::string error = {};
    EXPECT_FALSE(
        tgfx::glslfront::BuildGlslStage(source, tgfx::ShaderStage::Fragment, &builder, &error))
        << entry.body;
    EXPECT_NE(error.find(entry.reason), std::string::npos) << entry.body << " -> " << error;
  }
}

// An out or an inout parameter lives in a slot of its own and is written back into the argument
// when the body is done: a scalar, a vector, a member of a struct, a whole struct, and an argument
// a loop calls the function with.
TEST(GlslFrontTest, LowersOutAndInoutParameters) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
struct Pair {
    float a;
    vec2 b;
};
void bump(inout float f) {
    f = f * 2.0 + 1.0;
}
void pick(out float f) {
    f = vertexColor.y;
}
void flip(inout vec2 v) {
    v = v.yx;
}
void shift(inout Pair p) {
    p.a = p.a + 1.0;
}
void main() {
    float scaled = vertexColor.x;
    bump(scaled);
    float picked = 0.0;
    pick(picked);
    vec2 flipped = vertexColor;
    flip(flipped);
    Pair pair = Pair(vertexColor.x, vertexColor);
    shift(pair);
    float total = 0.0;
    for (int i = 0; i < 3; ++i) {
        bump(total);
    }
    tgfx_FragColor = vec4(scaled + picked + total, flipped, pair.a + pair.b.x);
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;
}

TEST(GlslFrontTest, RefusesAnArgumentThatCannotBeWritten) {
  static const char* kHead =
      "precision highp float;\nin vec2 vertexColor;\n"
      "out vec4 tgfx_FragColor;\n";
  struct Case {
    const char* source;
    const char* reason;
  };
  static const Case cases[] = {
      {"void pick(out float f) { f = 1.0; }\n"
       "void main() { float r = 0.0; pick(r + 1.0); tgfx_FragColor = vec4(r); }\n",
       "the argument for 'f' is not a variable that can be written"},
      {"void pick(out float f) { f = 1.0; }\n"
       "void main() { pick(vertexColor.x); tgfx_FragColor = vec4(1.0); }\n",
       "the argument is not a variable that can be written"},
      {"struct S { float a; };\n"
       "void pick(out S s) { s.a = 1.0; }\n"
       "void main() { S s = S(0.0); pick(s); tgfx_FragColor = vec4(s.a); }\n",
       "an out parameter of a struct type has no entry value"},
  };
  for (const auto& entry : cases) {
    const auto source = std::string(kHead) + entry.source;
    tgfx::ProgramIRBuilder builder;
    std::string error = {};
    EXPECT_FALSE(
        tgfx::glslfront::BuildGlslStage(source, tgfx::ShaderStage::Fragment, &builder, &error))
        << entry.source;
    EXPECT_NE(error.find(entry.reason), std::string::npos) << entry.source << " -> " << error;
  }
}

// A bool is a value: a literal, a comparison, a connective, a constructor and a condition, with
// all() and any() over the vectors.
TEST(GlslFrontTest, LowersBoolValuesAndConditions) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
struct Flag {
    bool on;
    float value;
};
void main() {
    vec2 point = vertexColor;
    bool raised = point.x > 0.5;
    bool both = raised && !(point.y < 0.25) || false;
    bvec2 mask = point > vec2(0.5);
    bool anyBit = any(mask);
    bool allBits = all(mask);
    bool negated = not(mask).x;
    float weight = float(both) + float(anyBit) + float(allBits) + float(negated);
    Flag flag = Flag(raised, weight);
    float value = flag.on ? flag.value : 0.0;
    bvec2 built = bvec2(point);
    if (built.x) {
        value = value + 1.0;
    }
    tgfx_FragColor = vec4(value, float((bvec2(mask) == mask).x), float(bool(point.x)), 1.0);
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;
}

// A bool declaration has no portable size across the backends, and a bool vector is not a
// condition by itself.
TEST(GlslFrontTest, RefusesABoolThatHasNoPortableForm) {
  static const char* kHead = "precision highp float;\nout vec4 tgfx_FragColor;\n";
  struct Case {
    const char* source;
    const char* reason;
  };
  static const Case cases[] = {
      {"flat in bool flag;\nvoid main() { tgfx_FragColor = vec4(flag ? 1.0 : 0.0); }\n",
       "has no portable size across the backends"},
      {"uniform bool flag;\nvoid main() { tgfx_FragColor = vec4(flag ? 1.0 : 0.0); }\n",
       "has no portable size across the backends"},
      {"void main() { bvec2 m = bvec2(true); if (m) { tgfx_FragColor = vec4(1.0); } }\n",
       "a bool vector is not a condition; use all() or any()"},
  };
  for (const auto& entry : cases) {
    const auto source = std::string(kHead) + entry.source;
    tgfx::ProgramIRBuilder builder;
    std::string error = {};
    EXPECT_FALSE(
        tgfx::glslfront::BuildGlslStage(source, tgfx::ShaderStage::Fragment, &builder, &error))
        << entry.source;
    EXPECT_NE(error.find(entry.reason), std::string::npos) << entry.source << " -> " << error;
  }
}

// A local array: one slot per element, read and written by a constant index, with an array
// constructor for its initial values. A runtime index is refused with the rule it breaks.
TEST(GlslFrontTest, LowersLocalArraysByConstantIndex) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
void main() {
    float values[3] = float[3](vertexColor.x, vertexColor.y, 1.0);
    values[1] = values[0] + 0.5;
    vec2 pair[2];
    pair[0] = vertexColor;
    pair[1] = vertexColor.yx;
    pair[0].x = 0.25;
    tgfx_FragColor = vec4(values[0], values[1], values[2], pair[0].x + pair[1].y);
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;
}

TEST(GlslFrontTest, RefusesALocalArrayIndexItCannotRead) {
  static const char* kHead =
      "precision highp float;\nin vec2 vertexColor;\nout vec4 tgfx_FragColor;\n"
      "struct S { float a; };\nvoid main() {\n";
  static const char* kTail = "    tgfx_FragColor = vec4(r);\n}\n";
  struct Case {
    const char* body;
    const char* reason;
  };
  static const Case cases[] = {
      {"    float a[2];\n    float r = a[2];\n",
       "a local array is indexed by a constant inside its length"},
      {"    float a[3] = float[2](1.0, 2.0);\n    float r = a[0];\n",
       "a local array is initialized by a constructor of its own length"},
      {"    S s[2];\n    float r = 1.0;\n", "a local array of a struct ('s') is not supported"},
  };
  for (const auto& entry : cases) {
    const auto source = std::string(kHead) + entry.body + kTail;
    tgfx::ProgramIRBuilder builder;
    std::string error = {};
    EXPECT_FALSE(
        tgfx::glslfront::BuildGlslStage(source, tgfx::ShaderStage::Fragment, &builder, &error))
        << entry.body;
    EXPECT_NE(error.find(entry.reason), std::string::npos) << entry.body << " -> " << error;
  }
}

// A switch: its groups run in source order, the label matching the selector starts the run,
// a group without a break falls through into the next one, the default runs only when no label
// matched, and a break inside a switch leaves the switch rather than the loop around it.
TEST(GlslFrontTest, LowersSwitchWithFallThroughAndBreak) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
void main() {
    float total = 0.0;
    int key = int(vertexColor.x * 4.0);
    for (int i = 0; i < 3; ++i) {
        switch (i + key) {
            case 0:
            case 1:
                total = total + 1.0;
                break;
            case 2:
                total = total + 2.0;
            case 3:
                total = total + 4.0;
                break;
            default:
                total = total + 0.5;
                break;
            case 5:
                total = total + 8.0;
                break;
        }
    }
    tgfx_FragColor = vec4(total);
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;
}

// A sampler array declares one sampler per element and reads one by a constant index.
TEST(GlslFrontTest, LowersASamplerArrayByConstantIndex) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
uniform sampler2D sTex[2];
void main() {
    tgfx_FragColor = texture(sTex[0], vertexColor) + texture(sTex[1], vertexColor);
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;
  ASSERT_EQ(builder.IR().interface.samplers.size(), 2u);
  EXPECT_EQ(builder.IR().interface.samplers[0].name, "sTex_0");
  EXPECT_EQ(builder.IR().interface.samplers[1].name, "sTex_1");

  const std::string dynamicSource = std::string(
      "precision highp float;\nin vec2 vertexColor;\n"
      "out vec4 tgfx_FragColor;\nuniform sampler2D sTex[2];\n"
      "void main() { int i = int(vertexColor.x);\n"
      "tgfx_FragColor = texture(sTex[i], vertexColor); }\n");
  tgfx::ProgramIRBuilder dynamic = {};
  std::string dynamicError = {};
  EXPECT_FALSE(tgfx::glslfront::BuildGlslStage(dynamicSource, tgfx::ShaderStage::Fragment, &dynamic,
                                               &dynamicError));
  EXPECT_NE(dynamicError.find("a sampler array is indexed by a constant inside its length"),
            std::string::npos)
      << dynamicError;
}

// The loops a counted header cannot carry run open-ended: while, a for with a runtime bound or a
// negative step or an equality test, and a do-while whose test comes after the body. continue and
// break and an early return inside them behave the way the source says.
TEST(GlslFrontTest, LowersGeneralLoops) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
void main() {
    float total = 0.0;
    int cursor = 0;
    int bound = int(vertexColor.x * 4.0);
    while (cursor < bound) {
        total = total + 1.0;
        ++cursor;
    }
    do {
        total = total + 0.5;
        --cursor;
    } while (cursor > 0);
    for (int down = 3; down > 0; --down) {
        total = total + 0.25;
    }
    for (int step = 0; step != 4; ++step) {
        if (step == 1) {
            continue;
        }
        if (step == 3) {
            break;
        }
        total = total + 0.125;
    }
    for (int i = 0; i < 5; ++i) {
        total = total + 0.0625;
        if (total > 100.0) {
            tgfx_FragColor = vec4(1.0);
            return;
        }
    }
    tgfx_FragColor = vec4(total);
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;
}

// Integer vectors: arithmetic, swizzle, comparison and the constructor that converts between
// families, with the scalar widening into a vector the way the float side does.
TEST(GlslFrontTest, LowersIntegerVectors) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
void main() {
    ivec2 cell = ivec2(vertexColor * 4.0);
    ivec3 triple = ivec3(cell.x, cell.y, 1);
    triple = triple * 2 + ivec3(1);
    triple = min(triple, ivec3(5));
    bvec2 low = cell < ivec2(2);
    vec2 back = vec2(cell + ivec2(1, 0));
    tgfx_FragColor = vec4(back, float(triple.yzx.x) + (low.x ? 1.0 : 0.0), 1.0);
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;
}

// The transcendental builtins the IR carries as math forms, each of them one node.
TEST(GlslFrontTest, LowersTheTranscendentalBuiltins) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
void main() {
    vec2 point = vertexColor + vec2(0.5);
    float value = exp(point.x) + exp2(point.y) + log(point.x) + log2(point.y) +
                  tan(point.x) + asin(vertexColor.x) + acos(vertexColor.y) +
                  atan(vertexColor.x) + inversesqrt(point.y);
    tgfx_FragColor = vec4(value, 0.0, 0.0, 1.0);
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;
}

// The screen-space derivatives and the transpose, which the front end builds from the columns.
TEST(GlslFrontTest, LowersTheDerivativesAndTheTranspose) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
void main() {
    float edge = dFdx(vertexColor.x) + dFdy(vertexColor.y) + fwidth(vertexColor.x);
    mat4 source = mat4(1.0);
    mat4 flipped = transpose(source);
    tgfx_FragColor = flipped[0] * edge;
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;
}

// A derivative only the fragment stage computes, and transpose only takes a square matrix.
TEST(GlslFrontTest, RefusesADerivativeOutsideAFragmentStageAndATransposeOfAVector) {
  static const char* kVertex = R"(
precision highp float;
in vec2 aPosition;
void main() {
    gl_Position = vec4(aPosition + vec2(dFdx(aPosition.x)), 0.0, 1.0);
}
)";
  tgfx::ProgramIRBuilder vertex = {};
  std::string vertexError = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kVertex, tgfx::ShaderStage::Vertex, &vertex, &vertexError))
      << vertexError;
  EXPECT_FALSE(tgfx::ValidateProgramIRStage(vertex.IR(), tgfx::ShaderStage::Vertex, &vertexError));
  EXPECT_NE(vertexError.find("belongs to the fragment stage"), std::string::npos) << vertexError;

  const std::string fragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
void main() {
    vec3 value = transpose(vec3(vertexColor, 1.0));
    tgfx_FragColor = vec4(value, 1.0);
}
)";
  tgfx::ProgramIRBuilder builder = {};
  std::string error = {};
  EXPECT_FALSE(
      tgfx::glslfront::BuildGlslStage(fragment, tgfx::ShaderStage::Fragment, &builder, &error));
  EXPECT_NE(error.find("transpose() takes a square matrix"), std::string::npos) << error;
}

// textureLod reads with an explicit level and texelFetch reads one texel by an int coordinate,
// in both stages; the level an int names converts, and a float coordinate is refused.
TEST(GlslFrontTest, LowersExplicitLevelReadsAndTexelFetch) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
uniform sampler2D sTexture;
void main() {
    vec4 base = texture(sTexture, vertexColor);
    vec4 lifted = textureLod(sTexture, vertexColor, 2.0);
    vec4 inside = textureLod(sTexture, vertexColor, 1);
    vec4 exact = texelFetch(sTexture, ivec2(vertexColor * 16.0), 0);
    tgfx_FragColor = base + lifted + inside + exact;
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;

  static const char* kVertex = R"(
precision highp float;
in vec2 aPosition;
uniform sampler2D sTexture;
void main() {
    gl_Position = vec4(aPosition, 0.0, 1.0) + textureLod(sTexture, aPosition, 0.0);
}
)";
  tgfx::ProgramIRBuilder vertex = {};
  std::string vertexError = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kVertex, tgfx::ShaderStage::Vertex, &vertex, &vertexError))
      << vertexError;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(vertex.IR(), tgfx::ShaderStage::Vertex, &vertexError))
      << vertexError;

  const std::string badFetch = std::string(
      "precision highp float;\nin vec2 vertexColor;\n"
      "out vec4 tgfx_FragColor;\nuniform sampler2D sTexture;\n"
      "void main() {\n"
      "tgfx_FragColor = texelFetch(sTexture, vertexColor, 0);\n}\n");
  tgfx::ProgramIRBuilder bad = {};
  std::string badError = {};
  EXPECT_FALSE(
      tgfx::glslfront::BuildGlslStage(badFetch, tgfx::ShaderStage::Fragment, &bad, &badError));
  EXPECT_NE(badError.find("a Float2 value cannot become Int2"), std::string::npos) << badError;
}

// A struct member of a uniform block is flattened into one leaf per field, laid out by the std140
// rules: the gaps the layout leaves (and the struct's tail padding) become plain float pads, so
// every shell's sequential layout lands on the offsets the IR holds.
TEST(GlslFrontTest, LowersAStructMemberOfAUniformBlock) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
struct Inner {
    float k;
};
struct Pair {
    float a;
    vec2 b;
    Inner inner;
};
layout(std140) uniform Args {
    Pair uPair;
    float uTail;
};
void main() {
    tgfx_FragColor = vec4(uPair.b + vec2(uTail), uPair.a, uPair.inner.k);
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;

  const auto& uniforms = builder.IR().interface.uniforms;
  struct Expected {
    const char* name;
    tgfx::SLType type;
    uint32_t offset;
  };
  static const Expected expected[] = {
      {"uPair_a", tgfx::SLType::Float, 0},    {"_tgfxPad0", tgfx::SLType::Float, 4},
      {"uPair_b", tgfx::SLType::Float2, 8},   {"uPair_inner_k", tgfx::SLType::Float, 16},
      {"_tgfxPad1", tgfx::SLType::Float, 20}, {"_tgfxPad2", tgfx::SLType::Float, 24},
      {"_tgfxPad3", tgfx::SLType::Float, 28}, {"uTail", tgfx::SLType::Float, 32},
  };
  ASSERT_EQ(uniforms.size(), sizeof(expected) / sizeof(expected[0]));
  for (size_t index = 0; index < uniforms.size(); ++index) {
    EXPECT_EQ(uniforms[index].name, expected[index].name);
    EXPECT_EQ(uniforms[index].type, expected[index].type) << expected[index].name;
    EXPECT_EQ(uniforms[index].offset, expected[index].offset) << expected[index].name;
  }

  // The GLSL and WGSL shells lay the block out member by member, pads included.
  std::string body = {};
  std::string functions = {};
  ASSERT_TRUE(ProgramAssembler().assembleStage(builder.IR(), GLSLPrinter::Dialect(false),
                                               tgfx::ShaderStage::Fragment, &body, &functions));
  EXPECT_NE(body.find("uPair_inner_k"), std::string::npos);
  ASSERT_TRUE(ProgramAssembler().assembleStage(builder.IR(), WGSLDialect(),
                                               tgfx::ShaderStage::Fragment, &body, &functions));
  EXPECT_NE(body.find("uPair_inner_k"), std::string::npos);
}

// A struct declared from another struct takes that struct's fields into storage of its own, at any
// depth and from a uniform member as well, so a later write never reaches back into the source.
TEST(GlslFrontTest, LowersAStructDeclaredFromAnotherStruct) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
struct Inner {
    float k;
};
struct Outer {
    float a;
    Inner inner;
};
layout(std140) uniform Args {
    Inner uInner;
};
void main() {
    Outer first = Outer(vertexColor.x, Inner(vertexColor.y));
    Outer second = first;
    Inner local = second.inner;
    local.k = 1.0;
    Inner fromUniform = uInner;
    tgfx_FragColor = vec4(first.a, second.inner.k, local.k, fromUniform.k);
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;
}

// A local array indexed by a runtime value: the read selects the element the index names and the
// write reaches the one element it names, in a loop and under a compound assignment.
TEST(GlslFrontTest, LowersADynamicArrayIndex) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
void main() {
    float table[3];
    for (int i = 0; i < 3; ++i) {
        table[i] = vertexColor.x + float(i);
    }
    vec2 pair[2];
    pair[0] = vertexColor;
    pair[1] = vertexColor.yx;
    int slot = int(vertexColor.y * 2.0);
    pair[slot] = pair[1 - slot];
    table[slot] += 1.0;
    tgfx_FragColor = vec4(table[slot], pair[0] + pair[1], 1.0);
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;

  const std::string floatIndex = std::string(
      "precision highp float;\nin vec2 vertexColor;\n"
      "out vec4 tgfx_FragColor;\nvoid main() {\n"
      "    float table[2];\n    table[0] = 1.0;\n"
      "    tgfx_FragColor = vec4(table[vertexColor.x]);\n}\n");
  tgfx::ProgramIRBuilder refused = {};
  std::string refusedError = {};
  EXPECT_FALSE(tgfx::glslfront::BuildGlslStage(floatIndex, tgfx::ShaderStage::Fragment, &refused,
                                               &refusedError));
  EXPECT_NE(refusedError.find("a local array is indexed by an int"), std::string::npos)
      << refusedError;
}

// The unsigned integers: literals with the suffix, the arithmetic, the bitwise operations, a
// logical right shift, unsigned comparisons, the vectors and the conversions.
TEST(GlslFrontTest, LowersUnsignedIntegersAndVectors) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
layout(std140) uniform Args {
    uint uCount;
};
void main() {
    uint k = 3u;
    k = k * 2u + 1u;
    k = (k % 5u) | (k & 7u) ^ (k << 1u);
    k = k >> 2u;
    uint big = 4294967295u;
    bool larger = big > k;
    uint most = max(k, 2u);
    uvec2 cell = uvec2(vertexColor * 8.0) + uvec2(1u);
    float fromUint = float(most);
    int fromUintSigned = int(most);
    uint fromFloat = uint(vertexColor.x * 4.0);
    tgfx_FragColor = vec4(fromUint, float(fromUintSigned) + (larger ? 1.0 : 0.0), vec2(cell) +
                                                                                 float(uCount) +
                                                                                 float(fromFloat));
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;
}

// textureGrad reads with an explicit gradient, in either stage, and its two gradients have to be
// float2 values.
TEST(GlslFrontTest, LowersAGradientTextureRead) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
uniform sampler2D sTexture;
void main() {
    vec2 dPdx = dFdx(vertexColor);
    vec2 dPdy = dFdy(vertexColor);
    vec4 base = texture(sTexture, vertexColor);
    vec4 explicitGrad = textureGrad(sTexture, vertexColor, dPdx, dPdy);
    vec4 partial = textureGrad(sTexture, vertexColor, vec2(0.0), vec2(1.0));
    tgfx_FragColor = base + explicitGrad + partial;
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;

  const std::string badGradient = std::string(
      "precision highp float;\nin vec2 vertexColor;\nout vec4 tgfx_FragColor;\n"
      "uniform sampler2D sTexture;\nvoid main() {\n"
      "    tgfx_FragColor = textureGrad(sTexture, vertexColor, bvec2(true), "
      "vertexColor);\n}\n");
  tgfx::ProgramIRBuilder bad = {};
  std::string badError = {};
  EXPECT_FALSE(
      tgfx::glslfront::BuildGlslStage(badGradient, tgfx::ShaderStage::Fragment, &bad, &badError));
  EXPECT_NE(badError.find("a Bool2 value cannot become Float2"), std::string::npos) << badError;
}

// A struct array in a uniform block flattens element by element: each element's fields become
// members named after the element, laid out on the struct stride, and the binding indexes them by
// a constant.
TEST(GlslFrontTest, LowersAStructArrayInAUniformBlock) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
struct Shape {
    float a;
    vec2 b;
};
layout(std140) uniform Args {
    Shape uShape[2];
    float uTail;
};
void main() {
    tgfx_FragColor = vec4(uShape[1].a, uShape[0].b + vec2(uTail), 1.0);
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;

  const auto& uniforms = builder.IR().interface.uniforms;
  struct Expected {
    const char* name;
    uint32_t offset;
  };
  static const Expected expected[] = {
      {"uShape_0_a", 0}, {"_tgfxPad0", 4},   {"uShape_0_b", 8}, {"uShape_1_a", 16},
      {"_tgfxPad1", 20}, {"uShape_1_b", 24}, {"uTail", 32},
  };
  // The two elements are sixteen bytes each: element 1's first field sits on offset sixteen.
  ASSERT_EQ(uniforms.size(), sizeof(expected) / sizeof(expected[0]));
  for (size_t index = 0; index < uniforms.size(); ++index) {
    EXPECT_EQ(uniforms[index].name, expected[index].name);
    EXPECT_EQ(uniforms[index].offset, expected[index].offset) << expected[index].name;
  }

  const std::string dynamicIndex = std::string(
      "precision highp float;\nin vec2 vertexColor;\n"
      "out vec4 tgfx_FragColor;\nstruct Shape { float a; };\n"
      "layout(std140) uniform Args { Shape uShape[2]; };\n"
      "void main() { int i = int(vertexColor.x);\n"
      "tgfx_FragColor = vec4(uShape[i].a); }\n");
  tgfx::ProgramIRBuilder refused = {};
  std::string refusedError = {};
  EXPECT_FALSE(tgfx::glslfront::BuildGlslStage(dynamicIndex, tgfx::ShaderStage::Fragment, &refused,
                                               &refusedError));
  EXPECT_NE(refusedError.find("an array of structs is indexed by a constant inside its length"),
            std::string::npos)
      << refusedError;
}

// textureSize queries a texture's size at a level and returns an int2; a float level is refused.
TEST(GlslFrontTest, LowersATextureSizeQuery) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
uniform sampler2D sTexture;
void main() {
    ivec2 size = textureSize(sTexture, 0);
    ivec2 lodSize = textureSize(sTexture, 2);
    vec2 texel = vertexColor * vec2(size);
    tgfx_FragColor = texture(sTexture, texel / vec2(lodSize));
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;

  const std::string badLevel = std::string(
      "precision highp float;\nin vec2 vertexColor;\nout vec4 tgfx_FragColor;\n"
      "uniform sampler2D sTexture;\nvoid main() {\n"
      "    ivec2 size = textureSize(sTexture, 1.0);\n"
      "    tgfx_FragColor = vec4(vec2(size), 0.0, 1.0);\n}\n");
  tgfx::ProgramIRBuilder bad = {};
  std::string badError = {};
  EXPECT_FALSE(
      tgfx::glslfront::BuildGlslStage(badLevel, tgfx::ShaderStage::Fragment, &bad, &badError));
  EXPECT_NE(badError.find("a Float value cannot become Int"), std::string::npos) << badError;
}

// A variable declared without a value and written afterwards, component by component or in the
// arms of a branch, reads as zero where it was never written; the language leaves it undefined,
// and zero is a defined value every backend agrees on.
TEST(GlslFrontTest, LowersVariablesWrittenAfterTheirDeclaration) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
float pick(float x) {
  if (x > 0.5) {
    return x * 2.0;
  }
  return 1.0 - x;
}
void main() {
  vec4 result;
  result.a = vertexColor.x;
  result.rgb = vec3(pick(vertexColor.y));
  float lo;
  float hi;
  bool swapAxes;
  if (vertexColor.x > vertexColor.y) {
    lo = vertexColor.y;
    hi = vertexColor.x;
    swapAxes = true;
  } else {
    lo = vertexColor.x;
    hi = vertexColor.y;
    swapAxes = false;
  }
  tgfx_FragColor = result + vec4(lo, hi, swapAxes ? 1.0 : 0.0, 0.0);
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;
}

// A vector indexed by a constant or by a runtime value, on either side of an assignment.
TEST(GlslFrontTest, LowersAVectorIndexedBySubscript) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
void main() {
  vec3 v = abs(vec3(vertexColor, 1.0));
  float first = v[0];
  v[2] = vertexColor.y;
  int k = int(vertexColor.x * 2.0);
  float picked = v[k];
  for (int i = 0; i < 3; i++) {
    v[i] = 0.5;
  }
  tgfx_FragColor = vec4(first + picked, v);
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), tgfx::ShaderStage::Fragment, &error))
      << error;
}

// The comparison builtins over vectors, mix() over a bool mask, and smoothstep() over a vector.
TEST(GlslFrontTest, LowersTheVectorComparisonBuiltinsAndAMaskedMix) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
void main() {
  bvec2 low = lessThan(vertexColor, vec2(0.5));
  bvec2 same = equal(vertexColor, vertexColor.yx);
  vec3 x = vec3(vertexColor, 0.25);
  vec3 smooth = smoothstep(0.0, 1.0, x);
  vec3 picked = mix(x, vec3(1.0), bvec3(x.y > 0.5));
  tgfx_FragColor = vec4(smooth + picked, (low.x || same.y) ? 1.0 : 0.0);
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), ShaderStage::Fragment, &error)) << error;
}

// A function that returns a struct: from a local, from a constructor, and from either arm of an
// early return; the caller declares a struct from the call and reads its fields.
TEST(GlslFrontTest, LowersAFunctionThatReturnsAStruct) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
struct Region {
  vec4 inside;
  vec2 offset;
};
Region make(vec2 p) {
  Region region;
  region.inside = vec4(p, 0.0, 1.0);
  region.offset = p.yx;
  return region;
}
Region either(vec2 p) {
  if (p.x > 0.5) {
    return Region(vec4(1.0), vec2(0.0));
  }
  return Region(vec4(p, 1.0, 1.0), p);
}
void main() {
  Region first = make(vertexColor);
  Region second = either(vertexColor);
  tgfx_FragColor = first.inside + second.inside + vec4(first.offset, second.offset);
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), ShaderStage::Fragment, &error)) << error;
}

// pow and smoothstep over vectors, the way a gamma curve or a soft ramp writes them.
TEST(GlslFrontTest, LowersPowAndSmoothStepOverVectors) {
  static const char* kFragment = R"(
precision highp float;
in vec2 vertexColor;
out vec4 tgfx_FragColor;
void main() {
    vec3 color = vec3(vertexColor, 0.5);
    vec3 linear = pow(max(color, vec3(0.0001)), vec3(2.2));
    vec3 back = pow(linear, 1.0 / 2.2);
    vec3 ramp = smoothstep(0.0, 1.0, color);
    vec3 edges = smoothstep(color, vec3(1.0), color);
    tgfx_FragColor = vec4(linear + back + ramp + edges, pow(10.0, 2.0 * vertexColor.x));
}
)";
  tgfx::ProgramIRBuilder builder;
  std::string error = {};
  ASSERT_TRUE(
      tgfx::glslfront::BuildGlslStage(kFragment, tgfx::ShaderStage::Fragment, &builder, &error))
      << error;
  ASSERT_TRUE(tgfx::ValidateProgramIRStage(builder.IR(), ShaderStage::Fragment, &error)) << error;
  size_t calls = 0;
  for (const auto& node : builder.IR().Stage(ShaderStage::Fragment).nodes) {
    calls += node.kind == IRNodeKind::Call ? 1 : 0;
  }
  // The two builtins are math nodes now, so the stage needs no operator from the library.
  EXPECT_EQ(calls, 0u);
}

}  // namespace tgfx
