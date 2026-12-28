/**
 * @file        shadergen/hlsl_translator.h
 * @brief       HLSL back end of the shader translator
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 *
 * @remarks     The shape of the emitted code follows XenosRecomp
 *              (hedge-dev and contributors, 2025, MIT license).
 */

#pragma once

#include <cstddef>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/result.h>
#include <rex/types.h>

#include "xenos/shader/shader.h"
#include "shadergen/hlsl_texture_class.h"
#include "shadergen/shader_binding_layout.h"
#include "xenos/shader/shader_container.h"
#include "xenos/shader/translator.h"

namespace rex::gpu {

inline constexpr u32 kHLSLTranslatorRevision = 28;

class HLSLShaderTranslator final : public ShaderTranslator {
 public:
  struct Usage {
    std::map<u32, u32> register_reads;
    bool reads_previous_scalar = false;
    bool rewrites_color = false;

    bool operator==(const Usage& other) const = default;
  };

  struct HLSLSource {
    std::string text;
    u32 vertex_buffer_inputs = 0;
    bool alpha_test_variants = false;
  };

  struct RuleReport {
    std::vector<u32> compare_fetch;
    std::vector<u32> compare_fetch_skipped;
    std::vector<std::set<u32>> literal_rule;
    std::vector<u32> exact_texture;
    std::vector<u32> fetch_constant_texture;
    std::vector<u32> texture_class;
    std::vector<u32> texture_class_without_function;
    std::vector<u32> texture_class_over_limit;
  };

  static constexpr std::string_view kNoAlphaTestDefine = "REX_NO_ALPHA_TEST";

  static constexpr std::string_view kHalfPixelOffset = "g_HalfPixelOffset";

  static constexpr std::string_view kVertexIndexOffset = "g_VertexIndexOffset";

  static constexpr std::string_view kVertexIndexMin = "g_VertexIndexMin";

  static constexpr std::string_view kVertexIndexMax = "g_VertexIndexMax";

  static constexpr std::string_view kPointSize = "g_PointSize";

  static constexpr std::string_view kPointSizeMin = "g_PointSizeMin";

  static constexpr std::string_view kPointSizeMax = "g_PointSizeMax";

  static constexpr std::string_view kVertexBufferHeap = "g_VertexBufferDescriptorHeap";

  static constexpr u32 kMaxCompareTaps = 8;

  static constexpr u32 kMaxTrimRounds = 8;

  class ALUCodeEmitter;

  HLSLShaderTranslator(const xenos::ShaderContainer& container,
                       const xenos::ShaderBindingLayout& layout, const Usage* hints = nullptr,
                       bool omits_late_kills = false, std::set<u32> looped_fetches = {});

  [[nodiscard]] static Result<HLSLSource> Translate(const xenos::ShaderContainer& container,
                                                    const xenos::ShaderBindingLayout& layout,
                                                    RuleReport* report = nullptr);

 protected:
  void StartTranslation() override;
  std::vector<u8> CompleteTranslation() override;
  void EmitTranslationError(const char* message, bool is_fatal = true) override;

  void ProcessLabel(u32 cf_index) override;
  void ProcessControlFlowInstructionBegin(u32 cf_index) override;
  void ProcessControlFlowInstructionEnd(u32 cf_index) override;
  void ProcessExecInstructionBegin(const ParsedExecInstruction& instr) override;
  void ProcessExecInstructionEnd(const ParsedExecInstruction& instr) override;
  void ProcessLoopStartInstruction(const ParsedLoopStartInstruction& instr) override;
  void ProcessLoopEndInstruction(const ParsedLoopEndInstruction& instr) override;
  void ProcessCallInstruction(const ParsedCallInstruction& instr) override;
  void ProcessReturnInstruction(const ParsedReturnInstruction& instr) override;
  void ProcessJumpInstruction(const ParsedJumpInstruction& instr) override;
  void ProcessVertexFetchInstruction(const ParsedVertexFetchInstruction& instr) override;
  void ProcessTextureFetchInstruction(const ParsedTextureFetchInstruction& instr) override;
  void ProcessALUInstruction(const ParsedALUInstruction& instr,
                             u8 memexport_em_potentially_written_before) override;

