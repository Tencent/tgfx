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
//  Unless required by applicable law or agreed to in writing, software distributed under
//  the license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
//  KIND, either express or implied. see the license for the specific language governing
//  permissions and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <libshaderc_util/compiler.h>
#include <algorithm>
#include <fstream>
#include <spirv-tools/libspirv.hpp>
#include <spirv_glsl.hpp>
#include "Program.h"
#include "compile/GlslCompiler.h"
#include "compile/HlslTranslator.h"
#include "compile/MslTranslator.h"
#include "compile/SamplerLayoutRewrite.h"
#include "compile/SpirvCrossError.h"
#include "compile/WgslTranslator.h"
#include "gpu/ShaderBindingContract.h"

namespace tgfx {
using Compiler = spirv_cross::CompilerGLSL;
using Type = spirv_cross::SPIRType;

bool IsIdentifier(const std::string& name) {
  static const std::string letters = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_";
  static const std::string words =
      " alignas alignof and and_eq asm auto bitand bitor bool break case catch char char16_t "
      "char32_t char8_t class compl concept const consteval constexpr constinit const_cast "
      "continue co_await co_return co_yield decltype default delete do double "
      "dynamic_cast else enum explicit export extern false float for friend goto if inline int "
      "long "
      "mutable namespace new noexcept not not_eq nullptr operator or or_eq private protected "
      "public "
      "register reinterpret_cast requires return short signed sizeof static static_assert "
      "static_cast "
      "struct "
      "switch template this thread_local throw true try typedef typeid typename union unsigned "
      "using virtual void volatile wchar_t while xor xor_eq ";
  return !name.empty() && name.find("__") == std::string::npos &&
         !(name.size() > 1 && name[0] == '_' && name[1] >= 'A' && name[1] <= 'Z') &&
         letters.find(name.front()) != std::string::npos &&
         name.find_first_not_of(letters + "0123456789") == std::string::npos &&
         words.find(" " + name + " ") == std::string::npos;
}

namespace {
bool Fail(std::string* error, const std::string& message) {
  *error = message;
  return false;
}

std::string Scalar(const Type& type) {
  switch (type.basetype) {
    case Type::Float:
      return "float";
    case Type::Int:
      return "std::int32_t";
    case Type::UInt:
      return "std::uint32_t";
    default:
      return {};
  }
}

// The generated header includes <cstddef> and <cstdint>, and "tgfx/gpu/GPU.h" pulls in <cmath>
// and <climits> behind them. Their object-like macros expand even in qualified names and offsetof
// expressions. The list is not exhaustive: a macro it misses still fails the consumer's compile.
bool ValidCppName(const std::string& name) {
  static const std::string macros =
      " NULL SIZE_MAX PTRDIFF_MIN PTRDIFF_MAX SIG_ATOMIC_MIN SIG_ATOMIC_MAX WCHAR_MIN WCHAR_MAX"
      " WINT_MIN WINT_MAX INT8_MIN INT8_MAX UINT8_MAX INT16_MIN INT16_MAX UINT16_MAX INT32_MIN"
      " INT32_MAX UINT32_MAX INT64_MIN INT64_MAX UINT64_MAX INT_FAST8_MIN INT_FAST8_MAX"
      " UINT_FAST8_MAX INT_FAST16_MIN INT_FAST16_MAX UINT_FAST16_MAX INT_FAST32_MIN"
      " INT_FAST32_MAX UINT_FAST32_MAX INT_FAST64_MIN INT_FAST64_MAX UINT_FAST64_MAX"
      " INT_LEAST8_MIN INT_LEAST8_MAX UINT_LEAST8_MAX INT_LEAST16_MIN INT_LEAST16_MAX"
      " UINT_LEAST16_MAX INT_LEAST32_MIN INT_LEAST32_MAX UINT_LEAST32_MAX INT_LEAST64_MIN"
      " INT_LEAST64_MAX UINT_LEAST64_MAX INTPTR_MIN INTPTR_MAX UINTPTR_MAX INTMAX_MIN INTMAX_MAX"
      " UINTMAX_MAX"
      " NAN INFINITY HUGE_VAL HUGE_VALF HUGE_VALL MAXFLOAT FP_INFINITE FP_NAN FP_NORMAL "
      "FP_SUBNORMAL"
      " FP_ZERO FP_ILOGB0 FP_ILOGBNAN FP_FAST_FMA FP_FAST_FMAF FP_FAST_FMAL"
      " MATH_ERRNO MATH_ERREXCEPT math_errhandling"
      " M_E M_LOG2E M_LOG10E M_LN2 M_LN10 M_PI M_PI_2 M_PI_4 M_1_PI M_2_PI M_2_SQRTPI"
      " M_SQRT2 M_SQRT1_2"
      " errno EDOM ERANGE EILSEQ EOF BUFSIZ FILENAME_MAX FOPEN_MAX TMP_MAX L_tmpnam"
      " SEEK_SET SEEK_CUR SEEK_END stdin stdout stderr EXIT_SUCCESS EXIT_FAILURE"
      " DOMAIN OVERFLOW TIME_UTC RAND_MAX HUGE small interface"
      " CHAR_BIT CHAR_MIN CHAR_MAX SCHAR_MIN SCHAR_MAX UCHAR_MAX MB_LEN_MAX SHRT_MIN SHRT_MAX"
      " USHRT_MAX INT_MIN INT_MAX UINT_MAX LONG_MIN LONG_MAX ULONG_MAX LLONG_MIN LLONG_MAX"
      " ULLONG_MAX FLT_RADIX FLT_ROUNDS FLT_EVAL_METHOD DECIMAL_DIG"
      " FLT_MIN FLT_MAX FLT_TRUE_MIN FLT_EPSILON FLT_DIG FLT_DECIMAL_DIG FLT_MANT_DIG"
      " FLT_MIN_EXP FLT_MAX_EXP FLT_MIN_10_EXP FLT_MAX_10_EXP FLT_HAS_SUBNORM"
      " DBL_MIN DBL_MAX DBL_TRUE_MIN DBL_EPSILON DBL_DIG DBL_DECIMAL_DIG DBL_MANT_DIG"
      " DBL_MIN_EXP DBL_MAX_EXP DBL_MIN_10_EXP DBL_MAX_10_EXP DBL_HAS_SUBNORM"
      " LDBL_MIN LDBL_MAX LDBL_TRUE_MIN LDBL_EPSILON LDBL_DIG LDBL_DECIMAL_DIG LDBL_MANT_DIG"
      " LDBL_MIN_EXP LDBL_MAX_EXP LDBL_MIN_10_EXP LDBL_MAX_10_EXP LDBL_HAS_SUBNORM ";
  return IsIdentifier(name) && macros.find(" " + name + " ") == std::string::npos;
}

bool ValidBindingName(const std::string& name) {
  return ValidCppName(name) && name != "Uniforms" && name != "Textures" && name != "Setup" &&
         name != "tgfx" && name != "std";
}

// Resolve nested structures first. A program has one public type per name, even when a block
// occupies different physical slots in the two stages.
bool ReflectBlock(const Compiler& compiler, const Type& type, const std::string& name,
                  bool checkPrecision, Program* program, std::string* error) {
  if (!ValidBindingName(name)) return Fail(error, "Invalid C++ type name: " + name);
  UniformLayout layout = {};
  layout.name = name;
  layout.size = (compiler.get_declared_struct_size(type) + 15) / 16 * 16;
  size_t cursor = 0;
  for (uint32_t i = 0; i < type.member_types.size(); ++i) {
    const auto& t = compiler.get_type(type.member_types[i]);
    UniformField field = {};
    field.name = compiler.get_member_name(type.self, i);
    auto path = name + "." + field.name;
    if (!ValidCppName(field.name) || field.name.find("tgfxPadding") == 0 || field.name == name) {
      return Fail(error, "Invalid C++ field name: " + path);
    }
    if (t.array.size() > 1 || (!t.array.empty() && (!t.array_size_literal[0] || !t.array[0])) ||
        compiler.has_member_decoration(type.self, i, spv::DecorationRowMajor)) {
      return Fail(error, path + ": expected a column-major value or one-dimensional fixed array");
    }
    field.offset = compiler.type_struct_member_offset(type, i);
    field.size = compiler.get_declared_struct_member_size(type, i);
    field.count = t.array.empty() ? 0 : t.array[0];
    field.rows = t.vecsize;
    field.columns = t.columns;
    field.nested = t.basetype == Type::Struct;
    if (field.nested) {
      const auto& nested = compiler.get_type(t.self);
      field.type = compiler.get_name(nested.self);
      if (!ReflectBlock(compiler, nested, field.type, checkPrecision, program, error)) return false;
      const size_t stride = (compiler.get_declared_struct_size(nested) + 15) / 16 * 16;
      if (field.offset % 16 ||
          (field.count && compiler.type_struct_member_array_stride(type, i) != stride)) {
        return Fail(error, path + ": invalid nested std140 layout");
      }
      field.size = stride * (field.count ? field.count : 1);
    } else {
      // GLES links shared blocks by declaration, including the precision SPIRV-Cross emits.
      field.relaxedPrecision = checkPrecision && compiler.has_member_decoration(
                                                     type.self, i, spv::DecorationRelaxedPrecision);
      field.type = Scalar(t);
      if (field.type.empty() || t.width != 32)
        return Fail(error, path + ": expected 32-bit float, int or uint components");
      if ((field.columns > 1 && compiler.type_struct_member_matrix_stride(type, i) != 16) ||
          (field.count && compiler.type_struct_member_array_stride(type, i) != 16 * field.columns))
        return Fail(error, path + ": expected std140 strides");
    }
    size_t alignment = 4;
    if (field.nested || field.count || field.columns > 1 || field.rows >= 3) {
      alignment = 16;
    } else if (field.rows == 2) {
      alignment = 8;
    }
    if (field.offset < cursor || field.offset % alignment != 0 ||
        field.offset + field.size > layout.size) {
      return Fail(error, path + ": invalid std140 layout");
    }
    cursor = field.offset + field.size;
    layout.fields.push_back(field);
  }
  for (const auto& other : program->layouts) {
    if (other.name == name) {
      if (layout.size == other.size && layout.fields == other.fields) return true;
      return Fail(error, "Conflicting uniform layouts for " + name);
    }
  }
  program->layouts.push_back(std::move(layout));
  return true;
}

struct Stage {
  std::vector<uint32_t>& words;
  Compiler compiler;
  spirv_cross::ShaderResources resources;

