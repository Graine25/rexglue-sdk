/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <rex/utility.h>
#include <rex/xenos/ucode.h>
#include <rex/xenos/register.h>
#include <rex/xenos/fetch.h>
#include <rex/xenos/format.h>
#include <rex/xenos/state.h>
#include <rex/bit.h>
#include <rex/string/text.h>
#include <rex/types.h>

namespace rex::gpu {

inline constexpr u32 kTranscendentalMantissaBits = 21;

enum class InstructionStorageTarget : u8 {
  kNone,
  kRegister,
  kInterpolator,
  kPosition,
  kPointSizeEdgeFlagKillVertex,
  kExportAddress,
  kExportData,
  kColor,
  kDepth,
};

constexpr u32 GetInstructionStorageTargetUsedComponentCount(InstructionStorageTarget target) {
  switch (target) {
    case InstructionStorageTarget::kNone:
      return 0;
    case InstructionStorageTarget::kPointSizeEdgeFlagKillVertex:
      return 3;
    case InstructionStorageTarget::kDepth:
      return 1;
    default:
      return 4;
  }
}

enum class InstructionStorageAddressingMode : u8 {
  kAbsolute,
  kAddressRegisterRelative,
  kLoopRelative,
};

enum class SwizzleSource : u8 {
  kX,
  kY,
  kZ,
  kW,
  k0,
  k1,
};

constexpr SwizzleSource GetSwizzleFromComponentIndex(u32 i) {
  return static_cast<SwizzleSource>(i);
}
constexpr SwizzleSource GetSwizzledALUSourceComponent(u32 swizzle, u32 component_index) {
  return GetSwizzleFromComponentIndex(
      xenos::ucode::AluInstruction::GetSwizzledComponentIndex(swizzle, component_index));
}
inline char GetCharForSwizzle(SwizzleSource swizzle_source) {
  const static char kChars[] = {'x', 'y', 'z', 'w', '0', '1'};
  return kChars[static_cast<u32>(swizzle_source)];
}

struct InstructionResult {
  InstructionStorageTarget storage_target = InstructionStorageTarget::kNone;
  u32 storage_index = 0;
  InstructionStorageAddressingMode storage_addressing_mode =
      InstructionStorageAddressingMode::kAbsolute;
  bool is_clamped = false;
  u32 original_write_mask = 0b0000;
  SwizzleSource components[4] = {SwizzleSource::kX, SwizzleSource::kY, SwizzleSource::kZ,
                                 SwizzleSource::kW};
  u32 GetUsedWriteMask() const {
    u32 target_component_count = GetInstructionStorageTargetUsedComponentCount(storage_target);
    return original_write_mask & ((1 << target_component_count) - 1);
  }
  bool IsStandardSwizzle() const {
    return (GetUsedWriteMask() == 0b1111) && components[0] == SwizzleSource::kX &&
           components[1] == SwizzleSource::kY && components[2] == SwizzleSource::kZ &&
           components[3] == SwizzleSource::kW;
  }
  u32 GetUsedResultComponents() const {
    u32 used_write_mask = GetUsedWriteMask();
    u32 used_components = 0b0000;
    for (u32 i = 0; i < 4; ++i) {
      if ((used_write_mask & (1 << i)) && components[i] >= SwizzleSource::kX &&
          components[i] <= SwizzleSource::kW) {
        used_components |=
            1 << (static_cast<u32>(components[i]) - std::to_underlying(SwizzleSource::kX));
      }
    }
    return used_components;
  }
  u32 GetUsedConstantComponents(u32& constant_values_out) const {
    u32 constant_components = 0;
    u32 constant_values = 0;
    u32 used_write_mask = GetUsedWriteMask();
    for (u32 i = 0; i < 4; ++i) {
      if (!(used_write_mask & (1 << i))) {
        continue;
      }
      SwizzleSource component = components[i];
      if (component >= SwizzleSource::kX && component <= SwizzleSource::kW) {
        continue;
      }
      constant_components |= 1 << i;
      if (component == SwizzleSource::k1) {
        constant_values |= 1 << i;
      }
    }
    constant_values_out = constant_values;
    return constant_components;
  }
};

enum class InstructionStorageSource : u8 {
  kRegister,
  kConstantFloat,
  kVertexFetchConstant,
  kTextureFetchConstant,
};

struct InstructionOperand {
  InstructionStorageSource storage_source = InstructionStorageSource::kRegister;
  u32 storage_index = 0;
  InstructionStorageAddressingMode storage_addressing_mode =
      InstructionStorageAddressingMode::kAbsolute;
  bool is_negated = false;
  bool is_absolute_value = false;
  u32 component_count = 4;
  SwizzleSource components[4] = {SwizzleSource::kX, SwizzleSource::kY, SwizzleSource::kZ,
                                 SwizzleSource::kW};
  SwizzleSource GetComponent(u32 index) const {
    return components[std::min(index, component_count - 1)];
  }
  bool IsStandardSwizzle() const {
    if (component_count != 4) {
      return false;
    }
    return components[0] == SwizzleSource::kX && components[1] == SwizzleSource::kY &&
           components[2] == SwizzleSource::kZ && components[3] == SwizzleSource::kW;
  }

