// Checks spirv_evaluator.h, which other tests of the generated shaders rely on,
// against results known without it:
// - what SPIR-V and GLSL.std.450 define for the instructions, and the errors
// for
//   what can't be run, in modules assembled here;
// - vertex and pixel shaders translated by the production
// SpirvShaderTranslator,
//   including the ones of v060_shader_dataflow_test.cc.
//
// Links the object of xenos_shader_host.cc.

#include "v060_test_cvars.h"

#include "spirv_evaluator.h"
#include "xenos_dataflow_cases.h"
#include "xenos_shader_host.h"
#include "xenos_ucode_assembler.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace {

using spirv_eval::Evaluator;
using spirv_eval::ImageAccess;
using Words = std::vector<uint32_t>;

int g_checks = 0;
int g_failures = 0;

void Check(int line, bool condition, const std::string& message) {
  ++g_checks;
  if (!condition) {
    ++g_failures;
    std::printf("v060_spirv_eval_test.cc:%d: %s\n", line, message.c_str());
  }
}

std::string ToString(const Words& words) {
  std::string string = "{";
  for (uint32_t word : words) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), " %08X (%.9g)", word,
                  double(std::bit_cast<float>(word)));
    string += buffer;
  }
  return string + " }";
}

void CheckWords(int line, const Words& actual, const Words& expected,
                const std::string& what) {
  Check(line, actual == expected,
        what + ": " + ToString(actual) + ", expected " + ToString(expected));
}