 private:
  struct FullFetch {
    bool is_bound = false;
    i32 offset = 0;
    u32 dword_count = 0;
    u32 address = 0;
    u32 node = 0;
    bool reads_buffer = false;
    size_t line = 0;
    u32 indent = 0;
    bool is_predicated = false;
    bool predicate_condition = false;
    bool stores_index = false;
  };

  struct ConstantUse {
    const xenos::ShaderConstant* constant = nullptr;
    std::string name;
    bool is_indexed = false;
  };

  struct ExecCondition {
    bool is_bool = false;
    u32 bool_index = 0;
    bool polarity = false;

    bool operator==(const ExecCondition&) const = default;
  };

  struct CompareTap {
    u32 rule = 0;
    u32 index = 0;
    std::string texture;
    ExecCondition condition;
  };

  struct ClassFetch {
    u32 slot = 0;
    std::string resource;
    std::string coordinate;
    std::string gradients;
    std::string quad_gradients;
  };

  struct InputUse {
    const xenos::VertexInputBinding* binding = nullptr;
    std::string name;
  };

  struct SamplerUse {
    std::string name;
    bool dimensions[4] = {};
  };

  struct OutputLine {
    u32 indent = 0;
    std::string text;
  };

  struct CfNode {
    enum class Kind : u8 { kNone, kExec, kJump, kLoopStart, kLoopEnd };
    Kind kind = Kind::kNone;
    bool is_label = false;
    std::vector<OutputLine> lines;
    bool is_end = false;
    size_t end_at = 0;
    u32 end_indent = 0;
    u32 target = 0;
    std::string taken;
    std::string not_taken;
    std::string loop_constant;
    bool is_repeat = false;
    std::string break_condition;
  };

  struct StructurePlan {
    std::map<u32, u32> close_before;
    std::set<u32> else_at;
  };

  void Line(const std::string& text);
  void OpenBlock(const std::string& header);
  void CloseBlock();

  void Refuse(const std::string& feature);
  [[nodiscard]] static std::string ConstantName(std::string_view name, u32 register_index);
  [[nodiscard]] std::string FloatConstantName(const xenos::ShaderConstant& constant) const;
  [[nodiscard]] const xenos::ShaderConstant* FindFloatConstant(u32 register_index) const;
  [[nodiscard]] const xenos::ShaderFloatLiteral* FindFloatLiteral(u32 register_index) const;
  [[nodiscard]] std::string GetSamplerName(u32 fetch_constant);
  [[nodiscard]] std::string GetPredicateTest(bool condition);
  [[nodiscard]] ConstantUse* UseFloatConstant(const xenos::ShaderConstant* constant);
  [[nodiscard]] std::string GetBoolTest(u32 bool_index, bool condition) const;
  [[nodiscard]] std::string GetLoopConstant(u32 loop_index);
  [[nodiscard]] static std::string FormatFloat(f32 value);
  [[nodiscard]] static std::string ReplaceAll(std::string text, std::string_view from,
                                              const std::string& to);

  [[nodiscard]] bool GetOperandBase(const InstructionOperand& operand, std::string& base);
  [[nodiscard]] std::string GetOperand(const InstructionOperand& operand, u32 component_count);
  [[nodiscard]] std::string GetOperandComponent(const InstructionOperand& operand, u32 index);
  [[nodiscard]] bool IsNormalLiteral(const InstructionOperand& operand, u32 component);
  void EmitFastProduct(std::string_view target, std::string_view type, const InstructionOperand& a,
                       const InstructionOperand& b, u32 count, u32 used);
  void NotePreviousScalarRead();
  void StoreResult(const InstructionResult& result, const std::string& value,
                   bool value_is_scalar = false);
  [[nodiscard]] bool GetResultTarget(const InstructionResult& result, std::string& target,
                                     bool& is_scalar);

  void BeginExecPredicate(const ParsedExecInstruction& instr);
  [[nodiscard]] bool Structure(StructurePlan& plan) const;
  [[nodiscard]] std::string RenderStructured(const StructurePlan& plan) const;
  [[nodiscard]] std::string RenderSwitch() const;
  [[nodiscard]] std::vector<std::string> GetEpilogue(u32 indent) const;