  u32 GetIdenticalComponents(const InstructionOperand& other) const {
    if (storage_source != other.storage_source || storage_index != other.storage_index ||
        storage_addressing_mode != other.storage_addressing_mode ||
        is_negated != other.is_negated || is_absolute_value != other.is_absolute_value) {
      return 0;
    }
    u32 identical_components = 0;
    for (u32 i = 0; i < 4; ++i) {
      identical_components |= static_cast<u32>(GetComponent(i) == other.GetComponent(i)) << i;
    }
    return identical_components;
  }
};

struct ParsedExecInstruction {
  u32 dword_index = 0;

  xenos::ucode::ControlFlowOpcode opcode;
  const char* opcode_name = nullptr;

  u32 instruction_address = 0;
  u32 instruction_count = 0;

  enum class Type : u8 {
    kUnconditional,
    kConditional,
    kPredicated,
  };
  Type type = Type::kUnconditional;
  u32 bool_constant_index = 0;
  bool condition = false;

  bool is_end = false;
  bool is_predicate_clean = true;
  bool is_yield = false;

  u32 sequence = 0;

  void Disassemble(string::StringBuffer* out) const;
};

struct ParsedLoopStartInstruction {
  u32 dword_index = 0;

  u32 loop_constant_index = 0;
  bool is_repeat = false;

  u32 loop_skip_address = 0;

  void Disassemble(string::StringBuffer* out) const;
};

struct ParsedLoopEndInstruction {
  u32 dword_index = 0;

  bool is_predicated_break = false;
  bool predicate_condition = false;

  u32 loop_constant_index = 0;

  u32 loop_body_address = 0;

  void Disassemble(string::StringBuffer* out) const;
};

struct ParsedCallInstruction {
  u32 dword_index = 0;

  u32 target_address = 0;

  enum class Type : u8 {
    kUnconditional,
    kConditional,
    kPredicated,
  };
  Type type = Type::kUnconditional;
  u32 bool_constant_index = 0;
  bool condition = false;

  void Disassemble(string::StringBuffer* out) const;
};

struct ParsedReturnInstruction {
  u32 dword_index = 0;

  void Disassemble(string::StringBuffer* out) const;
};

struct ParsedJumpInstruction {
  u32 dword_index = 0;

  u32 target_address = 0;

  enum class Type : u8 {
    kUnconditional,
    kConditional,
    kPredicated,
  };
  Type type = Type::kUnconditional;
  u32 bool_constant_index = 0;
  bool condition = false;

  void Disassemble(string::StringBuffer* out) const;
};

struct ParsedAllocInstruction {
  u32 dword_index = 0;

  xenos::ucode::AllocType type = xenos::ucode::AllocType::kNone;
  int count = 0;

  bool is_vertex_shader = false;