  explicit Stage(std::vector<uint32_t>& data)
      : words(data), compiler(data), resources(compiler.get_shader_resources()) {
  }

  // Patch the actual module too. Vulkan and all cross-compilers consume the same bindings.
  bool patch(uint32_t id, spv::Decoration attribute, uint32_t value, std::string* error) {
    uint32_t offset = 0;
    if (!compiler.get_binary_offset_for_decoration(id, attribute, offset) ||
        offset >= words.size()) {
      return Fail(error, "Missing SPIR-V decoration for " + compiler.get_name(id));
    }
    words[offset] = value;
    compiler.set_decoration(id, attribute, value);
    return true;
  }
};

template <typename List>
auto FindByName(List& list, const std::string& name) {
  auto it = list.begin();
  while (it != list.end() && it->name != name) ++it;
  return it;
}

struct BindingOrder {
  const Compiler& compiler;

  bool operator()(const spirv_cross::Resource& a, const spirv_cross::Resource& b) const {
    return compiler.get_decoration(a.id, spv::DecorationBinding) <
           compiler.get_decoration(b.id, spv::DecorationBinding);
  }
};

bool Link(Stage& vs, Stage& fs, std::string* error) {
  const auto& outputs = vs.resources.stage_outputs;
  const auto& inputs = fs.resources.stage_inputs;
  for (const auto& output : outputs) {
    if (FindByName(inputs, output.name) == inputs.end()) {
      return Fail(error, "Missing fragment input for " + output.name);
    }
  }
  for (const auto& input : inputs) {
    auto match = FindByName(outputs, input.name);
    if (match == outputs.end()) return Fail(error, "Missing vertex output for " + input.name);
    auto& a = vs.compiler.get_type(match->type_id);
    auto& b = fs.compiler.get_type(input.type_id);
    if (a.basetype == Type::Struct || a.basetype != b.basetype || a.width != b.width ||
        a.vecsize != b.vecsize || a.columns != b.columns ||
        !std::equal(a.array.begin(), a.array.end(), b.array.begin(), b.array.end())) {
      return Fail(error, "Incompatible varying type for " + input.name);
    }
    for (auto d : {spv::DecorationFlat, spv::DecorationNoPerspective, spv::DecorationCentroid,
                   spv::DecorationSample}) {
      if (vs.compiler.has_decoration(match->id, d) != fs.compiler.has_decoration(input.id, d))
        return Fail(error, "Incompatible interpolation for " + input.name);
    }
    if (vs.compiler.get_decoration(match->id, spv::DecorationComponent) !=
        fs.compiler.get_decoration(input.id, spv::DecorationComponent)) {
      return Fail(error, "Incompatible varying component for " + input.name);
    }
    auto location = vs.compiler.get_decoration(match->id, spv::DecorationLocation);
    if (!fs.patch(input.id, spv::DecorationLocation, location, error)) return false;
  }
  return true;
}

struct StageDiagnostic {
  std::string* detail;
  void operator()(spv_message_level_t, const char*, const spv_position_t&,
                  const char* message) const {
    if (!detail->empty()) *detail += '\n';
    *detail += message;
  }
};

bool ValidateStage(const std::vector<uint32_t>& words, const char* stage, std::string* error) {
  std::string detail;
  spvtools::SpirvTools tools(SPV_ENV_VULKAN_1_0);
  tools.SetMessageConsumer(StageDiagnostic{&detail});
  if (tools.Validate(words)) return true;
  return Fail(error, std::string(stage) + " SPIR-V validation failed: " + detail);
}

bool ValidateGLOutput(const Stage& fs, std::string* error) {
  // TGFX's OpenGL render pass has just one color attachment. Built-ins such as
  // gl_FragDepth are separate from stage_outputs.
  const auto& outputs = fs.resources.stage_outputs;
  for (const auto& output : outputs) {
    const auto& type = fs.compiler.get_type(output.type_id);
    bool arrayOutput = false;
    for (auto count : type.array) arrayOutput |= count > 1;
    if (outputs.size() > 1 || fs.compiler.get_decoration(output.id, spv::DecorationLocation) != 0 ||
        type.columns > 1 || arrayOutput) {
      return Fail(error, "OpenGL supports only one fragment color output at location 0");
    }
  }
  return true;
}

bool Bind(Stage& stage, size_t index, bool checkPrecision, Program* program, std::string* error) {
  const auto& r = stage.resources;
  auto& compiler = stage.compiler;
  if (!r.storage_buffers.empty() || !r.storage_images.empty() || !r.separate_images.empty() ||
      !r.separate_samplers.empty() || !r.push_constant_buffers.empty() ||
      !r.subpass_inputs.empty() || !r.atomic_counters.empty() ||
      !compiler.get_specialization_constants().empty()) {
    return Fail(error, "Only uniform blocks and combined sampler2D resources are supported");
  }
  int blockSlot = 0;
  for (bool texture : {false, true}) {
    auto& list = texture ? program->textures : program->blocks;
    // shaderc assigns implicit bindings in declaration order. SPIR-V IDs instead follow
    // first use, so changing an expression must not reorder the public C++ constants.
    auto resources = texture ? r.sampled_images : r.uniform_buffers;
    std::stable_sort(resources.begin(), resources.end(), BindingOrder{compiler});
    for (const auto& resource : resources) {
      const auto& type = compiler.get_type(resource.base_type_id);
      auto name = texture ? resource.name : compiler.get_name(resource.base_type_id);
      if (!ValidBindingName(name)) return Fail(error, "Invalid C++ binding name: " + name);
      if (!compiler.get_type(resource.type_id).array.empty())
        return Fail(error, "Resource arrays are unsupported: " + name);
      if (texture) {
        if (type.image.dim != spv::Dim2D || type.image.arrayed || type.image.ms ||
            type.image.depth || compiler.get_type(type.image.type).basetype != Type::Float)
          return Fail(error, "Expected sampler2D for " + name);
      } else if (!ReflectBlock(compiler, type, name, checkPrecision, program, error))
        return false;
      const bool relaxed = texture && checkPrecision &&
                           compiler.has_decoration(resource.id, spv::DecorationRelaxedPrecision);
      auto it = FindByName(list, name);
      if (it == list.end()) {
        list.push_back({name, {-1, -1}, relaxed});
        it = list.end() - 1;
      } else if (it->slots[index] >= 0) {
        return Fail(error, "Conflicting binding layouts for " + name);
      } else if (texture && checkPrecision && it->relaxedSamplerPrecision != relaxed) {
        return Fail(error, "Conflicting GLES sampler precision for " + name);
      }
      int slot = texture ? static_cast<int>(it - list.begin()) : blockSlot++;
      it->slots[index] = slot;
      auto set = texture ? TEXTURE_DESCRIPTOR_SET
                         : (index == 0 ? VERTEX_UBO_DESCRIPTOR_SET : FRAGMENT_UBO_DESCRIPTOR_SET);
      if (!stage.patch(resource.id, spv::DecorationDescriptorSet, static_cast<uint32_t>(set),
                       error) ||
          !stage.patch(resource.id, spv::DecorationBinding, static_cast<uint32_t>(slot), error))
        return false;
    }
  }
  return true;
}

// SwiftShader GLES resolves shared fragment blocks by declaration order. SPIR-V IDs
// follow first use, so emit both stages in the linked program's binding order.
class OrderedGLSLCompiler final : public Compiler {
 public:
  using spirv_cross::CompilerGLSL::CompilerGLSL;