  [[nodiscard]] bool HasAlphaTest() const;
  [[nodiscard]] bool DeclaresVertexIndex() const;
  void TrackVertexIndexWrite(const InstructionResult& result);
  void FindLoopedVertexFetches();
  [[nodiscard]] std::string_view GetMissingSharedConstant() const;

  void EmitVectorOperation(const ParsedALUInstruction& instr, std::vector<std::string>& commit);
  void EmitScalarOperation(const ParsedALUInstruction& instr, std::vector<std::string>& commit);
  void EmitEstimate(xenos::ucode::AluScalarOpcode opcode, const std::string& operand);
  void EmitALUInstruction(const ParsedALUInstruction& instr);
  void EmitWithPreviousScalar(const ParsedALUInstruction& instr, bool vector_active);
  void TrackColorExport(const ParsedALUInstruction& instr);
  bool IsColorExported() const;
  void EmitCommit(const std::vector<std::string>& commit);
  [[nodiscard]] std::string GetOperandBits(const InstructionOperand& operand, u32 component_count);
  [[nodiscard]] std::string GetOperandComponentBits(const InstructionOperand& operand, u32 index);
  [[nodiscard]] std::string AddressFrom(const std::string& value, bool add_half,
                                        std::string_view sum_local);
  [[nodiscard]] std::string CompareOperand(const std::string& value) const;
  void AddKill(const char* condition, std::vector<std::string>& lines);

  [[nodiscard]] std::string GetFetchArguments(const ParsedTextureFetchInstruction& instr,
                                              const std::string& fetch,
                                              const std::string& coordinate, bool is_unnormalized,
                                              const std::string& offset, bool has_computed_lod,
                                              const std::string& gradients, bool has_register_lod);
  [[nodiscard]] static bool IsClassFetch(const ParsedTextureFetchInstruction& instr);
  [[nodiscard]] static TextureFetchForm GetClassFetchForm(
      const ParsedTextureFetchInstruction& instr);
  [[nodiscard]] bool AppliesToSlot(std::span<const u64> shaders, std::span<const u32> slots,
                                   u32 slot) const;
  [[nodiscard]] bool IsExactSlot(u32 slot) const;
  void CountExactInstruction(u32 slot);
  [[nodiscard]] bool IsFetchConstantSlot(u32 slot) const;
  void CountFetchConstantInstruction(u32 slot);
  void SelectWeightsSlots();

  struct FastFetchOperands {
    const std::string& fetch;
    const std::string& resource;
    const std::string& sampler;
    const std::string& coordinate;
  };
  [[nodiscard]] std::string GetFastFetch(const ParsedTextureFetchInstruction& instr,
                                         const FastFetchOperands& operands, bool has_computed_lod,
                                         bool has_register_lod, std::string& quad_statement,
                                         bool& reads_fetch);
  void SelectTextureClasses();
  [[nodiscard]] bool HasPredicatedFlow() const;
  [[nodiscard]] u32 GetReadMask(const InstructionResult& result) const;
  [[nodiscard]] std::vector<u32> CountClassFetch(const ParsedTextureFetchInstruction& instr,
                                                 u32 slot);
  [[nodiscard]] u32 AddClassFunction(const TextureClassFunction& function);
  void EmitClassFetch(const ParsedTextureFetchInstruction& instr, const ClassFetch& fetch,
                      std::span<const u32> classes);
  [[nodiscard]] static std::string GetClassTestName(u32 slot, u32 place);
  [[nodiscard]] static std::string GetClassWordName(u32 slot, size_t word);
  [[nodiscard]] static std::string GetClassTextureName(u32 slot);
  [[nodiscard]] std::string GetClassTest(u32 slot, u32 place) const;
  void EmitTextureGradients(const ParsedTextureFetchInstruction& instr);