  void Disassemble(string::StringBuffer* out) const;
};

struct ParsedVertexFetchInstruction {
  xenos::ucode::FetchOpcode opcode;
  const char* opcode_name = nullptr;

  bool is_mini_fetch = false;

  bool is_predicated = false;
  bool predicate_condition = false;

  InstructionResult result;

  size_t operand_count = 0;
  InstructionOperand operands[2];

  struct Attributes {
    xenos::VertexFormat data_format = xenos::VertexFormat::kUndefined;
    bool has_data_format = false;
    i32 offset = 0;
    u32 stride = 0;
    i32 exp_adjust = 0;
    u32 prefetch_count = 0;
    xenos::SignedRepeatingFractionMode signed_rf_mode =
        xenos::SignedRepeatingFractionMode::kZeroClampMinusOne;
    bool is_index_rounded = false;
    bool is_signed = false;
    bool is_integer = false;
  };
  Attributes attributes;

  void Disassemble(string::StringBuffer* out) const;
};

struct ParsedTextureFetchInstruction {
  xenos::ucode::FetchOpcode opcode;
  const char* opcode_name = nullptr;
  xenos::FetchOpDimension dimension = xenos::FetchOpDimension::k1D;

  bool is_predicated = false;
  bool predicate_condition = false;

  bool HasResult() const { return result.storage_target != InstructionStorageTarget::kNone; }
  InstructionResult result;

  size_t operand_count = 0;
  InstructionOperand operands[2];

  struct Attributes {
    bool fetch_valid_only = true;
    bool unnormalized_coordinates = false;
    xenos::TextureFilter mag_filter = xenos::TextureFilter::kUseFetchConst;
    xenos::TextureFilter min_filter = xenos::TextureFilter::kUseFetchConst;
    xenos::TextureFilter mip_filter = xenos::TextureFilter::kUseFetchConst;
    xenos::AnisoFilter aniso_filter = xenos::AnisoFilter::kUseFetchConst;
    xenos::TextureFilter vol_mag_filter = xenos::TextureFilter::kUseFetchConst;
    xenos::TextureFilter vol_min_filter = xenos::TextureFilter::kUseFetchConst;
    bool use_computed_lod = true;
    bool use_register_lod = false;
    bool use_register_gradients = false;
    f32 lod_bias = 0.0f;
    f32 offset_x = 0.0f;
    f32 offset_y = 0.0f;
    f32 offset_z = 0.0f;
  };
  Attributes attributes;

  u32 GetNonZeroResultComponents() const;

  bool IsVolumeFilterAlwaysLinear() const {
    return attributes.vol_mag_filter == xenos::TextureFilter::kLinear &&
           attributes.vol_min_filter == xenos::TextureFilter::kLinear;
  }
  bool IsVolumeFilterAlwaysPoint() const {
    return attributes.vol_mag_filter == xenos::TextureFilter::kPoint &&
           attributes.vol_min_filter == xenos::TextureFilter::kPoint;
  }

  bool IsPointSamplingPossible(bool use_computed_lod) const {
    return attributes.mag_filter != xenos::TextureFilter::kLinear &&
           attributes.min_filter != xenos::TextureFilter::kLinear &&
           attributes.mip_filter != xenos::TextureFilter::kLinear &&
           (!use_computed_lod || attributes.aniso_filter == xenos::AnisoFilter::kDisabled ||
            attributes.aniso_filter == xenos::AnisoFilter::kUseFetchConst);
  }

  bool IsFilteringForced(bool use_computed_lod) const {
    return !IsPointSamplingPossible(use_computed_lod) ||
           (dimension == xenos::FetchOpDimension::k3DOrStacked &&
            (attributes.vol_mag_filter == xenos::TextureFilter::kLinear ||
             attributes.vol_min_filter == xenos::TextureFilter::kLinear));
  }

  bool HasFaceOffset() const {
    return opcode == xenos::ucode::FetchOpcode::kTextureFetch &&
           dimension == xenos::FetchOpDimension::kCube &&
           (attributes.offset_x != 0.0f || attributes.offset_y != 0.0f);
  }