  void orderBlocks(const std::vector<Binding>& blocks,
                   const spirv_cross::SmallVector<spirv_cross::Resource>& resources) {
    std::vector<spirv_cross::ID> ordered;
    for (const auto& block : blocks) {
      for (const auto& resource : resources) {
        if (resource.name == block.name) {
          ordered.push_back(resource.id);
        }
      }
    }
    auto next = ordered.begin();
    for (auto& id : ir.ids_for_type[spirv_cross::TypeVariable]) {
      if (std::find(ordered.begin(), ordered.end(), id) != ordered.end()) {
        id = *next++;
      }
    }
  }
};

// MSL names the entry point main0 and its stage interface structs main0_in and main0_out. A user
// function or type carrying one of those names makes the generated Metal source fail to compile,
// and without --metallib that only surfaces when the driver compiles the payload at runtime.
class ReservedMSLNameScanner final : public Compiler {
 public:
  using spirv_cross::CompilerGLSL::CompilerGLSL;

  std::string findReservedName() const {
    static const char* reserved[] = {"main0", "main0_in", "main0_out"};
    for (auto type : {spirv_cross::TypeFunction, spirv_cross::TypeType}) {
      for (const auto& id : ir.ids_for_type[type]) {
        // glslang writes a function's OpName with its parameter list attached, so compare the
        // name in front of the parenthesis.
        const auto& name = get_name(id);
        const auto base = name.substr(0, name.find('('));
        for (const auto* candidate : reserved) {
          if (base == candidate) {
            return base;
          }
        }
      }
    }
    return {};
  }
};

std::string GLSL(const std::vector<uint32_t>& words, uint32_t version, std::string* error,
                 const std::vector<Binding>& blocks = {}, bool flipVertexY = false,
                 const std::set<std::string>& interfaceNames = {}) {
  OrderedGLSLCompiler compiler(words);
  const auto resources = compiler.get_shader_resources();
  if (version != 450) {
    compiler.orderBlocks(blocks, resources.uniform_buffers);
    // SPIRV-Cross otherwise derives anonymous instance names from module-local IDs.
    // The two stages of a linked GL program must agree on shared block declarations.
    for (const auto& block : resources.uniform_buffers) {
      const auto& type = compiler.get_name(block.base_type_id);
      std::string prefix = "tgfxBlock";
      while (interfaceNames.count(prefix + "_" + type)) prefix += "0";
      compiler.set_name(block.id, prefix + "_" + type);
    }
  }
  auto options = compiler.get_common_options();
  options.version = version;
  options.es = version == 300;
  options.vulkan_semantics = version == 450;
  // Application shaders use Vulkan's [0, w] clip depth. GL expects [-w, w].
  options.vertex.fixup_clipspace = !options.vulkan_semantics;
  options.vertex.flip_vert_y = flipVertexY;
  options.enable_420pack_extension = false;
  options.fragment.default_float_precision = Compiler::Options::Highp;
  compiler.set_common_options(options);
  auto text = compiler.compile();
  if (version != 450) {
    // GL resolves resources by name. Reject a rewritten identifier instead of silently
    // binding the wrong resource at draw time.
    for (const auto& input : resources.stage_inputs) {
      if (compiler.get_name(input.id) != input.name) {
        *error = "OpenGL renamed stage input " + input.name + ". Choose a different name.";
        return {};
      }
    }
    if (compiler.get_execution_model() == spv::ExecutionModelVertex) {
      for (const auto& output : resources.stage_outputs) {
        if (compiler.get_name(output.id) != output.name) {
          *error = "OpenGL renamed varying " + output.name + ". Choose a different name.";
          return {};
        }
      }
    }
    for (const auto& block : resources.uniform_buffers) {
      if (compiler.get_remapped_declared_block_name(block.id) != block.name) {
        *error = "OpenGL renamed uniform block " + block.name + ". Choose a different name.";
        return {};
      }
    }
    for (const auto& resource : resources.sampled_images) {
      if (compiler.get_name(resource.id) != resource.name) {
        *error = "OpenGL renamed sampler " + resource.name + ". Choose a different name.";
        return {};
      }
    }
  }
  return text;
}

bool Translate(const ProgramOptions& options, size_t i, const std::set<std::string>& interfaceNames,
               Program* program, std::string* error) {
  auto stage = i == 0 ? ShaderStageType::Vertex : ShaderStageType::Fragment;
  auto& words = program->spirv[i];
  const auto& targets = options.targets;
  if (targets.count("glsl"))
    program->glsl[i] = GLSL(words, 150, error, program->blocks, false, interfaceNames);
  if (!error->empty()) return false;
  if (targets.count("gles"))
    program->gles[i] = GLSL(words, 300, error, program->blocks, false, interfaceNames);
  if (!error->empty()) return false;
  if (targets.count("d3d12")) {
    program->hlsl[i] = TranslateToHLSL(words, stage, error);
    if (program->hlsl[i].empty()) return false;
  }
  if (targets.count("metal")) {
    ReservedMSLNameScanner scanner(words);
    if (auto reserved = scanner.findReservedName(); !reserved.empty()) {
      return Fail(error, "Metal reserves " + reserved +
                             " for the entry point and its stage interface. Choose a different "
                             "name.");
    }
    if (i == 0) {
      program->metal[i] = TranslateToMSL(words, stage, error);
    } else {
      // Metal implements MultisampleDescriptor::mask via a function constant.
      // Wrap main so early returns still write the mask.
      auto source = GLSL(words, 450, error);
      const std::string signature = "void main()";
      auto entry = source.find(signature);
      if (entry == std::string::npos || source.find("gl_SampleMask[") != std::string::npos)
        return Fail(error, "Metal reserves the sample mask output for the pipeline");
      std::string userMain = "tgfxUserMain";
      std::string mask = "tgfxSampleMask";
      while (source.find(userMain) != std::string::npos) userMain += "0";
      while (source.find(mask) != std::string::npos) mask += "0";
      source.replace(entry, signature.size(), "void " + userMain + "()");
      source += "\nlayout(constant_id = " + std::to_string(SampleMaskFunctionConstantIndex) +
                ") const uint " + mask + " = 0xffffffffu;\nvoid main() { " + userMain +
                "(); gl_SampleMask[0] = int(" + mask + "); }\n";
      auto metal = CompileProgramStage(source, stage, options.paths[i] + " (Metal)", error);
      if (metal.empty()) return false;
      program->metal[i] = TranslateToMSL(metal, stage, error);
    }
    if (program->metal[i].empty()) return false;
  }
#ifdef TGFX_SHADER_TOOL_HAS_TINT
  if (targets.count("webgpu")) {
    if (i == 0 || !program->textures.empty()) {
      // Tint preserves Vulkan positions. Flip Y on every vertex exit before translation,
      // leaving the original SPIR-V untouched for Vulkan.
      auto source = GLSL(words, 450, error, {}, i == 0);
      if (i == 1) {
        // Preserve physical texture bindings even if the Vulkan emitter reorders declarations.
        source = RewriteSamplerLayoutForWGSL(source, true);
      }
      auto webgpu = CompileProgramStage(source, stage, options.paths[i] + " (WebGPU)", error);
      if (webgpu.empty()) return false;
      program->wgsl[i] = TranslateToWGSL(webgpu, error);
    } else {
      program->wgsl[i] = TranslateToWGSL(words, error);
    }
    if (program->wgsl[i].empty()) return false;
  }
#else
  if (targets.count("webgpu")) return Fail(error, "WebGPU requires a compiler built with Tint");
#endif
  if (!targets.count("vulkan")) words.clear();
  return true;
}

// shaderc's SPIR-V preprocessing rules reject GLSL ES 300. Run its glslang preprocessor
// without a SPIR-V target first, before adapting the resulting tokens to Vulkan GLSL.
bool PreprocessVersionedSource(const ProgramOptions& options, size_t i, size_t start,
                               std::string* source, std::string* error) {
  // ES requires #version on the first line. Move leading comment lines below it as blank
  // lines so __LINE__ and diagnostics still refer to the original source.
  auto lines = static_cast<size_t>(std::count(source->data(), source->data() + start, '\n'));
  source->erase(0, start);
  auto end = source->find('\n');
  if (end != std::string::npos) source->insert(end, lines, '\n');

  shaderc_util::GlslangInitializer initializer;
  glslang::TShader shader(i == 0 ? EShLangVertex : EShLangFragment);
  const char* input = source->c_str();
  shader.setStrings(&input, 1);
  shader.setPreamble(options.defines.c_str());
  glslang::TShader::ForbidIncluder includer;
  std::string result;
  if (!shader.preprocess(&shaderc_util::kDefaultTBuiltInResource, 450, ENoProfile, false, false,
                         EShMsgOnlyPreprocessor, &result, includer)) {
    return Fail(error, options.paths[i] + ": " + shader.getInfoLog());
  }
  // Keep the newline so the first line of the body keeps its original number.
  if (result.compare(0, 8, "#version") != 0) {
    return Fail(error, options.paths[i] + ": missing preprocessed #version");
  }
  result.erase(0, result.find('\n'));
  *source = std::move(result);
  return true;
}

bool ReadStage(const ProgramOptions& options, size_t i, Program* program, std::string* error) {
  std::ifstream input(options.paths[i]);
  if (!input) return Fail(error, "Cannot read " + options.paths[i]);
  std::string source((std::istreambuf_iterator<char>(input)), {});
  // GLSL allows comments and whitespace before the version. Preserve line numbers for shaderc.
  size_t start = 0;
  while ((start = source.find_first_not_of(" \t\r\n", start)) != std::string::npos) {
    if (source.compare(start, 2, "//") == 0) {
      start = source.find('\n', start);
      if (start == std::string::npos) break;
    } else if (source.compare(start, 2, "/*") == 0) {
      auto end = source.find("*/", start + 2);
      if (end == std::string::npos) break;
      start = end + 2;
    } else
      break;
  }
  bool versioned = false;
  if (start != std::string::npos && source[start] == '#') {
    auto keyword = source.find_first_not_of(" \t", start + 1);
    versioned = keyword != std::string::npos && source.compare(keyword, 7, "version") == 0;
  }
  if (versioned && !PreprocessVersionedSource(options, i, start, &source, error)) return false;
  auto stage = i == 0 ? ShaderStageType::Vertex : ShaderStageType::Fragment;
  std::string prefix = "#version 450\n";
  if (i == 0) {
    prefix += "#define gl_VertexID gl_VertexIndex\n#define gl_InstanceID gl_InstanceIndex\n";
  }
  if (!versioned) prefix += options.defines;
  program->spirv[i] =
      CompileProgramStage(prefix + "#line 1\n" + source, stage, options.paths[i], error);
  return !program->spirv[i].empty();
}

// Compute the end of the highest occupied range. For shapes without a fixed 32-bit
// location footprint, defer to the target compiler rather than guessing a limit.
template <typename Resources>
uint32_t RequiredLocations(const Stage& stage, const Resources& resources) {
  uint32_t end = 0;
  for (const auto& resource : resources) {
    const auto& type = stage.compiler.get_type(resource.type_id);
    if (type.basetype == Type::Struct || type.width != 32 ||
        !stage.compiler.has_decoration(resource.id, spv::DecorationLocation))
      continue;
    uint32_t span = type.columns;
    for (size_t i = 0; i < type.array.size(); ++i) {
      if (!type.array_size_literal[i] || !type.array[i]) {
        span = 0;
        break;
      }
      if (span > UINT32_MAX / type.array[i]) return UINT32_MAX;
      span *= type.array[i];
    }
    if (!span) continue;
    const auto first = stage.compiler.get_decoration(resource.id, spv::DecorationLocation);
    if (span > UINT32_MAX - first) return UINT32_MAX;
    end = std::max(end, first + span);
  }
  return end;
}

bool ValidateTargetCapabilities(const ProgramOptions& options, Stage& vs, Stage& fs,
                                std::string* error) {
  if (!vs.resources.sampled_images.empty() &&
      (options.targets.count("webgpu") || options.targets.count("metal") ||
       options.targets.count("vulkan")))
    return Fail(error, "Vertex texture sampling requires --targets glsl,gles,d3d12 or a subset");
  // WGSL drops this execution mode and GLSL ES 300 cannot express it. Losing the mode
  // changes depth and stencil writes for fragments that discard.
  if (fs.compiler.get_execution_mode_bitset().get(spv::ExecutionModeEarlyFragmentTests)) {
    for (auto target : {"gles", "webgpu"}) {
      if (options.targets.count(target)) {
        return Fail(error, std::string(target) +
                               " does not support fragment execution mode EarlyFragmentTests");
      }
    }
  }
  if (options.targets.count("glsl") || options.targets.count("gles")) {
    // gl_PerVertex includes ClipDistance even when unused. Only active planes need matching
    // GL_CLIP_DISTANCEi state, which the generated pipeline cannot currently set.
    vs.compiler.update_active_builtins();
    fs.compiler.update_active_builtins();
    const auto target = options.targets.count("glsl") ? "glsl" : "gles";
    if (vs.compiler.has_active_builtin(spv::BuiltInClipDistance, spv::StorageClassOutput)) {
      return Fail(error, std::string(target) + " does not support vertex output gl_ClipDistance");
    }
    if (fs.compiler.has_active_builtin(spv::BuiltInClipDistance, spv::StorageClassInput)) {
      return Fail(error, std::string(target) + " does not support fragment input gl_ClipDistance");
    }
  }
  return true;
}

bool LinkAndTranslate(const ProgramOptions& options, Program* program, std::string* error) {
  Stage vs(program->spirv[0]), fs(program->spirv[1]);
  if (!ValidateTargetCapabilities(options, vs, fs, error)) return false;
  if (options.targets.count("webgpu")) {
    program->vertexLocations = RequiredLocations(vs, vs.resources.stage_inputs);
    program->varyingLocations = RequiredLocations(vs, vs.resources.stage_outputs);
  }
  // Desktop GLSL loses component qualifiers and HLSL uses one TEXCOORD semantic per
  // location. Even a single input starting at a nonzero component would read the wrong lanes.
  const bool desktopGL = options.targets.count("glsl") != 0;
  if (desktopGL || options.targets.count("d3d12")) {
    for (const auto& input : vs.resources.stage_inputs) {
      if (vs.compiler.has_decoration(input.id, spv::DecorationComponent)) {
        return Fail(error, "Unsupported component layout for vertex input " + input.name);
      }
      if (!desktopGL) continue;
      // GLSL 150 needs one pre-link name at the base location of each input, including matrices.
      if (!vs.compiler.has_decoration(input.id, spv::DecorationLocation) ||
          vs.compiler.get_type(input.type_id).basetype == Type::Struct) {
        return Fail(error, "Missing base location for vertex input " + input.name);
      }
      const auto location = vs.compiler.get_decoration(input.id, spv::DecorationLocation);
      if (!program->glAttributeNames.emplace(location, input.name).second) {
        return Fail(error, "Duplicate vertex location for " + input.name);
      }
    }
  }
  std::set<std::string> interfaceNames;
  if (options.targets.count("glsl") || options.targets.count("gles")) {
    if (!ValidateGLOutput(fs, error)) return false;
    // Pick block instance names against both stages so a local collision cannot rename a varying.
    for (const auto* stage : {&vs, &fs}) {
      for (const auto* list :
           {&stage->resources.stage_inputs, &stage->resources.stage_outputs,
            &stage->resources.sampled_images, &stage->resources.uniform_buffers}) {
        for (const auto& resource : *list) interfaceNames.insert(resource.name);
      }
    }
  }
  const bool checkPrecision = options.targets.count("gles") != 0;
  if (!Link(vs, fs, error) || !Bind(vs, 0, checkPrecision, program, error) ||
      !Bind(fs, 1, checkPrecision, program, error)) {
    return false;
  }
  if (options.targets.count("metal") && program->textures.size() > SamplerContract::MetalSlots) {
    return Fail(error, "Metal sampler slot limit exceeded by " +
                           program->textures[SamplerContract::MetalSlots].name);
  }
  if (options.targets.count("d3d12") && program->textures.size() > SamplerContract::D3D12Slots) {
    return Fail(error, "D3D12 sampler slot limit exceeded by " +
                           program->textures[SamplerContract::D3D12Slots].name);
  }
  return ValidateStage(program->spirv[0], "vertex", error) &&
         ValidateStage(program->spirv[1], "fragment", error) &&
         Translate(options, 0, interfaceNames, program, error) &&
         Translate(options, 1, interfaceNames, program, error);
}
}  // namespace

bool CompileProgram(const ProgramOptions& options, Program* program, std::string* error) {
  if (!ReadStage(options, 0, program, error) || !ReadStage(options, 1, program, error))
    return false;
  return RunSpirvCross("SPIRV-Cross: ", error, LinkAndTranslate, options, program, error);
}
}  // namespace tgfx