  std::string GetVertexElementValue(const xenos::VertexInputBinding& binding,
                                    const std::string& input, u32 address,
                                    const ParsedVertexFetchInstruction::Attributes& attributes);
  std::string AddVertexElementFunction(const xenos::VertexInputBinding& binding, u32 address,
                                       i32 exp_adjust);
  std::string AddVertexBufferFunction(const xenos::VertexInputBinding& binding, u32 address);
  void StoreVertexIndex(const ParsedVertexFetchInstruction& instr);
  void ForgetCompareTaps(u32 register_index, u32 component_mask);
  void ForgetAllCompareTaps();
  void ForgetWrittenCompareTaps(const ParsedALUInstruction& instr);
  [[nodiscard]] bool TryEmitCompareFetch(const ParsedALUInstruction& instr);
  [[nodiscard]] std::string GetCompareCenter(const CompareTap& tap) const;

  void BeginInstructionPredicate(bool is_predicated, bool condition);
  void EndInstructionPredicate(bool is_predicated);

  [[nodiscard]] u32 GetLiveMask(const InstructionResult& result) const;
  [[nodiscard]] bool GetLiteralComponent(u32 register_index, u32 component, f32& value) const;
  [[nodiscard]] std::string FormatLiteralComponent(const InstructionOperand& operand, u32 component,
                                                   bool& folded);
  [[nodiscard]] std::string WithModifiers(std::string expression,
                                          const InstructionOperand& operand) const;
  [[nodiscard]] std::string RewriteLiteral(u32 register_index, u32 component, u32 bits);

  [[nodiscard]] std::string BuildFile();

  const xenos::ShaderContainer& container_;
  const xenos::ShaderBindingLayout& layout_;
  bool is_pixel_ = false;
  bool is_exact_ = false;
  bool declares_precise_floats_ = false;
  u64 hash_ = 0;

  std::string body_;
  std::vector<CfNode> nodes_;
  u32 indent_ = 0;
  bool label_pending_ = false;
  bool declare_loop_state_ = false;
  bool refused_ = false;
  std::string refusal_;

  u32 instruction_address_ = 0;

  std::map<u32, ConstantUse> constants_used_;
  std::set<u32> raw_constants_used_;
  std::set<u32> literal_registers_used_;
  std::map<u32, SamplerUse> samplers_used_;
  std::map<u32, InputUse> inputs_used_;
  std::string vertex_functions_;
  std::string vertex_buffer_functions_;
  u32 vertex_buffer_inputs_ = 0;
  bool reads_vertex_buffers_ = false;
  std::set<u32> vertex_index_locals_;
  std::set<u32> looped_fetches_;
  std::set<u32> found_looped_fetches_;
  std::set<u32> loop_constants_used_;
  std::map<u32, CompareTap> compare_taps_;
  std::vector<CompareTap> compare_kernel_;
  std::vector<u32> compare_tap_counts_;
  ExecCondition exec_condition_;
  bool exec_is_predicated_ = false;
  std::vector<bool> literal_rule_active_;
  std::vector<bool> compare_rule_active_;
  std::map<u32, std::vector<u32>> slot_classes_;
  std::set<std::pair<u32, u32>> class_tests_;
  std::map<u32, std::string> class_resources_;
  std::vector<TextureClassFunction> class_functions_;
  bool has_predicated_flow_ = false;
  bool uses_register_lod_ = false;
  bool uses_register_gradients_ = false;
  bool uses_texture_functions_ = false;
  bool reads_loop_address_ = false;
  bool reads_constant_file_ = false;
  bool uses_exact_textures_ = false;
  bool reads_texture_fetch_constants_ = false;
  std::set<u32> weights_slots_;
  bool has_vertex_fetch_ = false;
  bool vertex_index_written_ = false;
  FullFetch full_fetch_;
  std::map<u32, u32> input_fetch_nodes_;
  std::set<u32> vertex_index_write_nodes_;
  bool kills_pixel_ = false;
  const Usage* hints_ = nullptr;
  bool omits_late_kills_ = false;
  Usage usage_;
  RuleReport report_;
  std::set<u32> registers_used_;
  bool uses_predicate_ = false;
  bool uses_address_ = false;
  bool uses_previous_scalar_ = false;
  bool writes_point_size_ = false;
  bool writes_depth_ = false;
  u32 color_outputs_ = 0;
  u32 exported_color_mask_ = 0;
  u32 exec_color_mask_ = 0;
};

}  // namespace rex::gpu