  xenos::TextureFilter GetWeightFilter(u32 axis) const {
    return axis == 2 ? attributes.vol_mag_filter : attributes.mag_filter;
  }
  bool IsWeightAlwaysZero(u32 axis) const {
    const xenos::TextureFilter filter = GetWeightFilter(axis);
    return filter != xenos::TextureFilter::kLinear &&
           filter != xenos::TextureFilter::kUseFetchConst;
  }
  std::array<u32, 3> GetWeightOffsets(u32 axes) const {
    const f32 offsets[] = {attributes.offset_x, attributes.offset_y, attributes.offset_z};
    std::array<u32, 3> weight_offsets = {};
    for (u32 axis = 0; axis < 3; ++axis) {
      if ((axes >> axis) & 1) {
        weight_offsets[axis] = static_cast<u32>(static_cast<i32>(offsets[axis] * 64.0f));
      }
    }
    return weight_offsets;
  }

  void Disassemble(string::StringBuffer* out) const;
};

struct ParsedALUInstruction {
  xenos::ucode::AluVectorOpcode vector_opcode = xenos::ucode::AluVectorOpcode::kAdd;
  xenos::ucode::AluScalarOpcode scalar_opcode = xenos::ucode::AluScalarOpcode::kAdds;
  const char* vector_opcode_name = nullptr;
  const char* scalar_opcode_name = nullptr;

  bool is_predicated = false;
  bool predicate_condition = false;

  InstructionResult vector_and_constant_result;
  InstructionResult scalar_result;

  u32 first_write_components = 0b0000;

  u32 vector_operand_count = 0;
  InstructionOperand vector_operands[3];
  u32 scalar_operand_count = 0;
  InstructionOperand scalar_operands[2];

  bool IsVectorOpDefaultNop() const;
  bool IsScalarOpDefaultNop() const;

  void AddFirstWriteComponents();

  bool IsNop() const;

  bool ScalarNeedsPreviousAddressRegister() const;

  bool BothOperationsWritePredicate() const;

  void SelectScalarOperands(xenos::ShaderType shader_type);

  u32 GetMemExportStreamConstant() const;

  void Disassemble(string::StringBuffer* out) const;
};

void ParseControlFlowExec(const xenos::ucode::ControlFlowExecInstruction& cf, u32 cf_index,
                          ParsedExecInstruction& instr);
void ParseControlFlowCondExec(const xenos::ucode::ControlFlowCondExecInstruction& cf, u32 cf_index,
                              ParsedExecInstruction& instr);
void ParseControlFlowCondExecPred(const xenos::ucode::ControlFlowCondExecPredInstruction& cf,
                                  u32 cf_index, ParsedExecInstruction& instr);
void ParseControlFlowLoopStart(const xenos::ucode::ControlFlowLoopStartInstruction& cf,
                               u32 cf_index, ParsedLoopStartInstruction& instr);
void ParseControlFlowLoopEnd(const xenos::ucode::ControlFlowLoopEndInstruction& cf, u32 cf_index,
                             ParsedLoopEndInstruction& instr);
void ParseControlFlowCondCall(const xenos::ucode::ControlFlowCondCallInstruction& cf, u32 cf_index,
                              ParsedCallInstruction& instr);
void ParseControlFlowReturn(const xenos::ucode::ControlFlowReturnInstruction& cf, u32 cf_index,
                            ParsedReturnInstruction& instr);
void ParseControlFlowCondJmp(const xenos::ucode::ControlFlowCondJmpInstruction& cf, u32 cf_index,
                             ParsedJumpInstruction& instr);
void ParseControlFlowAlloc(const xenos::ucode::ControlFlowAllocInstruction& cf, u32 cf_index,
                           bool is_vertex_shader, ParsedAllocInstruction& instr);

bool ParseVertexFetchInstruction(const xenos::ucode::VertexFetchInstruction& op,
                                 const xenos::ucode::VertexFetchInstruction& previous_full_op,
                                 ParsedVertexFetchInstruction& instr);
bool ParseTextureFetchInstruction(const xenos::ucode::TextureFetchInstruction& op,
                                  ParsedTextureFetchInstruction& instr);
void ParseAluInstruction(const xenos::ucode::AluInstruction& op, xenos::ShaderType shader_type,
                         ParsedALUInstruction& instr);

class Shader : public rex::NonCopyable {
 public:
  // NOLINTNEXTLINE(performance-enum-size): packed key bit field, MSVC packs per type
  enum class HostVertexShaderType : u32 {
    kVertex,