#define CHECK(condition) Check(__LINE__, condition, #condition)
#define CHECK_WORDS(actual, ...) \
  CheckWords(__LINE__, actual, Words(__VA_ARGS__), #actual)

Words FloatWords(std::initializer_list<float> values) {
  Words words;
  for (float value : values) {
    words.push_back(std::bit_cast<uint32_t>(value));
  }
  return words;
}

constexpr float kInfinity = std::numeric_limits<float>::infinity();
constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
constexpr float kDenormal = 0x1p-149f;

// Modules with a few instructions.

enum class ScalarType { kBool, kUint, kInt, kFloat };

// A constant operand, a literal, or the expected result.
struct Value {
  ScalarType scalar;
  Words words;
  bool is_literal = false;
};
template <typename... T>
Value B(T... values) {
  return {ScalarType::kBool, {uint32_t(values)...}};
}
template <typename... T>
Value U(T... values) {
  return {ScalarType::kUint, {uint32_t(values)...}};
}
template <typename... T>
Value I(T... values) {
  return {ScalarType::kInt, {uint32_t(int32_t(values))...}};
}
template <typename... T>
Value F(T... values) {
  return {ScalarType::kFloat, {std::bit_cast<uint32_t>(float(values))...}};
}
template <typename... T>
Value FBits(T... values) {
  return {ScalarType::kFloat, {uint32_t(values)...}};
}
Value Literal(uint32_t value) { return {ScalarType::kUint, {value}, true}; }

class ModuleWriter {
 public:
  explicit ModuleWriter(
      spv::ExecutionModel execution_model = spv::ExecutionModel::Vertex)
      : execution_model_(execution_model) {
    void_ = NewId();
    Declare(spv::Op::OpTypeVoid, {void_});
    glsl_ = NewId();
    main_ = NewId();
  }

  uint32_t NewId() { return bound_++; }

  void Name(uint32_t id, std::string_view name) {
    Words operands = {id};
    AppendString(operands, name);
    Append(names_, spv::Op::OpName, operands);
  }
  void Decorate(uint32_t id, spv::Decoration decoration, uint32_t value) {
    Append(decorations_, spv::Op::OpDecorate,
           {id, uint32_t(decoration), value});
  }
  void DecorateMember(uint32_t id, uint32_t member, spv::Decoration decoration,
                      const Words& values) {
    Words operands = {id, member, uint32_t(decoration)};
    operands.insert(operands.end(), values.begin(), values.end());
    Append(decorations_, spv::Op::OpMemberDecorate, operands);
  }
  void ExecutionMode(spv::ExecutionMode mode, const Words& values) {
    Words operands = {main_, uint32_t(mode)};
    operands.insert(operands.end(), values.begin(), values.end());
    Append(execution_modes_, spv::Op::OpExecutionMode, operands);
  }

  void Declare(spv::Op op, const Words& operands) {
    Append(declarations_, op, operands);
  }
  // With the result as the first operand.
  uint32_t DeclareType(spv::Op op, const Words& operands) {
    const uint32_t id = NewId();
    Words all = {id};
    all.insert(all.end(), operands.begin(), operands.end());
    Declare(op, all);
    return id;
  }
  uint32_t TypeOf(ScalarType scalar, uint32_t count = 1) {
    uint32_t& id = types_[{scalar, count}];
    if (!id) {
      if (count != 1) {
        const uint32_t component = TypeOf(scalar);
        types_[{scalar, count}] =
            DeclareType(spv::Op::OpTypeVector, {component, count});
      } else if (scalar == ScalarType::kBool) {
        id = DeclareType(spv::Op::OpTypeBool, {});
      } else if (scalar == ScalarType::kFloat) {
        id = DeclareType(spv::Op::OpTypeFloat, {32});
      } else {
        id = DeclareType(spv::Op::OpTypeInt, {32, scalar == ScalarType::kInt});
      }
    }
    return types_[{scalar, count}];
  }
  uint32_t PointerTo(uint32_t type, spv::StorageClass storage_class) {
    return DeclareType(spv::Op::OpTypePointer, {uint32_t(storage_class), type});
  }
  uint32_t Constant(const Value& value) {
    const uint32_t scalar_type = TypeOf(value.scalar);
    Words components;
    for (uint32_t word : value.words) {
      components.push_back(NewId());
      if (value.scalar == ScalarType::kBool) {
        Declare(word ? spv::Op::OpConstantTrue : spv::Op::OpConstantFalse,
                {scalar_type, components.back()});
      } else {
        Declare(spv::Op::OpConstant, {scalar_type, components.back(), word});
      }
    }
    if (components.size() == 1) {
      return components[0];
    }
    const uint32_t id = NewId();
    Words operands = {TypeOf(value.scalar, uint32_t(value.words.size())), id};
    operands.insert(operands.end(), components.begin(), components.end());
    Declare(spv::Op::OpConstantComposite, operands);
    return id;
  }
  uint32_t GlobalVariable(uint32_t type, spv::StorageClass storage_class) {
    const uint32_t pointer_type = PointerTo(type, storage_class);
    const uint32_t id = NewId();
    Declare(spv::Op::OpVariable, {pointer_type, id, uint32_t(storage_class)});
    return id;
  }
  // Read with VariableWords.
  uint32_t ResultVariable(uint32_t type, std::string_view name = "result") {
    const uint32_t id = GlobalVariable(type, spv::StorageClass::Private);
    Name(id, name);
    return id;
  }

  // In the function being written, initially the entry point.
  void Code(spv::Op op, const Words& operands) { Append(code_, op, operands); }
  uint32_t Calculate(spv::Op op, uint32_t type, const Words& operands) {
    const uint32_t id = NewId();
    Words all = {type, id};
    all.insert(all.end(), operands.begin(), operands.end());
    Code(op, all);
    return id;
  }
  void Label(uint32_t id) { Code(spv::Op::OpLabel, {id}); }

  uint32_t main() const { return main_; }
  uint32_t void_type() const { return void_; }
  uint32_t glsl() const { return glsl_; }

  // `functions` are after the entry point.
  Words Finish(const Words& functions = {}) {
    const uint32_t function_type =
        DeclareType(spv::Op::OpTypeFunction, {void_});
    Words module = {spv::MagicNumber, 0x00010500, 0, 0, 0};
    Append(module, spv::Op::OpCapability, {uint32_t(spv::Capability::Shader)});
    Words import = {glsl_};
    AppendString(import, "GLSL.std.450");
    Append(module, spv::Op::OpExtInstImport, import);
    Append(module, spv::Op::OpMemoryModel,
           {uint32_t(spv::AddressingModel::Logical),
            uint32_t(spv::MemoryModel::GLSL450)});
    Words entry_point = {uint32_t(execution_model_), main_};
    AppendString(entry_point, "main");
    Append(module, spv::Op::OpEntryPoint, entry_point);
    for (const Words* section :
         {&execution_modes_, &names_, &decorations_, &declarations_}) {
      module.insert(module.end(), section->begin(), section->end());
    }
    Append(module, spv::Op::OpFunction, {void_, main_, 0, function_type});
    Append(module, spv::Op::OpLabel, {NewId()});
    module.insert(module.end(), code_.begin(), code_.end());
    Append(module, spv::Op::OpReturn, {});
    Append(module, spv::Op::OpFunctionEnd, {});
    module.insert(module.end(), functions.begin(), functions.end());
    module[3] = bound_;
    return module;
  }

  static void Append(Words& section, spv::Op op, const Words& operands) {
    section.push_back(uint32_t(op) | (uint32_t(operands.size() + 1) << 16));
    section.insert(section.end(), operands.begin(), operands.end());
  }

 private:
  static void AppendString(Words& operands, std::string_view string) {
    Words words(string.size() / 4 + 1, 0);
    std::memcpy(words.data(), string.data(), string.size());
    operands.insert(operands.end(), words.begin(), words.end());
  }

  spv::ExecutionModel execution_model_;
  uint32_t bound_ = 1;
  uint32_t void_;
  uint32_t glsl_;
  uint32_t main_;
  std::map<std::pair<ScalarType, uint32_t>, uint32_t> types_;
  Words execution_modes_;
  Words names_;
  Words decorations_;
  Words declarations_;
  Words code_;
};

std::string RunError(Evaluator& shader, const Words& module) {
  if (!shader.Load(module.data(), module.size()) || !shader.Run()) {
    return shader.error();
  }
  return {};
}

enum class FloatMode { kDefault, kRoundToZero, kFlushDenormals };

// Runs one instruction with constant operands.
void CheckOperation(int line, const Value& expected, spv::Op op,
                    int glsl_instruction, const std::vector<Value>& operands,
                    FloatMode mode = FloatMode::kDefault,
                    bool is_undefined = false) {
  ModuleWriter writer;
  const uint32_t type =
      writer.TypeOf(expected.scalar, uint32_t(expected.words.size()));
  const uint32_t result = writer.ResultVariable(type);
  Words ids;
  if (glsl_instruction) {
    ids = {writer.glsl(), uint32_t(glsl_instruction)};
  }
  for (const Value& operand : operands) {
    ids.push_back(operand.is_literal ? operand.words[0]
                                     : writer.Constant(operand));
  }
  if (mode == FloatMode::kRoundToZero) {
    writer.ExecutionMode(spv::ExecutionMode::RoundingModeRTZ, {32});
  } else if (mode == FloatMode::kFlushDenormals) {
    writer.ExecutionMode(spv::ExecutionMode::DenormFlushToZero, {32});
  }
  writer.Code(spv::Op::OpStore, {result, writer.Calculate(op, type, ids)});
  const Words module = writer.Finish();
  const std::string name =
      glsl_instruction
          ? spirv_eval::detail::GlslStd450Name(uint32_t(glsl_instruction))
          : spv::OpToString(op);
  Evaluator shader;
  const std::string error = RunError(shader, module);
  Check(line, error.empty(), name + ": " + error);
  if (error.empty()) {
    CheckWords(line, shader.VariableWords("result"), expected.words, name);
    Check(line, (shader.undefined_result_count() != 0) == is_undefined,
          name + ": " + std::to_string(shader.undefined_result_count()) +
              " undefined results");
  }
}

#define CHECK_OP(op, expected, ...) \
  CheckOperation(__LINE__, expected, spv::Op::op, 0, {__VA_ARGS__})
#define CHECK_OP_MODE(mode, op, expected, ...)                      \
  CheckOperation(__LINE__, expected, spv::Op::op, 0, {__VA_ARGS__}, \
                 FloatMode::mode)
#define CHECK_UNDEFINED(op, make, ...)                                      \
  CheckOperation(__LINE__, make(0xCDCDCDCD), spv::Op::op, 0, {__VA_ARGS__}, \
                 FloatMode::kDefault, true)
#define CHECK_GLSL(instruction, expected, ...)           \
  CheckOperation(__LINE__, expected, spv::Op::OpExtInst, \
                 GLSLstd450##instruction, {__VA_ARGS__})
#define CHECK_GLSL_MODE(mode, instruction, expected, ...) \
  CheckOperation(__LINE__, expected, spv::Op::OpExtInst,  \
                 GLSLstd450##instruction, {__VA_ARGS__}, FloatMode::mode)

void TestFloats() {
  CHECK_OP(OpFAdd, F(1.75f, -1.0f), F(1.5f, 1.0f), F(0.25f, -2.0f));
  // Ties to even.
  CHECK_OP(OpFAdd, F(1.0f, 0x1.000004p0f), F(1.0f, 0x1.000002p0f),
           F(0x1p-24f, 0x1p-24f));
  CHECK_OP_MODE(kRoundToZero, OpFAdd, F(1.0f, 0x1.000002p0f),
                F(1.0f, 0x1.000002p0f), F(0x1.8p-24f, 0x1.8p-24f));
  CHECK_OP(OpFSub, F(0x1.fffffep-1f), F(1.0f), F(0x1p-24f));
  CHECK_OP_MODE(kRoundToZero, OpFSub, F(0x1.fffffep-1f), F(1.0f), F(0x1p-30f));
  CHECK_OP(OpFMul, F(-3.0f, 0x1.555556p-1f), F(1.5f, 0x1.555556p-2f),
           F(-2.0f, 2.0f));
  CHECK_OP(OpFDiv, FBits(0x3EAAAAAB, 0xBF2AAAAB), F(1.0f, 2.0f),
           F(3.0f, -3.0f));
  CHECK_OP_MODE(kRoundToZero, OpFDiv, FBits(0x3EAAAAAA, 0xBF2AAAAA),
                F(1.0f, 2.0f), F(3.0f, -3.0f));
  CHECK_OP(OpFDiv, F(kInfinity, -kInfinity, kNan), F(1.0f, 1.0f, 0.0f),
           F(0.0f, -0.0f, 0.0f));
  CHECK_OP(OpFRem, F(-1.5f, 1.5f), F(-5.5f, 5.5f), F(2.0f, -2.0f));
  CHECK_OP(OpFMod, F(0.5f, -0.5f), F(-5.5f, 5.5f), F(2.0f, -2.0f));
  CHECK_OP(OpFNegate, FBits(0x80000000, 0x40000000), F(0.0f, -2.0f));
  CHECK_OP(OpDot, F(300.0f), F(1.0f, 2.0f, 3.0f, 4.0f),
           F(10.0f, 20.0f, 30.0f, 40.0f));
  CHECK_OP(OpVectorTimesScalar, F(0.5f, -1.0f), F(1.0f, -2.0f), F(0.5f));

  // Arithmetic doesn't preserve the payload of NaN, moving does.
  CHECK_OP(OpFAdd, FBits(0x7FC00000), FBits(0xFFA12345), F(1.0f));
  CHECK_OP(OpFMul, FBits(0x7FC00000, 0x7FC00000), FBits(0x7F812345, 0x7F800000),
           F(1.0f, 0.0f));
  CHECK_OP(OpSelect, FBits(0xFFA12345, 0x7F812345), B(1, 0),
           FBits(0xFFA12345, 0), FBits(0, 0x7F812345));
  CHECK_OP(OpBitcast, U(0xFFA12345), FBits(0xFFA12345));

  // Denormals.
  CHECK_OP(OpFMul, FBits(0x00400000), F(0x1p-126f), F(0.5f));
  CHECK_OP_MODE(kFlushDenormals, OpFMul, FBits(0, 0x80000000),
                F(0x1p-126f, -0x1p-126f), F(0.5f, 0.5f));
  CHECK_OP_MODE(kFlushDenormals, OpFAdd, F(0.0f), F(kDenormal), F(kDenormal));
  CHECK_OP_MODE(kFlushDenormals, OpFOrdEqual, B(1), F(kDenormal), F(0.0f));
  CHECK_OP(OpFOrdEqual, B(0), F(kDenormal), F(0.0f));

  CHECK_OP(OpFOrdEqual, B(1, 0, 0), F(0.0f, 1.0f, kNan), F(-0.0f, 2.0f, kNan));
  CHECK_OP(OpFUnordEqual, B(1, 0, 1), F(0.0f, 1.0f, kNan),
           F(-0.0f, 2.0f, kNan));
  CHECK_OP(OpFOrdNotEqual, B(0, 1, 0), F(1.0f, 1.0f, kNan),
           F(1.0f, 2.0f, 1.0f));
  CHECK_OP(OpFUnordNotEqual, B(0, 1, 1), F(1.0f, 1.0f, kNan),
           F(1.0f, 2.0f, 1.0f));
  CHECK_OP(OpFOrdLessThan, B(1, 0, 0), F(1.0f, 2.0f, kNan),
           F(2.0f, 2.0f, 1.0f));
  CHECK_OP(OpFUnordLessThan, B(1, 0, 1), F(1.0f, 2.0f, kNan),
           F(2.0f, 2.0f, 1.0f));
  CHECK_OP(OpFOrdGreaterThan, B(0, 1, 0), F(2.0f, 3.0f, 1.0f),
           F(2.0f, 2.0f, kNan));
  CHECK_OP(OpFUnordGreaterThan, B(0, 1, 1), F(2.0f, 3.0f, 1.0f),
           F(2.0f, 2.0f, kNan));
  CHECK_OP(OpFOrdLessThanEqual, B(1, 0, 0), F(2.0f, 3.0f, 1.0f),
           F(2.0f, 2.0f, kNan));
  CHECK_OP(OpFUnordLessThanEqual, B(1, 0, 1), F(2.0f, 3.0f, 1.0f),
           F(2.0f, 2.0f, kNan));
  CHECK_OP(OpFOrdGreaterThanEqual, B(1, 0, 0), F(2.0f, 1.0f, 1.0f),
           F(2.0f, 2.0f, kNan));
  CHECK_OP(OpFUnordGreaterThanEqual, B(1, 0, 1), F(2.0f, 1.0f, 1.0f),
           F(2.0f, 2.0f, kNan));
  CHECK_OP(OpIsNan, B(0, 0, 1, 1),
           FBits(0, 0x7F800000, 0x7F800001, 0xFFC00000));
  CHECK_OP(OpIsInf, B(0, 1, 1, 0),
           FBits(0, 0x7F800000, 0xFF800000, 0xFFC00000));
}

void TestIntegers() {
  CHECK_OP(OpIAdd, U(1, 0), U(UINT32_MAX, 7), U(2, -7));
  CHECK_OP(OpISub, U(UINT32_MAX), U(1), U(2));
  CHECK_OP(OpIMul, U(0xFFFE0001, 1), U(0xFFFF, UINT32_MAX),
           U(0xFFFF, UINT32_MAX));
  CHECK_OP(OpSNegate, I(-5, INT32_MIN), I(5, INT32_MIN));
  CHECK_OP(OpUDiv, U(0x7FFFFFFF), U(UINT32_MAX), U(2));
  CHECK_OP(OpUMod, U(1), U(UINT32_MAX), U(2));
  CHECK_OP(OpSDiv, I(-3, -3), I(-7, 7), I(2, -2));
  CHECK_OP(OpSRem, I(-1, 1), I(-7, 7), I(2, -2));
  CHECK_OP(OpSMod, I(1, -1), I(-7, 7), I(2, -2));
  CHECK_UNDEFINED(OpUDiv, U, U(1), U(0));
  CHECK_UNDEFINED(OpSDiv, I, I(INT32_MIN), I(-1));

  CHECK_OP(OpNot, U(0xFFFF0000), U(0x0000FFFF));
  CHECK_OP(OpBitwiseAnd, U(0x0F00), U(0xFF00), U(0x0FF0));
  CHECK_OP(OpBitwiseOr, U(0xFFF0), U(0xFF00), U(0x0FF0));
  CHECK_OP(OpBitwiseXor, U(0xF0F0), U(0xFF00), U(0x0FF0));
  CHECK_OP(OpShiftLeftLogical, U(0x80000000), U(3), U(31));
  CHECK_OP(OpShiftRightLogical, U(1), U(0x80000000), U(31));
  CHECK_OP(OpShiftRightArithmetic, I(-1), I(INT32_MIN), U(31));
  CHECK_UNDEFINED(OpShiftLeftLogical, U, U(1), U(32));

  CHECK_OP(OpBitFieldUExtract, U(0x12, 0xCD), U(0xABCD1234, 0x1234CDEF), U(8),
           U(8));
  CHECK_OP(OpBitFieldUExtract, U(0xABCD1234), U(0xABCD1234), U(0), U(32));
  CHECK_OP(OpBitFieldUExtract, U(0), U(0xABCD1234), U(0), U(0));
  CHECK_OP(OpBitFieldSExtract, I(-2, 7), I(0xE0, 0x70), U(4), U(4));
  CHECK_OP(OpBitFieldInsert, U(0x12FF5678), U(0x12345678), U(0xABFF), U(16),
           U(8));
  CHECK_UNDEFINED(OpBitFieldUExtract, U, U(1), U(30), U(3));
  CHECK_OP(OpBitReverse, U(0x80000001, 0x00000002), U(0x80000001, 0x40000000));
  CHECK_OP(OpBitCount, I(32, 3), U(UINT32_MAX, 0x80000101));

  CHECK_OP(OpUGreaterThan, B(1, 0), U(UINT32_MAX, 1), U(1, 1));
  CHECK_OP(OpUGreaterThanEqual, B(1, 0), U(1, 0), U(1, 1));
  CHECK_OP(OpULessThan, B(0, 1), U(UINT32_MAX, 0), U(1, 1));
  CHECK_OP(OpULessThanEqual, B(1, 0), U(1, 2), U(1, 1));
  CHECK_OP(OpSGreaterThan, B(0, 1), I(-1, 2), I(1, 1));
  CHECK_OP(OpSGreaterThanEqual, B(1, 0), I(1, -1), I(1, 1));
  CHECK_OP(OpSLessThan, B(1, 0), I(-1, 1), I(1, 1));
  CHECK_OP(OpSLessThanEqual, B(1, 0), I(1, 2), I(1, 1));
  CHECK_OP(OpIEqual, B(1, 0), U(1, 2), U(1, 1));
  CHECK_OP(OpINotEqual, B(0, 1), U(1, 2), U(1, 1));

  CHECK_OP(OpLogicalAnd, B(0, 0, 1), B(0, 1, 1), B(1, 0, 1));
  CHECK_OP(OpLogicalOr, B(1, 0, 1), B(0, 0, 1), B(1, 0, 1));
  CHECK_OP(OpLogicalNot, B(1, 0), B(0, 1));
  CHECK_OP(OpLogicalEqual, B(0, 1), B(0, 1), B(1, 1));
  CHECK_OP(OpLogicalNotEqual, B(1, 0), B(0, 1), B(1, 1));
  CHECK_OP(OpAny, B(1), B(0, 0, 1));
  CHECK_OP(OpAny, B(0), B(0, 0, 0));
  CHECK_OP(OpAll, B(0), B(1, 0, 1));
  CHECK_OP(OpAll, B(1), B(1, 1, 1));
}

void TestConversionsAndComposites() {
  CHECK_OP(OpConvertFToU, U(3, 4294967040u), F(3.99f, 4294967040.0f));
  CHECK_OP(OpConvertFToS, I(-3, INT32_MIN), F(-3.99f, -2147483648.0f));
  // -0.99 is truncated to 0, which is in the range.
  CHECK_OP(OpConvertFToU, U(0), F(-0.99f));
  CHECK_UNDEFINED(OpConvertFToU, U, F(-1.0f));
  CHECK_UNDEFINED(OpConvertFToU, U, F(4294967296.0f));
  CHECK_UNDEFINED(OpConvertFToS, I, F(2147483648.0f));
  CHECK_UNDEFINED(OpConvertFToS, I, F(kNan));
  CHECK_OP(OpConvertUToF, F(4294967296.0f, 16777216.0f),
           U(UINT32_MAX, 16777217));
  CHECK_OP_MODE(kRoundToZero, OpConvertUToF, F(4294967040.0f), U(UINT32_MAX));
  CHECK_OP(OpConvertSToF, F(-1.0f, -2147483648.0f), I(-1, INT32_MIN));

  CHECK_OP(OpCompositeConstruct, F(1.0f, 2.0f, 3.0f, 4.0f), F(1.0f, 2.0f),
           F(3.0f), F(4.0f));
  CHECK_OP(OpCompositeExtract, F(3.0f), F(1.0f, 2.0f, 3.0f), Literal(2));
  CHECK_OP(OpCompositeInsert, F(1.0f, 9.0f), F(9.0f), F(1.0f, 2.0f),
           Literal(1));
  CHECK_OP(OpVectorShuffle, F(4.0f, 1.0f, 3.0f), F(1.0f, 2.0f), F(3.0f, 4.0f),
           Literal(3), Literal(0), Literal(2));
  CHECK_OP(OpVectorExtractDynamic, U(30), U(10, 20, 30), U(2));
  CHECK_UNDEFINED(OpVectorExtractDynamic, U, U(10, 20, 30), U(3));
  CHECK_OP(OpVectorInsertDynamic, U(10, 5, 30), U(10, 20, 30), U(5), U(1));
  // A scalar condition applies to the whole vector.
  CHECK_OP(OpSelect, U(1, 2), B(1), U(1, 2), U(3, 4));
}

void TestGlslFunctions() {
  CHECK_GLSL(Floor, F(1.0f, -2.0f), F(1.5f, -1.5f));
  CHECK_GLSL(Ceil, F(2.0f, -1.0f), F(1.5f, -1.5f));
  CHECK_GLSL(Trunc, F(1.0f, -1.0f), F(1.5f, -1.5f));
  CHECK_GLSL(RoundEven, F(0.0f, 2.0f, -2.0f, 3.0f),
             F(0.5f, 1.5f, -2.5f, 2.51f));
  CHECK_GLSL(Fract, F(0.75f, 0.25f), F(1.75f, -1.75f));
  CHECK_GLSL(FAbs, FBits(0, 0x40000000, 0x7F812345),
             FBits(0x80000000, 0xC0000000, 0xFF812345));
  CHECK_GLSL(SAbs, I(5, 5), I(5, -5));

  CHECK_GLSL(Sqrt, F(3.0f, 0.0f), F(9.0f, 0.0f));
  CHECK_GLSL(Sqrt, FBits(0x3FB504F3), F(2.0f));
  CHECK_GLSL_MODE(kRoundToZero, Sqrt, FBits(0x3FDDB3D7), F(3.0f));
  CHECK_GLSL(InverseSqrt, F(0.25f, kInfinity), F(16.0f, 0.0f));
  CHECK_GLSL(Exp2, F(8.0f, 0.125f, 0x1.6a09e6p0f), F(3.0f, -3.0f, 0.5f));
  CHECK_GLSL(Log2, F(3.0f, -3.0f, -kInfinity), F(8.0f, 0.125f, 0.0f));
  CHECK_GLSL(Sin, F(0.0f, 1.0f), F(0.0f, 1.57079632f));
  CHECK_GLSL(Cos, F(1.0f, -1.0f), F(0.0f, 3.14159265f));
  CHECK_GLSL(Ldexp, F(12.0f, 0.375f), F(1.5f, 1.5f), I(3, -2));

  // Clamping with NaN: the other operand for the N ones, for the F ones, x
  // unless the comparison is true.
  CHECK_GLSL(NMin, F(1.0f, 1.0f, -1.0f), F(kNan, 1.0f, -1.0f),
             F(1.0f, kNan, 1.0f));
  CHECK_GLSL(NMax, F(1.0f, 1.0f, 1.0f), F(kNan, 1.0f, -1.0f),
             F(1.0f, kNan, 1.0f));
  CHECK_GLSL(NClamp, F(0.0f, 1.0f, 0.5f, 0.0f), F(-1.0f, 2.0f, 0.5f, kNan),
             F(0.0f, 0.0f, 0.0f, 0.0f), F(1.0f, 1.0f, 1.0f, 1.0f));
  CHECK_GLSL(FMin, F(kNan, 1.0f, -1.0f), F(kNan, 1.0f, -1.0f),
             F(1.0f, kNan, 1.0f));
  CHECK_GLSL(FMax, F(kNan, 1.0f, 1.0f), F(kNan, 1.0f, -1.0f),
             F(1.0f, kNan, 1.0f));
  CHECK_GLSL(FClamp, F(0.0f, 1.0f, 0.5f), F(-1.0f, 2.0f, 0.5f),
             F(0.0f, 0.0f, 0.0f), F(1.0f, 1.0f, 1.0f));

  CHECK_GLSL(UMin, U(1, 2), U(UINT32_MAX, 2), U(1, 3));
  CHECK_GLSL(UMax, U(UINT32_MAX, 3), U(UINT32_MAX, 2), U(1, 3));
  CHECK_GLSL(UClamp, U(2, 5, 3), U(1, 9, 3), U(2, 2, 2), U(5, 5, 5));
  CHECK_GLSL(SMin, I(-1, 2), I(-1, 2), I(1, 3));
  CHECK_GLSL(SMax, I(1, 3), I(-1, 2), I(1, 3));
  CHECK_GLSL(SClamp, I(-2, 5, 3), I(-9, 9, 3), I(-2, -2, -2), I(5, 5, 5));
  CHECK_GLSL(FindUMsb, I(31, 0, 4, -1), U(UINT32_MAX, 1, 0x10, 0));

  // 1.0, 2^-24, the largest number, then infinity, -NaN with the canonical
  // bits.
  CHECK_GLSL(UnpackHalf2x16, F(1.0f, 0x1p-24f), U(0x00013C00));
  CHECK_GLSL(UnpackHalf2x16, F(65504.0f, -2.0f), U(0xC0007BFF));
  CHECK_GLSL(UnpackHalf2x16, FBits(0x7F800000, 0x7FC00000), U(0xFFFF7C00));
  CHECK_GLSL(PackHalf2x16, U(0xC0003C00), F(1.0f, -2.0f));
  // Halfway between representable numbers, to the even one.
  CHECK_GLSL(PackHalf2x16, U(0x3C023C00), F(1.0f + 0x1p-11f, 1.0f + 0x3p-11f));
  CHECK_GLSL(PackHalf2x16, U(0x7C007BFF), F(65519.0f, 65520.0f));
  CHECK_GLSL(PackHalf2x16, U(0x00010000), F(0x1p-25f, 0x1.8p-25f));
}

void TestRoundingModeIsRestored() {
  CHECK_OP_MODE(kRoundToZero, OpFDiv, FBits(0x3EAAAAAA), F(1.0f), F(3.0f));
  volatile float one = 1.0f;
  volatile float three = 3.0f;
  CHECK(std::bit_cast<uint32_t>(one / three) == 0x3EAAAAAB);
}

void TestControlFlow() {
  {
    // Fibonacci numbers: the phis are assigned at once, not in their order.
    ModuleWriter writer;
    const uint32_t uint_type = writer.TypeOf(ScalarType::kUint);
    const uint32_t result = writer.ResultVariable(uint_type);
    const uint32_t zero = writer.Constant(U(0));
    const uint32_t one = writer.Constant(U(1));
    const uint32_t count = writer.Constant(U(10));
    const uint32_t entry = writer.NewId();
    const uint32_t header = writer.NewId();
    const uint32_t body = writer.NewId();
    const uint32_t loop_continue = writer.NewId();
    const uint32_t merge = writer.NewId();
    const uint32_t a = writer.NewId();
    const uint32_t b = writer.NewId();
    const uint32_t i = writer.NewId();
    const uint32_t sum = writer.NewId();
    const uint32_t next = writer.NewId();
    writer.Code(spv::Op::OpBranch, {entry});
    writer.Label(entry);
    writer.Code(spv::Op::OpBranch, {header});
    writer.Label(header);
    writer.Code(spv::Op::OpPhi, {uint_type, a, zero, entry, b, loop_continue});
    writer.Code(spv::Op::OpPhi, {uint_type, b, one, entry, sum, loop_continue});
    writer.Code(spv::Op::OpPhi,
                {uint_type, i, zero, entry, next, loop_continue});
    const uint32_t is_less = writer.Calculate(
        spv::Op::OpULessThan, writer.TypeOf(ScalarType::kBool), {i, count});
    writer.Code(spv::Op::OpLoopMerge, {merge, loop_continue, 0});
    writer.Code(spv::Op::OpBranchConditional, {is_less, body, merge});
    writer.Label(body);
    writer.Code(spv::Op::OpIAdd, {uint_type, sum, a, b});
    writer.Code(spv::Op::OpBranch, {loop_continue});
    writer.Label(loop_continue);
    writer.Code(spv::Op::OpIAdd, {uint_type, next, i, one});
    writer.Code(spv::Op::OpBranch, {header});
    writer.Label(merge);
    writer.Code(spv::Op::OpStore, {result, a});
    Evaluator shader;
    CHECK(RunError(shader, writer.Finish()) == "");
    CHECK_WORDS(shader.VariableWords("result"), {55});
  }

  for (const auto& [selector, expected] :
       {std::pair(1, 11), std::pair(5, 10), std::pair(6, 100)}) {
    // 1 falls through to 5.
    ModuleWriter writer;
    const uint32_t uint_type = writer.TypeOf(ScalarType::kUint);
    const uint32_t result = writer.ResultVariable(uint_type);
    const uint32_t selector_id = writer.Constant(U(selector));
    const uint32_t zero = writer.Constant(U(0));
    const uint32_t one = writer.Constant(U(1));
    const uint32_t ten = writer.Constant(U(10));
    const uint32_t hundred = writer.Constant(U(100));
    const uint32_t case_1 = writer.NewId();
    const uint32_t case_5 = writer.NewId();
    const uint32_t case_default = writer.NewId();
    const uint32_t merge = writer.NewId();
    const auto add = [&](uint32_t value) {
      const uint32_t loaded =
          writer.Calculate(spv::Op::OpLoad, uint_type, {result});
      writer.Code(spv::Op::OpStore,
                  {result, writer.Calculate(spv::Op::OpIAdd, uint_type,
                                            {loaded, value})});
    };
    writer.Code(spv::Op::OpStore, {result, zero});
    writer.Code(spv::Op::OpSelectionMerge, {merge, 0});
    writer.Code(spv::Op::OpSwitch,
                {selector_id, case_default, 1, case_1, 5, case_5});
    writer.Label(case_default);
    add(hundred);
    writer.Code(spv::Op::OpBranch, {merge});
    writer.Label(case_1);
    add(one);
    writer.Code(spv::Op::OpBranch, {case_5});
    writer.Label(case_5);
    add(ten);
    writer.Code(spv::Op::OpBranch, {merge});
    writer.Label(merge);
    Evaluator shader;
    CHECK(RunError(shader, writer.Finish()) == "");
    CHECK_WORDS(shader.VariableWords("result"), {uint32_t(expected)});
  }

  {
    // x * 3 through a function with a return value and a pointer parameter.
    ModuleWriter writer;
    const uint32_t uint_type = writer.TypeOf(ScalarType::kUint);
    const uint32_t result = writer.ResultVariable(uint_type);
    const uint32_t two = writer.Constant(U(2));
    const uint32_t seven = writer.Constant(U(7));
    const uint32_t pointer_type =
        writer.PointerTo(uint_type, spv::StorageClass::Function);
    const uint32_t function_type =
        writer.DeclareType(spv::Op::OpTypeFunction, {uint_type, pointer_type});
    const uint32_t function = writer.NewId();
    const uint32_t local = writer.NewId();
    writer.Code(spv::Op::OpVariable,
                {pointer_type, local, uint32_t(spv::StorageClass::Function)});
    writer.Code(spv::Op::OpStore, {local, seven});
    const uint32_t returned =
        writer.Calculate(spv::Op::OpFunctionCall, uint_type, {function, local});
    const uint32_t changed =
        writer.Calculate(spv::Op::OpLoad, uint_type, {local});
    writer.Code(spv::Op::OpStore,
                {result, writer.Calculate(spv::Op::OpIAdd, uint_type,
                                          {returned, changed})});
    // Doubles what the parameter points to, and returns the original.
    const uint32_t parameter = writer.NewId();
    const uint32_t original = writer.NewId();
    const uint32_t doubled = writer.NewId();
    Words code;
    ModuleWriter::Append(code, spv::Op::OpFunction,
                         {uint_type, function, 0, function_type});
    ModuleWriter::Append(code, spv::Op::OpFunctionParameter,
                         {pointer_type, parameter});
    ModuleWriter::Append(code, spv::Op::OpLabel, {writer.NewId()});
    ModuleWriter::Append(code, spv::Op::OpLoad,
                         {uint_type, original, parameter});
    ModuleWriter::Append(code, spv::Op::OpIMul,
                         {uint_type, doubled, original, two});
    ModuleWriter::Append(code, spv::Op::OpStore, {parameter, doubled});
    ModuleWriter::Append(code, spv::Op::OpReturnValue, {original});
    ModuleWriter::Append(code, spv::Op::OpFunctionEnd, {});
    Evaluator shader;
    CHECK(RunError(shader, writer.Finish(code)) == "");
    CHECK_WORDS(shader.VariableWords("result"), {21});
  }

  for (const bool is_demote : {false, true}) {
    // What is after OpKill isn't executed, unlike after a demotion, but then
    // the storage buffers aren't written to.
    ModuleWriter writer(spv::ExecutionModel::Fragment);
    const uint32_t uint_type = writer.TypeOf(ScalarType::kUint);
    const uint32_t result = writer.ResultVariable(uint_type);
    const uint32_t block =
        writer.DeclareType(spv::Op::OpTypeStruct, {uint_type});
    writer.DecorateMember(block, 0, spv::Decoration::Offset, {0});
    const uint32_t buffer =
        writer.GlobalVariable(block, spv::StorageClass::StorageBuffer);
    writer.Decorate(buffer, spv::Decoration::DescriptorSet, 0);
    writer.Decorate(buffer, spv::Decoration::Binding, 0);
    const uint32_t pointer =
        writer.PointerTo(uint_type, spv::StorageClass::StorageBuffer);
    const uint32_t zero = writer.Constant(U(0));
    const uint32_t one = writer.Constant(U(1));
    writer.Code(spv::Op::OpStore, {result, zero});
    if (is_demote) {
      writer.Code(spv::Op::OpDemoteToHelperInvocationEXT, {});
    } else {
      writer.Code(spv::Op::OpKill, {});
      writer.Label(writer.NewId());
    }
    writer.Code(spv::Op::OpStore, {result, one});
    writer.Code(spv::Op::OpStore, {writer.Calculate(spv::Op::OpAccessChain,
                                                    pointer, {buffer, zero}),
                                   one});
    const Words module = writer.Finish();
    Evaluator shader;
    CHECK(shader.Load(module.data(), module.size()));
    uint32_t memory = 5;
    CHECK(shader.BindBuffer(0, 0, &memory, sizeof(memory)));
    CHECK(shader.Run());
    CHECK(shader.is_discarded());
    CHECK(shader.is_killed() == !is_demote);
    CHECK(shader.is_demoted() == is_demote);
    CHECK_WORDS(shader.VariableWords("result"), {uint32_t(is_demote)});
    CHECK(memory == 5);
  }
}

void TestMemoryLayouts() {
  ModuleWriter writer;
  const uint32_t uint_type = writer.TypeOf(ScalarType::kUint);
  const uint32_t float_type = writer.TypeOf(ScalarType::kFloat);
  const uint32_t float2_type = writer.TypeOf(ScalarType::kFloat, 2);
  const uint32_t float3_type = writer.TypeOf(ScalarType::kFloat, 3);
  const uint32_t two = writer.Constant(U(2));
  const uint32_t zero = writer.Constant(U(0));
  const uint32_t one = writer.Constant(U(1));
  const uint32_t three = writer.Constant(U(3));
  const uint32_t four = writer.Constant(U(4));
  const uint32_t five = writer.Constant(U(5));
  const uint32_t array_type =
      writer.DeclareType(spv::Op::OpTypeArray, {float2_type, three});
  writer.Decorate(array_type, spv::Decoration::ArrayStride, 16);
  const uint32_t matrix_type =
      writer.DeclareType(spv::Op::OpTypeMatrix, {float3_type, 2});
  // { uint a; vec3 b; float c; vec2 d[3]; mat2x3 e; layout(row_major) mat2x3 f
  // } in std140.
  const uint32_t uniform_type = writer.DeclareType(
      spv::Op::OpTypeStruct, {uint_type, float3_type, float_type, array_type,
                              matrix_type, matrix_type});
  const uint32_t offsets[] = {0, 16, 28, 32, 80, 112};
  for (uint32_t i = 0; i < std::size(offsets); ++i) {
    writer.DecorateMember(uniform_type, i, spv::Decoration::Offset,
                          {offsets[i]});
  }
  writer.DecorateMember(uniform_type, 4, spv::Decoration::ColMajor, {});
  writer.DecorateMember(uniform_type, 4, spv::Decoration::MatrixStride, {16});
  writer.DecorateMember(uniform_type, 5, spv::Decoration::RowMajor, {});
  writer.DecorateMember(uniform_type, 5, spv::Decoration::MatrixStride, {16});
  const uint32_t uniform =
      writer.GlobalVariable(uniform_type, spv::StorageClass::Uniform);
  writer.Decorate(uniform, spv::Decoration::DescriptorSet, 1);
  writer.Decorate(uniform, spv::Decoration::Binding, 2);
  // { uint a; uint b[]; }
  const uint32_t runtime_array_type =
      writer.DeclareType(spv::Op::OpTypeRuntimeArray, {uint_type});
  writer.Decorate(runtime_array_type, spv::Decoration::ArrayStride, 4);
  const uint32_t storage_type = writer.DeclareType(
      spv::Op::OpTypeStruct, {uint_type, runtime_array_type});
  writer.DecorateMember(storage_type, 0, spv::Decoration::Offset, {0});
  writer.DecorateMember(storage_type, 1, spv::Decoration::Offset, {4});
  const uint32_t storage =
      writer.GlobalVariable(storage_type, spv::StorageClass::StorageBuffer);
  writer.Decorate(storage, spv::Decoration::DescriptorSet, 0);
  writer.Decorate(storage, spv::Decoration::Binding, 3);

  const auto load = [&](const char* name, uint32_t type, Words path) {
    path.insert(path.begin(), uniform);
    const uint32_t pointer = writer.Calculate(
        spv::Op::OpAccessChain,
        writer.PointerTo(type, spv::StorageClass::Uniform), path);
    writer.Code(spv::Op::OpStore,
                {writer.ResultVariable(type, name),
                 writer.Calculate(spv::Op::OpLoad, type, {pointer})});
  };
  load("a", uint_type, {zero});
  load("b", float3_type, {one});
  load("c", float_type, {two});
  load("d2", float2_type, {three, two});
  load("d2y", float_type, {three, two, one});
  load("e", matrix_type, {four});
  load("e1", float3_type, {four, one});
  load("e1z", float_type, {four, one, two});
  load("f", matrix_type, {five});
  load("f1", float3_type, {five, one});
  load("f1z", float_type, {five, one, two});
  // b[a + 1] = b.length(), and an atomic addition to a.
  const uint32_t storage_pointer_type =
      writer.PointerTo(uint_type, spv::StorageClass::StorageBuffer);
  const uint32_t length =
      writer.Calculate(spv::Op::OpArrayLength, uint_type, {storage, 1});
  const uint32_t a_pointer = writer.Calculate(
      spv::Op::OpAccessChain, storage_pointer_type, {storage, zero});
  const uint32_t index = writer.Calculate(
      spv::Op::OpIAdd, uint_type,
      {writer.Calculate(spv::Op::OpLoad, uint_type, {a_pointer}), one});
  writer.Code(spv::Op::OpStore,
              {writer.Calculate(spv::Op::OpAccessChain, storage_pointer_type,
                                {storage, one, index}),
               length});
  writer.Code(spv::Op::OpStore,
              {writer.ResultVariable(uint_type, "before"),
               writer.Calculate(spv::Op::OpAtomicIAdd, uint_type,
                                {a_pointer, one, zero, five})});
  const Words module = writer.Finish();

  std::array<uint32_t, 40> uniform_data;
  for (uint32_t i = 0; i < uniform_data.size(); ++i) {
    uniform_data[i] = 100 + i;
  }
  std::array<uint32_t, 8> storage_data = {3, 0, 0, 0, 0, 0, 0, 0};
  Evaluator shader;
  CHECK(shader.Load(module.data(), module.size()));
  CHECK(!shader.BindBuffer(1, 1, uniform_data.data(), sizeof(uniform_data)));
  CHECK(shader.BindBuffer(1, 2, std::as_const(uniform_data).data(),
                          sizeof(uniform_data)));
  CHECK(!shader.Run() &&
        shader.error().find("set 0 binding 3") != std::string::npos);
  CHECK(shader.BindBuffer(0, 3, storage_data.data(), sizeof(storage_data)));
  CHECK(shader.Run());
  CHECK_WORDS(shader.VariableWords("a"), {100});
  CHECK_WORDS(shader.VariableWords("b"), {104, 105, 106});
  CHECK_WORDS(shader.VariableWords("c"), {107});
  CHECK_WORDS(shader.VariableWords("d2"), {116, 117});
  CHECK_WORDS(shader.VariableWords("d2y"), {117});
  CHECK_WORDS(shader.VariableWords("e"), {120, 121, 122, 124, 125, 126});
  CHECK_WORDS(shader.VariableWords("e1"), {124, 125, 126});
  CHECK_WORDS(shader.VariableWords("e1z"), {126});
  // The elements of a row are contiguous.
  CHECK_WORDS(shader.VariableWords("f"), {128, 132, 136, 129, 133, 137});
  CHECK_WORDS(shader.VariableWords("f1"), {129, 133, 137});
  CHECK_WORDS(shader.VariableWords("f1z"), {137});
  CHECK_WORDS(shader.VariableWords("before"), {3});
  CHECK_WORDS(Words(storage_data.begin(), storage_data.end()),
              {8, 0, 0, 0, 0, 7, 0, 0});

  // Now a + 1 is out of bounds.
  CHECK(!shader.Run() &&
        shader.error().find("Access to bytes 40 to 44") != std::string::npos);
  storage_data[0] = 8;
  CHECK(
      shader.BindBuffer(0, 3, storage_data.data(), sizeof(storage_data), true));
  CHECK(shader.Run());
  CHECK_WORDS(Words(storage_data.begin(), storage_data.end()),
              {13, 0, 0, 0, 0, 7, 0, 0});
  CHECK(shader.BindBuffer(0, 3, std::as_const(storage_data).data(),
                          sizeof(storage_data)));
  storage_data[0] = 0;
  CHECK(!shader.Run() &&
        shader.error().find("constant buffer") != std::string::npos);
}

void TestSpecializationConstants() {
  ModuleWriter writer;
  const uint32_t uint_type = writer.TypeOf(ScalarType::kUint);
  const uint32_t result = writer.ResultVariable(uint_type);
  const uint32_t two = writer.Constant(U(2));
  const uint32_t constant = writer.NewId();
  writer.Decorate(constant, spv::Decoration::SpecId, 7);
  writer.Declare(spv::Op::OpSpecConstant, {uint_type, constant, 10});
  const uint32_t doubled = writer.NewId();
  writer.Declare(
      spv::Op::OpSpecConstantOp,
      {uint_type, doubled, uint32_t(spv::Op::OpIMul), constant, two});
  writer.Code(spv::Op::OpStore, {result, doubled});
  Evaluator shader;
  CHECK(RunError(shader, writer.Finish()) == "");
  CHECK_WORDS(shader.VariableWords("result"), {20});
  CHECK(!shader.SetSpecConstant(8, 1));
  CHECK(shader.SetSpecConstant(7, 21));
  CHECK(shader.Run());
  CHECK_WORDS(shader.VariableWords("result"), {42});
}

// The offset in words of the last instruction `op` in a module.
size_t FindInstruction(const Words& module, spv::Op op) {
  size_t found = 0;
  for (size_t offset = 5; offset < module.size();
       offset += module[offset] >> 16) {
    if ((module[offset] & 0xFFFF) == uint32_t(op)) {
      found = offset;
    }
  }
  return found;
}

void TestErrors() {
  Evaluator shader;
  CHECK(!shader.Run() && !shader.error().empty());
  CHECK(!shader.Load(std::vector<uint8_t>(64)) && !shader.error().empty());

  {
    // Unknown instructions are only reported when executed, by the name and the
    // offset.
    ModuleWriter writer;
    const uint32_t bool_type = writer.TypeOf(ScalarType::kBool);
    const uint32_t result = writer.ResultVariable(bool_type);
    const uint32_t scope = writer.Constant(U(uint32_t(spv::Scope::Subgroup)));
    writer.Code(spv::Op::OpStore,
                {result, writer.Calculate(spv::Op::OpGroupNonUniformElect,
                                          bool_type, {scope})});
    const Words module = writer.Finish();
    const std::string error = RunError(shader, module);
    const std::string offset = std::to_string(
        FindInstruction(module, spv::Op::OpGroupNonUniformElect));
    CHECK(error.find("OpGroupNonUniformElect") != std::string::npos);
    CHECK(error.find("word " + offset) != std::string::npos);
  }
  {
    ModuleWriter writer;
    const uint32_t float_type = writer.TypeOf(ScalarType::kFloat);
    const uint32_t result = writer.ResultVariable(float_type);
    const uint32_t one = writer.Constant(F(1.0f));
    writer.Code(
        spv::Op::OpStore,
        {result, writer.Calculate(spv::Op::OpExtInst, float_type,
                                  {writer.glsl(), GLSLstd450Sinh, one})});
    CHECK(RunError(shader, writer.Finish()).find("Sinh") != std::string::npos);
  }
  {
    ModuleWriter writer;
    writer.DeclareType(spv::Op::OpTypeFloat, {64});
    CHECK(RunError(shader, writer.Finish()).find("OpTypeFloat") !=
          std::string::npos);
  }
  {
    // An operand which isn't defined.
    ModuleWriter writer;
    const uint32_t uint_type = writer.TypeOf(ScalarType::kUint);
    const uint32_t undefined = writer.NewId();
    writer.Code(spv::Op::OpStore,
                {writer.ResultVariable(uint_type),
                 writer.Calculate(spv::Op::OpNot, uint_type, {undefined})});
    CHECK(RunError(shader, writer.Finish())
              .find("unknown operand %" + std::to_string(undefined)) !=
          std::string::npos);
  }
  {
    // An infinite loop.
    ModuleWriter writer;
    const uint32_t loop = writer.NewId();
    writer.Code(spv::Op::OpBranch, {loop});
    writer.Label(loop);
    writer.Code(spv::Op::OpBranch, {loop});
    writer.Label(writer.NewId());
    const Words module = writer.Finish();
    CHECK(shader.Load(module.data(), module.size()));
    shader.set_step_limit(1000);
    CHECK(!shader.Run());
    CHECK(shader.error().find("more than 1000 steps") != std::string::npos);
  }
  {
    // The value of an uninitialized variable is counted as undefined, and may
    // be changed to see if anything depends on it.
    ModuleWriter writer;
    const uint32_t uint_type = writer.TypeOf(ScalarType::kUint);
    const uint32_t source = writer.ResultVariable(uint_type, "source");
    writer.Code(spv::Op::OpStore,
                {writer.ResultVariable(uint_type),
                 writer.Calculate(spv::Op::OpLoad, uint_type, {source})});
    CHECK(RunError(shader, writer.Finish()) == "");
    CHECK(shader.undefined_result_count() == 1);
    CHECK_WORDS(shader.VariableWords("result"), {0xCDCDCDCD});
    shader.set_undefined_word(5);
    CHECK(shader.Run());
    CHECK_WORDS(shader.VariableWords("result"), {5});
  }
}

void TestInputsAndDerivatives() {
  // out0 = in0.xy + in1.z (at the component 2), and the derivatives.
  ModuleWriter writer(spv::ExecutionModel::Fragment);
  const uint32_t float_type = writer.TypeOf(ScalarType::kFloat);
  const uint32_t float2_type = writer.TypeOf(ScalarType::kFloat, 2);
  const uint32_t in_0 =
      writer.GlobalVariable(float2_type, spv::StorageClass::Input);
  writer.Decorate(in_0, spv::Decoration::Location, 0);
  const uint32_t in_1 =
      writer.GlobalVariable(float_type, spv::StorageClass::Input);
  writer.Decorate(in_1, spv::Decoration::Location, 1);
  writer.Decorate(in_1, spv::Decoration::Component, 2);
  const auto output = [&](uint32_t location, uint32_t index, uint32_t value) {
    const uint32_t id =
        writer.GlobalVariable(float2_type, spv::StorageClass::Output);
    writer.Decorate(id, spv::Decoration::Location, location);
    writer.Decorate(id, spv::Decoration::Index, index);
    writer.Code(spv::Op::OpStore, {id, value});
  };
  const uint32_t position =
      writer.Calculate(spv::Op::OpLoad, float2_type, {in_0});
  const uint32_t added = writer.Calculate(spv::Op::OpLoad, float_type, {in_1});
  output(0, 0,
         writer.Calculate(
             spv::Op::OpFAdd, float2_type,
             {position, writer.Calculate(spv::Op::OpCompositeConstruct,
                                         float2_type, {added, added})}));
  output(0, 1, writer.Calculate(spv::Op::OpDPdx, float2_type, {position}));
  output(1, 0, writer.Calculate(spv::Op::OpDPdy, float2_type, {position}));
  output(2, 0, writer.Calculate(spv::Op::OpDPdxFine, float2_type, {position}));
  output(3, 0, writer.Calculate(spv::Op::OpFwidth, float2_type, {position}));
  const Words module = writer.Finish();

  Evaluator shader;
  CHECK(shader.Load(module.data(), module.size()));
  CHECK(shader.execution_model() == spv::ExecutionModel::Fragment);
  CHECK(shader.SetInputFloats(0, {0.5f, 1.5f}));
  CHECK(!shader.SetInputFloats(2, {0.0f}));
  CHECK(!shader.Run() &&
        shader.error().find("location 1") != std::string::npos);
  CHECK(shader.SetInputFloats(1, {0.0f, 0.0f, 10.0f}));
  CHECK(shader.Run());
  CHECK_WORDS(shader.OutputWords(0), FloatWords({10.5f, 11.5f}));
  CHECK_WORDS(shader.OutputWords(0, 1), FloatWords({0.0f, 0.0f}));
  CHECK(shader.OutputWords(4).empty());

  // x*x and x*y in the 2x2 quad starting at (1, 2).
  std::array<Evaluator, 4> pixels = {shader, shader, shader, shader};
  for (uint32_t i = 0; i < 4; ++i) {
    const float x = float(1 + (i & 1));
    const float y = float(2 + (i >> 1));
    pixels[i].SetInputFloats(0, {x * x, x * y});
  }
  CHECK(RunQuad(pixels));
  CHECK_WORDS(pixels[0].OutputWords(0), FloatWords({11.0f, 12.0f}));
  CHECK_WORDS(pixels[0].OutputWords(0, 1), FloatWords({3.0f, 2.0f}));
  CHECK_WORDS(pixels[0].OutputWords(1), FloatWords({0.0f, 1.0f}));
  CHECK_WORDS(pixels[0].OutputWords(2), FloatWords({3.0f, 2.0f}));
  CHECK_WORDS(pixels[0].OutputWords(3), FloatWords({3.0f, 3.0f}));
  // Coarse in the whole quad, fine in each of the rows.
  CHECK_WORDS(pixels[3].OutputWords(0, 1), FloatWords({3.0f, 2.0f}));
  CHECK_WORDS(pixels[3].OutputWords(2), FloatWords({3.0f, 3.0f}));
}

// Shaders from the production translator.

namespace xenos = xe::gpu::xenos;
namespace ucode = xe::gpu::ucode;
using Translator = xe::gpu::SpirvShaderTranslator;
using xenos_host::GuestState;
using xenos_host::PixelShaderModification;
using xenos_host::Texture2DFetchConstant;
using xenos_host::VertexShaderModification;

// Shared memory with every dword being its address as a big-endian float.
Words AddressMemory(uint32_t dword_count) {
  Words memory(dword_count);
  for (uint32_t i = 0; i < dword_count; ++i) {
    memory[i] = xe::byte_swap(std::bit_cast<uint32_t>(float(i)));
  }
  return memory;
}

bool Translate(int line, Evaluator& shader, xenos::ShaderType type,
               const std::vector<xenos_asm::Exec>& execs,
               const xenos_host::TranslationOptions& options) {
  std::string error;
  const std::vector<uint8_t> spirv = xenos_host::TranslateShader(
      type, xenos_asm::Assemble(execs), options, &error);
  Check(line, !spirv.empty(), "Translation has failed: " + error);
  const bool is_loaded = !spirv.empty() && shader.Load(spirv);
  Check(line, is_loaded, "Loading has failed: " + shader.error());
  return is_loaded;
}

bool RunShader(int line, Evaluator& shader) {
  const bool has_succeeded = shader.Run();
  Check(line, has_succeeded, "Running has failed: " + shader.error());
  return has_succeeded;
}
#define RUN(shader) RunShader(__LINE__, shader)

void TestVertexShader() {
  using namespace xenos_asm;
  // Vertices of 6 dwords: a float4 position and a k_8_8_8_8 color, then the
  // index of the next vertex as a float.
  VertexFetchOptions position_fetch;
  position_fetch.stride_dwords = 6;
  VertexFetchOptions color_fetch = position_fetch;
  color_fetch.format = xenos::VertexFormat::k_8_8_8_8;
  color_fetch.is_normalized = true;
  color_fetch.offset_dwords = 4;
  color_fetch.is_mini = true;
  xenos_host::TranslationOptions options;
  options.modification = VertexShaderModification(0b101);
  Evaluator shader;
  if (!Translate(
          __LINE__, shader, xenos::ShaderType::kVertex,
          {{{
                VertexFetch(1, 0, 0, position_fetch),
                VertexFetch(2, 0, 0, color_fetch),
                // r3 = position * c0 + c1
                Vector(ucode::AluVectorOpcode::kMad, 3, 0b1111, R(1), C(0),
                       C(1)),
                // r4.xy = dot(position, c0), position.wzyx * color > c1 ...
                Vector(ucode::AluVectorOpcode::kDp4, 4, 0b0001, R(1), C(0)),
                Vector(ucode::AluVectorOpcode::kSge, 4, 0b0110, R(1), C(1)),
                Scalar(ucode::AluScalarOpcode::kRcp, 4, 0b1000, C(0, kXXXX)),
            },
            Predicate::kAlways,
            {}},
           {{
                Export(ucode::ExportRegister::kVSPosition, R(3)),
            },
            Predicate::kAlways,
            {Alloc(ucode::AllocType::kVsPosition, 0)}},
           {{
                Export(ucode::ExportRegister::kVSInterpolator0, R(2)),
                Export(ucode::ExportRegister::kVSInterpolator2, R(4)),
            },
            Predicate::kAlways,
            {Alloc(ucode::AllocType::kVsInterpolators, 2)}}},
          options)) {
    return;
  }

  GuestState guest;
  guest.shared_memory = AddressMemory(256);
  constexpr uint32_t kBase = 32;
  const float position[] = {1.0f, -2.0f, 0.5f, 1.0f};
  // The vertex 5.
  for (uint32_t i = 0; i < 4; ++i) {
    guest.shared_memory[kBase + 5 * 6 + i] =
        xe::byte_swap(std::bit_cast<uint32_t>(position[i]));
  }
  // X in the lower bits.
  guest.shared_memory[kBase + 5 * 6 + 4] = xe::byte_swap(0x3300FF80u);
  guest.SetVertexFetchConstant(0, kBase, 6 * 16);
  guest.float_constants = {{2.0f, 3.0f, 4.0f, 5.0f},
                           {0.5f, 0.25f, -8.0f, 1.0f}};
  guest.system_constants.ndc_scale[0] = 0.5f;
  guest.system_constants.ndc_scale[1] = -1.0f;
  guest.system_constants.ndc_offset[0] = 0.25f;
  guest.Bind(shader);
  CHECK(shader.SetInputWords(spv::BuiltIn::VertexIndex, {5}));
  if (!RUN(shader)) {
    return;
  }
  // (2.5, -5.75, -6, 6), scaled, with the offset multiplied by W.
  CHECK_WORDS(shader.OutputWords(spv::BuiltIn::Position),
              FloatWords({2.75f, 5.75f, -6.0f, 6.0f}));
  // 0x80 / 255 is 0x3F008081 when rounded to the nearest, but the conversion is
  // truncating.
  CHECK_WORDS(shader.OutputWords(0), {0x3F008080, 0x3F800000, 0, 0x3E4CCCCC});
  CHECK_WORDS(shader.OutputWords(1), FloatWords({3.0f, 0.0f, 1.0f, 0.5f}));
  CHECK(shader.undefined_result_count() == 0);

  // The index is from the base index.
  guest.system_constants.vertex_base_index = 3;
  shader.SetInputWords(spv::BuiltIn::VertexIndex, {2});
  if (RUN(shader)) {
    CHECK_WORDS(shader.OutputWords(spv::BuiltIn::Position),
                FloatWords({2.75f, 5.75f, -6.0f, 6.0f}));
  }
}

// Each product and each sum of a dot product is rounded toward zero, which a
// floor tells from rounding to the nearest: by the host, or in the shader.
void TestDotProductRounding(bool is_host_rounding) {
  using namespace xenos_asm;
  xenos_host::TranslationOptions options;
  options.modification = VertexShaderModification(0b1);
  options.features.rounding_mode_rtz_float32 = is_host_rounding;
  Evaluator shader;
  if (!Translate(
          __LINE__, shader, xenos::ShaderType::kVertex,
          {{{
                Vector(ucode::AluVectorOpcode::kDp4, 1, 0b0001, C(0), C(1)),
                Vector(ucode::AluVectorOpcode::kDp3, 1, 0b0010, C(0), C(1)),
                Vector(ucode::AluVectorOpcode::kDp2Add, 1, 0b0100, C(0), C(1),
                       C(1, kWWWW)),
                Vector(ucode::AluVectorOpcode::kDp4, 1, 0b1000, C(2), C(3)),
                Vector(ucode::AluVectorOpcode::kFloor, 2, 0b1111, R(1), R(1)),
            },
            Predicate::kAlways,
            {}},
           {{
                Export(ucode::ExportRegister::kVSPosition, C(1)),
            },
            Predicate::kAlways,
            {Alloc(ucode::AllocType::kVsPosition, 0)}},
           {{
                Export(ucode::ExportRegister::kVSInterpolator0, R(2)),
            },
            Predicate::kAlways,
            {Alloc(ucode::AllocType::kVsInterpolators, 0)}}},
          options)) {
    return;
  }
  GuestState guest;
  guest.float_constants = {
      // 3 - 2^-25, which is nearer to 3 than to the float before it.
      {3.0f, -0x1p-25f, 0.0f, 0.0f},
      {1.0f, 1.0f, 1.0f, 0.0f},
      // 2 - 2^-45, similarly, from the product.
      {1.0f + 0x1p-23f, 0.0f, 0.0f, 0.0f},
      {2.0f - 0x1p-22f, 0.0f, 0.0f, 0.0f},
  };
  guest.Bind(shader);
  shader.SetInputWords(spv::BuiltIn::VertexIndex, {0});
  if (RUN(shader)) {
    CHECK_WORDS(shader.OutputWords(0), FloatWords({2.0f, 2.0f, 2.0f, 1.0f}));
  }
}

void TestPixelShader() {
  using namespace xenos_asm;
  // oC0 = tfetch2D(r0.xy) * r1 + c0
  xenos_host::TranslationOptions options;
  options.modification = PixelShaderModification(0b11);
  Evaluator shader;
  if (!Translate(__LINE__, shader, xenos::ShaderType::kPixel,
                 {{{
                      TextureFetch(2, 0),
                      Vector(ucode::AluVectorOpcode::kMad, 2, 0b1111, R(2),
                             R(1), C(0)),
                  }},
                  {{Export(ucode::ExportRegister::kPSColor0, R(2))},
                   Predicate::kAlways,
                   {Alloc(ucode::AllocType::kPsColors, 0)}}},
                 options)) {
    return;
  }
  GuestState guest;
  guest.SetTextureFetchConstant(0, Texture2DFetchConstant(64, 32));
  guest.float_constants = {{0.5f, 0.0f, -1.0f, 0.0f}};
  guest.Bind(shader);
  // Position in the lowest pixel of the 2x2 quad for the dithering of
  // alpha-to-coverage, which isn't enabled.
  shader.SetInputFloats(spv::BuiltIn::FragCoord, {0.5f, 0.5f, 0.0f, 1.0f});
  CHECK(shader.SetInputFloats(0, {0.25f, 0.75f, 0.0f, 0.0f}));
  CHECK(shader.SetInputFloats(1, {2.0f, 4.0f, 1.0f, 0.5f}));

  std::vector<ImageAccess> accesses;
  std::vector<std::string> images;
  const auto callback = [&](const ImageAccess& access, uint32_t* texel) {
    accesses.push_back(access);
    images.emplace_back(access.image_name);
    for (uint32_t i = 0; i < 4; ++i) {
      texel[i] = std::bit_cast<uint32_t>(0.25f * float(i + 1));
    }
    return true;
  };
  CHECK(!shader.Run() &&
        shader.error().find("SetImageCallback") != std::string::npos);
  shader.SetImageCallback(callback);
  if (!RUN(shader)) {
    return;
  }
  CHECK_WORDS(shader.OutputWords(0), FloatWords({1.0f, 2.0f, -0.25f, 0.5f}));
  CHECK(!shader.is_discarded());
  // Only the texture with the unsigned components, by its size only as an
  // array.
  CHECK(accesses.size() == 1);
  if (accesses.size() == 1) {
    CHECK(images[0] == "xe_texture0_2d_u");
    CHECK(accesses[0].image_set == Translator::kDescriptorSetTexturesPixel);
    CHECK(accesses[0].dim == spv::Dim::Dim2D && accesses[0].is_arrayed);
    // Nudged to be rounded to the right texel, by a fraction of one.
    CHECK(std::fabs(accesses[0].CoordinateFloat(0) - 0.25f) < 1.0f / 64 / 64);
    CHECK(std::fabs(accesses[0].CoordinateFloat(1) - 0.75f) < 1.0f / 32 / 64);
    CHECK(accesses[0].CoordinateFloat(2) == 0.0f);
  }

  shader.SetImageCallback([](const ImageAccess&, uint32_t*) { return false; });
  CHECK(!shader.Run() &&
        shader.error().find("xe_texture0_2d_u") != std::string::npos);

  // In a quad, with the level of detail from the derivatives: the coordinates
  // of the next pixels are 4 texels to the right and 2 texels down.
  shader.SetImageCallback(callback);
  std::array<Evaluator, 4> pixels = {shader, shader, shader, shader};
  for (uint32_t i = 0; i < 4; ++i) {
    pixels[i].SetInputFloats(0, {0.25f + 0.0625f * float(i & 1),
                                 0.75f + 0.0625f * float(i >> 1), 0.0f, 0.0f});
  }
  accesses.clear();
  const bool has_quad_succeeded = RunQuad(pixels);
  CHECK(has_quad_succeeded);
  if (!has_quad_succeeded) {
    for (const Evaluator& pixel : pixels) {
      std::puts(pixel.error().c_str());
    }
    return;
  }
  CHECK(accesses.size() == 4);
  for (const ImageAccess& access : accesses) {
    CHECK(access.has_gradients);
    CHECK_WORDS(Words({std::bit_cast<uint32_t>(access.gradient_x[0]),
                       std::bit_cast<uint32_t>(access.gradient_x[1]),
                       std::bit_cast<uint32_t>(access.gradient_y[0]),
                       std::bit_cast<uint32_t>(access.gradient_y[1])}),
                FloatWords({0.0625f, 0.0f, 0.0f, 0.0625f}));
  }
}

// What a pixel shader converting the depth to float24 tells the driver.
void TestFloat24SampleShading() {
  using namespace xenos_asm;
  using Modification = xe::gpu::SpirvShaderTranslator::Modification;
  using DepthMode = Modification::DepthStencilMode;
  struct Result {
    bool per_sample = false, depth_less = false, position = false;
  };
  const auto translate = [](DepthMode mode) {
    xenos_host::TranslationOptions options;
    Modification modification(PixelShaderModification(1));
    modification.pixel.depth_stencil_mode = mode;
    options.modification = modification.value;
    const std::vector<uint8_t> spirv = xenos_host::TranslateShader(
        xenos::ShaderType::kPixel,
        Assemble({{{Export(ucode::ExportRegister::kPSColor0, R(0))},
                   Predicate::kAlways,
                   {Alloc(ucode::AllocType::kPsColors, 0)}}}),
        options);
    Check(__LINE__, !spirv.empty(), "Translation has failed");
    std::vector<uint32_t> words(spirv.size() / sizeof(uint32_t));
    std::memcpy(words.data(), spirv.data(), words.size() * sizeof(uint32_t));
    Result result;
    for (size_t i = 5; i < words.size() && words[i] >> 16;
         i += words[i] >> 16) {
      const auto op = spv::Op(words[i] & 0xFFFF);
      result.per_sample |=
          op == spv::Op::OpCapability &&
          spv::Capability(words[i + 1]) == spv::Capability::SampleRateShading;
      result.depth_less |=
          op == spv::Op::OpExecutionMode &&
          spv::ExecutionMode(words[i + 2]) == spv::ExecutionMode::DepthLess;
      result.position |=
          op == spv::Op::OpDecorate &&
          spv::Decoration(words[i + 2]) == spv::Decoration::BuiltIn &&
          spv::BuiltIn(words[i + 3]) == spv::BuiltIn::FragCoord;
    }
    return result;
  };
  // The depth is read from the position whether or not it's per sample, and is
  // never greater than the rasterized one only if it is.
  for (const bool per_sample : {true, false}) {
    for (const bool conservative : {false, true}) {
      cvars::vulkan_float24_ps_sample_shading = per_sample;
      cvars::vulkan_float24_conservative_depth = conservative;
      const Result truncating = translate(DepthMode::kFloat24Truncating);
      CHECK(truncating.per_sample == per_sample);
      CHECK(truncating.depth_less == (per_sample || conservative));
      CHECK(truncating.position);
      const Result rounding = translate(DepthMode::kFloat24Rounding);
      CHECK(rounding.per_sample == per_sample);
      CHECK(!rounding.depth_less);
      CHECK(rounding.position);
    }
  }
  cvars::vulkan_float24_ps_sample_shading = true;
  cvars::vulkan_float24_conservative_depth = false;
  CHECK(!translate(DepthMode::kNoModifiers).per_sample);
}

void TestPixelKill() {
  using namespace xenos_asm;
  // Kills the pixel if r0.x > c0.x.
  for (const bool demote : {false, true}) {
    xenos_host::TranslationOptions options;
    options.features.demote_to_helper_invocation = demote;
    options.modification = PixelShaderModification(0b1);
    Evaluator shader;
    if (!Translate(__LINE__, shader, xenos::ShaderType::kPixel,
                   {{{Vector(ucode::AluVectorOpcode::kKillGt, 1, 0b0001,
                             R(0, kXXXX), C(0, kXXXX))}},
                    {{Export(ucode::ExportRegister::kPSColor0, R(0))},
                     Predicate::kAlways,
                     {Alloc(ucode::AllocType::kPsColors, 0)}}},
                   options)) {
      return;
    }
    GuestState guest;
    guest.float_constants = {{0.5f, 0.0f, 0.0f, 0.0f}};
    guest.Bind(shader);
    shader.SetInputFloats(spv::BuiltIn::FragCoord, {0.5f, 0.5f, 0.0f, 1.0f});
    for (const float x : {0.5f, 0.75f}) {
      shader.SetInputFloats(0, {x, 0.0f, 0.0f, 1.0f});
      if (RUN(shader)) {
        CHECK(shader.is_discarded() == (x > 0.5f));
        CHECK(shader.is_demoted() == (demote && x > 0.5f));
        if (!shader.is_discarded()) {
          CHECK_WORDS(shader.OutputWords(0), FloatWords({x, 0.0f, 0.0f, 1.0f}));
        }
      }
    }
  }
}

// Registers on entry in the data flow cases: small integers, usable as vertex
// indices and different from each other.
constexpr uint32_t kDataflowRegisters = 16;
float EntryValue(uint32_t reg, uint32_t component) {
  return float(1 + (reg * 4 + component) % 13 + reg);
}

struct DataflowRun {
  // After running.
  std::array<Words, kDataflowRegisters> registers;
  // Of the last texture fetch.
  std::array<float, 2> texture_coordinates = {};
};

class DataflowShader {
 public:
  // The fetches of both kinds have the constant 0.
  bool Load(const std::vector<xenos_asm::Exec>& execs, bool is_vertex_fetch) {
    xenos_host::TranslationOptions options;
    options.modification =
        PixelShaderModification((UINT32_C(1) << kDataflowRegisters) - 1);
    if (!Translate(__LINE__, shader_, xenos::ShaderType::kPixel, execs,
                   options)) {
      return false;
    }
    guest_.shared_memory = AddressMemory(1 << 16);
    if (is_vertex_fetch) {
      guest_.SetVertexFetchConstant(0, 64, (1 << 16) - 64);
    } else {
      guest_.SetTextureFetchConstant(0, Texture2DFetchConstant(64, 32));
    }
    // Different in the components, and larger than the registers for the
    // results of subsc to be positive.
    guest_.float_constants.assign(4, {100.0f, 101.0f, 102.0f, 103.0f});
    guest_.Bind(shader_);
    return true;
  }
  // `reg` and `component` have a different value on entry if they are valid.
  bool Run(DataflowRun& run, uint32_t reg = UINT32_MAX,
           uint32_t component = 0) {
    shader_.SetInputFloats(spv::BuiltIn::FragCoord, {0.5f, 0.5f, 0.0f, 1.0f});
    for (uint32_t i = 0; i < kDataflowRegisters; ++i) {
      std::array<float, 4> values;
      for (uint32_t j = 0; j < 4; ++j) {
        values[j] =
            EntryValue(i, j) + (i == reg && j == component ? 20.0f : 0.0f);
      }
      shader_.SetInputFloats(i, {values[0], values[1], values[2], values[3]});
    }
    shader_.SetImageCallback([&](const ImageAccess& access, uint32_t* texel) {
      run.texture_coordinates = {access.CoordinateFloat(0),
                                 access.CoordinateFloat(1)};
      for (uint32_t i = 0; i < 4; ++i) {
        texel[i] = std::bit_cast<uint32_t>(float(7 + i));
      }
      return true;
    });
    if (!RUN(shader_)) {
      return false;
    }
    for (uint32_t i = 0; i < kDataflowRegisters; ++i) {
      run.registers[i] = xenos_host::GuestRegister(shader_, i);
    }
    return true;
  }

 private:
  Evaluator shader_;
  GuestState guest_;
};

// What the static analysis of the data flow promises is what the translated
// shaders do.
void TestDataflowCases() {
  for (const xenos_dataflow::VertexFetchCase& test_case :
       xenos_dataflow::VertexFetchCases()) {
    DataflowShader shader;
    DataflowRun original;
    if (!shader.Load(test_case.execs, true) || !shader.Run(original)) {
      std::printf("In: %s\n", test_case.description);
      return;
    }
    uint32_t written_by_fetches = 0;
    for (const xenos_asm::Exec& exec : test_case.execs) {
      for (const xenos_asm::Instruction& instruction : exec.instructions) {
        if (instruction.is_fetch &&
            (instruction.words[0] & 0x1F) ==
                uint32_t(ucode::FetchOpcode::kVertexFetch)) {
          written_by_fetches |= UINT32_C(1)
                                << ((instruction.words[0] >> 12) & 0x3F);
        }
      }
    }
    for (uint32_t reg = 0; reg < 8; ++reg) {
      for (uint32_t component = 0; component < 4; ++component) {
        DataflowRun changed;
        if (!shader.Run(changed, reg, component)) {
          return;
        }
        // The results are the addresses.
        bool has_address_changed = false;
        for (uint32_t i = 0; i < kDataflowRegisters; ++i) {
          if (written_by_fetches & (UINT32_C(1) << i)) {
            CHECK(original.registers[i].size() == 4);
            has_address_changed |=
                changed.registers[i] != original.registers[i];
          }
        }
        Check(__LINE__,
              has_address_changed ==
                  ((test_case.entry >> (reg * 4 + component) & 1) != 0),
              std::string(test_case.description) + ": r" + std::to_string(reg) +
                  "." + "xyzw"[component]);
      }
    }
  }

  for (const xenos_dataflow::TextureFetchCase& test_case :
       xenos_dataflow::TextureFetchCases()) {
    DataflowShader shader;
    DataflowRun original;
    if (!shader.Load(test_case.execs, false) || !shader.Run(original)) {
      std::printf("In: %s\n", test_case.description);
      return;
    }
    // Axes changing with the position, and with anything else.
    uint32_t position_axes = 0;
    uint32_t other_axes = 0;
    for (uint32_t reg = 0; reg < kDataflowRegisters; ++reg) {
      for (uint32_t component = 0; component < 4; ++component) {
        DataflowRun changed;
        if (!shader.Run(changed, reg, component)) {
          return;
        }
        uint32_t axes = 0;
        for (uint32_t i = 0; i < 2; ++i) {
          axes |= uint32_t(changed.texture_coordinates[i] !=
                           original.texture_coordinates[i])
                  << i;
        }
        (reg == xenos_dataflow::kPositionRegister && component < 2
             ? position_axes
             : other_axes) |= axes;
      }
    }
    // The analysis may leave out the axes with something conditional.
    Check(__LINE__,
          (test_case.axes & position_axes & ~other_axes) == test_case.axes,
          std::string(test_case.description) + ": axes " +
              std::to_string(position_axes) + " from the position, " +
              std::to_string(other_axes) + " from anything else");
  }
}

}  // namespace

int main() {
  TestFloats();
  TestIntegers();
  TestConversionsAndComposites();
  TestGlslFunctions();
  TestRoundingModeIsRestored();
  TestControlFlow();
  TestMemoryLayouts();
  TestSpecializationConstants();
  TestErrors();
  TestInputsAndDerivatives();
  TestVertexShader();
  TestDotProductRounding(true);
  TestDotProductRounding(false);
  TestPixelShader();
  TestFloat24SampleShading();
  TestPixelKill();
  TestDataflowCases();
  if (g_failures) {
    std::printf("v060_spirv_eval_test: %d of %d checks failed\n", g_failures,
                g_checks);
    return 1;
  }
  std::printf("v060_spirv_eval_test: PASS (%d checks)\n", g_checks);
  return 0;
}