    kDomainStart,
    kLineDomainCPIndexed = kDomainStart,
    kLineDomainPatchIndexed,
    kTriangleDomainCPIndexed,
    kTriangleDomainPatchIndexed,
    kQuadDomainCPIndexed,
    kQuadDomainPatchIndexed,
    kDomainEnd,

    kMemExportCompute,

    kPointListAsTriangleStrip,
    kRectangleListAsTriangleStrip,
  };
  static constexpr u32 kHostVertexShaderTypeBitCount = 4;

  static constexpr bool IsHostVertexShaderTypeDomain(HostVertexShaderType host_vertex_shader_type) {
    return host_vertex_shader_type >= HostVertexShaderType::kDomainStart &&
           host_vertex_shader_type < HostVertexShaderType::kDomainEnd;
  }

  struct Error {
    bool is_fatal = false;
    std::string message;
  };

  struct VertexBinding {
    struct Attribute {
      ParsedVertexFetchInstruction fetch_instr;
    };

    int binding_index;
    u32 fetch_constant;
    u32 stride_words;
    std::vector<Attribute> attributes;
  };

  struct TextureBinding {
    size_t binding_index;
    u32 fetch_constant;
    ParsedTextureFetchInstruction fetch_instr;
  };

  struct ConstantRegisterMap {
    u64 float_bitmap[256 / 64];
    u32 loop_bitmap;
    u32 bool_bitmap[256 / 32];
    u32 vertex_fetch_bitmap[96 / 32];

    u32 float_count;

    bool float_dynamic_addressing;

    static constexpr u32 kOutOfRangeFloatConstant = 256;

    static constexpr bool HasOutOfRangeFloatConstant(const u64 (&float_bitmap)[4]) {
      return (float_bitmap[0] & float_bitmap[1] & float_bitmap[2] & float_bitmap[3]) == UINT64_MAX;
    }

    u32 GetPackedFloatConstantIndex(u32 float_constant) const {
      if (float_constant >= 256) {
        return UINT32_MAX;
      }
      if (float_dynamic_addressing) {
        return float_constant;
      }
      u32 block_index = float_constant / 64;
      u32 bit_index = float_constant % 64;
      if (!(float_bitmap[block_index] & (static_cast<u64>(1) << bit_index))) {
        return UINT32_MAX;
      }
      u32 offset = 0;
      for (u32 i = 0; i < block_index; ++i) {
        offset += rex::BitCount(float_bitmap[i]);
      }
      return offset +
             rex::BitCount(float_bitmap[block_index] & ((static_cast<u64>(1) << bit_index) - 1));
    }
  };

  struct ControlFlowMemExportState {
    u8 em_potentially_written_before = 0;
    u8 em_potentially_written_by_exec = 0;
  };

  class Translation {
   public:
    Translation(Shader& shader, u64 modification) : shader_(shader), modification_(modification) {}
    virtual ~Translation() {}

    Shader& GetShader() const { return shader_; }

    u64 GetModification() const { return modification_; }

    bool IsValid() const { return is_valid_; }

    bool IsTranslated() const { return is_translated_.load(std::memory_order_acquire); }

    void MarkTranslated() { is_translated_.store(true, std::memory_order_release); }

    const std::vector<Error>& GetErrors() const { return errors_; }

    const std::vector<u8>& GetTranslatedBinary() const { return translated_binary_; }

    void SetHostDisassembly(std::string disassembly) { host_disassembly_ = std::move(disassembly); }

    std::pair<std::filesystem::path, std::filesystem::path> DumpTranslation(
        const std::filesystem::path& base_path, const char* path_prefix) const;

   protected:
    void Invalidate() { is_valid_ = false; }

   private:
    friend class Shader;
    friend class ShaderTranslator;

    Shader& shader_;
    u64 modification_;

    bool is_valid_ = false;
    std::atomic<bool> is_translated_{false};
    std::vector<Error> errors_;
    std::vector<u8> translated_binary_;
    std::string host_disassembly_;
  };

  Shader(xenos::ShaderType shader_type, u64 ucode_data_hash, const u32* ucode_dwords,
         size_t ucode_dword_count, std::endian ucode_source_endian = std::endian::big);
  virtual ~Shader();

  xenos::ShaderType GetType() const { return shader_type_; }

  const std::vector<u32>& GetUcodeData() const { return ucode_dwords_; }
  u64 GetUcodeDataHash() const { return ucode_data_hash_; }
  const u32* GetUcodeDwords() const { return ucode_dwords_.data(); }
  size_t GetUcodeDwordCount() const { return ucode_dwords_.size(); }

  bool IsUcodeAnalyzed() const { return is_ucode_analyzed_; }
  bool IsUcodeValid() const { return is_ucode_valid_; }
  void AnalyzeUcode(string::StringBuffer& ucode_disasm_buffer, const std::string& dump_path);
  void AnalyzeUcode(string::StringBuffer& ucode_disasm_buffer, const std::string& dump_path,
                    bool disassemble);

  const std::string& GetUcodeDisassembly() const { return ucode_disassembly_; }

  const std::vector<TextureBinding>& GetTextureBindings() const { return texture_bindings_; }

  const std::array<u32, 4>& GetTextureMasksByDimension() const {
    return texture_masks_by_dimension_;
  }

  const ConstantRegisterMap& GetConstantRegisterMap() const { return constant_register_map_; }

  const std::vector<ControlFlowMemExportState>& GetControlFlowMemExportState() const {
    return cf_memexport_info_;
  }

  u8 GetMemExportEMWritten() const { return memexport_em_written_; }
  u8 GetMemExportEMPotentiallyWrittenBeforeEnd() const {
    return memexport_em_potentially_written_before_end_;
  }

  const std::set<u32>& GetMemExportStreamConstants() const { return memexport_stream_constants_; }
  bool HasUnknownMemExportStream() const { return memexport_stream_unknown_; }
  const std::map<u32, u32>& GetMemExportMultiplierConstants() const {
    return memexport_multiplier_constants_;
  }
  bool HasUnknownMemExportMultiplier() const { return memexport_multiplier_unknown_; }

  const std::set<u32>& GetLabelAddresses() const { return label_addresses_; }
  bool UsesSubroutines() const { return uses_subroutines_; }

  u32 GetCFPairIndexBound() const { return cf_pair_index_bound_; }

  u32 GetRegisterStaticAddressBound() const { return register_static_address_bound_; }

  bool HasRegisterDynamicAddressing() const { return uses_register_dynamic_addressing_; }

  u32 GetDynamicAddressableRegisterCount(u32 program_cntl_num_reg) const {
    if (!HasRegisterDynamicAddressing()) {
      return 0;
    }
    return std::max(program_cntl_num_reg + static_cast<u32>(1), GetRegisterStaticAddressBound());
  }

  bool DoesKillPixels() const { return kills_pixels_; }

  bool HasTextureFetchInstructionResults() const { return uses_texture_fetch_instruction_results_; }

  u32 GetWritesInterpolators() const { return writes_interpolators_; }

  u32 GetWritesPointSizeEdgeFlagKillVertex() const {
    return writes_point_size_edge_flag_kill_vertex_;
  }

  u32 GetInterpolatorInputMask(xenos::reg::SQ_PROGRAM_CNTL sq_program_cntl,
                               xenos::reg::SQ_CONTEXT_MISC sq_context_misc,
                               u32& param_gen_pos_out) const;

  bool IsDepthWritten() const { return writes_depth_; }

  bool IsImplicitEarlyZWriteAllowed() const {
    return !DoesKillPixels() && !IsDepthWritten() && !GetMemExportEMWritten();
  }

  u32 GetWritesColorTargets() const { return writes_color_targets_; }
  bool IsColorTargetWritten(u32 i) const {
    return (GetWritesColorTargets() & (static_cast<u32>(1) << i)) != 0;
  }

  const std::unordered_map<u64, std::unique_ptr<Translation>>& GetTranslations() const {
    return translations_;
  }
  Translation* GetTranslation(u64 modification) const {
    auto it = translations_.find(modification);
    if (it != translations_.cend()) {
      return it->second.get();
    }
    return nullptr;
  }
  Translation* GetOrCreateTranslation(u64 modification, bool* is_new = nullptr);
  void DestroyTranslation(u64 modification);

  u32 GetUcodeStorageIndex() const { return ucode_storage_index_; }
  void SetUcodeStorageIndex(u32 storage_index) { ucode_storage_index_ = storage_index; }

  std::pair<std::filesystem::path, std::filesystem::path> DumpUcode(
      const std::filesystem::path& base_path) const;

 protected:
  friend class ShaderTranslator;

  virtual std::unique_ptr<Translation> CreateTranslationInstance(u64 modification);

  xenos::ShaderType shader_type_;
  std::vector<u32> ucode_dwords_;
  u64 ucode_data_hash_;

  bool is_ucode_analyzed_ = false;
  bool is_ucode_valid_ = true;

  std::string ucode_disassembly_;
  std::vector<VertexBinding> vertex_bindings_;
  std::vector<TextureBinding> texture_bindings_;
  std::array<u32, 4> texture_masks_by_dimension_ = {};
  ConstantRegisterMap constant_register_map_ = {};
  std::set<u32> label_addresses_;
  bool uses_subroutines_ = false;
  u32 cf_pair_index_bound_ = 0;
  u32 register_static_address_bound_ = 0;
  u32 writes_interpolators_ = 0;
  u32 writes_point_size_edge_flag_kill_vertex_ = 0;
  u32 writes_color_targets_ = 0b0000;
  bool uses_register_dynamic_addressing_ = false;
  bool kills_pixels_ = false;
  bool uses_texture_fetch_instruction_results_ = false;
  bool writes_depth_ = false;

  std::vector<ControlFlowMemExportState> cf_memexport_info_;
  u8 memexport_em_written_ = 0;
  u8 memexport_em_potentially_written_before_end_ = 0;
  std::set<u32> memexport_stream_constants_;
  bool memexport_stream_unknown_ = false;
  std::map<u32, u32> memexport_multiplier_constants_;
  bool memexport_multiplier_unknown_ = false;

  std::unordered_map<u64, std::unique_ptr<Translation>> translations_;

  u32 ucode_storage_index_ = UINT32_MAX;

 private:
  bool AreExecsInUcode() const;
  void GatherExecInformation(const ParsedExecInstruction& instr,
                             xenos::ucode::VertexFetchInstruction& previous_vfetch_full,
                             u32& unique_texture_bindings, string::StringBuffer* ucode_disasm);
  void GatherVertexFetchInformation(const xenos::ucode::VertexFetchInstruction& op,
                                    xenos::ucode::VertexFetchInstruction& previous_vfetch_full,
                                    string::StringBuffer* ucode_disasm);
  void GatherTextureFetchInformation(const xenos::ucode::TextureFetchInstruction& op,
                                     u32& unique_texture_bindings,
                                     string::StringBuffer* ucode_disasm);
  void GatherALUInstructionInformation(const xenos::ucode::AluInstruction& op, u32 exec_cf_index,
                                       string::StringBuffer* ucode_disasm);
  void GatherOperandInformation(const InstructionOperand& operand);
  void GatherFetchResultInformation(const InstructionResult& result);
  void GatherAluResultInformation(const InstructionResult& result, u32 exec_cf_index);
};

}  // namespace rex::gpu
