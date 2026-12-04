/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2015 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include "gpu/xenos/pipeline/shader/translator.h"

#include <cstdarg>

#include <rex/logging/log_category.h>
#include <algorithm>
#include <cstring>
#include <set>
#include <string>
#include <utility>
#include <rex/assert.h>
#include <rex/bit.h>

namespace rex::gpu {

using namespace xenos::ucode;

// The Xbox 360 GPU is effectively an Adreno A200:
// https://github.com/freedreno/freedreno/wiki/A2XX-Shader-Instruction-Set-Architecture
//
// A lot of this information is derived from the freedreno drivers, AMD's
// documentation, publicly available Xbox presentations (from GDC/etc), and
// other reverse engineering.
//
// Naming has been matched as closely as possible to the real thing by using the
// publicly available XNA Game Studio shader assembler.
// You can find a tool for exploring this under tools/shader-playground/,
// allowing interative assembling/disassembling of shader code.
//
// Though the 360's GPU is similar to the Adreno r200, the microcode format is
// slightly different. Though this is a great guide it cannot be assumed it
// matches the 360 in all areas:
// https://github.com/freedreno/freedreno/blob/master/util/disasm-a2xx.c
//
// Lots of naming comes from the disassembly spit out by the XNA GS compiler
// and dumps of d3dcompiler and games: https://pastebin.com/i4kAv7bB

void Shader::AnalyzeUcode(string::StringBuffer& ucode_disasm_buffer, const std::string& dump_path) {
  if (is_ucode_analyzed_) {
    return;
  }

  // Control flow instructions come paired in blocks of 3 dwords and all are
  // listed at the top of the ucode.
  // Each control flow instruction is executed sequentially until the final
  // ending instruction.
  // Gather the upper bound of the control flow instructions, and label
  // addresses, which are needed for disassembly.
  cf_pair_index_bound_ = u32(ucode_dwords_.size() / 3);
  // Jumps back (source, target) for finding what may reenter a label.
  std::vector<std::pair<u32, u32>> backward_jumps;
  for (u32 i = 0; i < cf_pair_index_bound_; ++i) {
    ControlFlowInstruction cf_ab[2];
    UnpackControlFlowInstructions(ucode_dwords_.data() + i * 3, cf_ab);
    for (u32 j = 0; j < 2; ++j) {
      // Guess how long the control flow program is by scanning for the first
      // kExec-ish and instruction and using its address as the upper bound.
      // This is what freedreno does.
      const ControlFlowInstruction& cf = cf_ab[j];
      if (IsControlFlowOpcodeExec(cf.GetOpcode())) {
        cf_pair_index_bound_ = std::min(cf_pair_index_bound_, cf.exec.GetAddress());
      }
      switch (cf.GetOpcode()) {
        case ControlFlowOpcode::kCondCall:
          label_addresses_.insert(cf.cond_call.GetAddress());
          // The instruction after the call is the subroutine return point, so
          // it must be a label that ret can jump back to.
          label_addresses_.insert(i * 2 + j + 1);
          uses_subroutine_calls_ = true;
          break;
        case ControlFlowOpcode::kCondJmp:
          label_addresses_.insert(cf.cond_jmp.GetAddress());
          if (cf.cond_jmp.GetAddress() <= i * 2 + j) {
            backward_jumps.emplace_back(i * 2 + j, cf.cond_jmp.GetAddress());
          }
          break;
        case ControlFlowOpcode::kLoopStart:
          label_addresses_.insert(cf.loop_start.GetAddress());
          break;
        case ControlFlowOpcode::kLoopEnd:
          label_addresses_.insert(cf.loop_end.GetAddress());
          if (cf.loop_end.GetAddress() <= i * 2 + j) {
            backward_jumps.emplace_back(i * 2 + j, cf.loop_end.GetAddress());
          }
          break;
        default:
          break;
      }
    }
  }

  // Disassemble and gather information.
  ucode_disasm_buffer.Reset();
  VertexFetchInstruction previous_vfetch_full;
  std::memset(&previous_vfetch_full, 0, sizeof(previous_vfetch_full));
  u32 unique_texture_bindings = 0;
  cf_register_components_written_.assign(cf_pair_index_bound_ * 2, 0);
  for (u32 i = 0; i < cf_pair_index_bound_; ++i) {
    ControlFlowInstruction cf_ab[2];
    UnpackControlFlowInstructions(ucode_dwords_.data() + i * 3, cf_ab);
    for (u32 j = 0; j < 2; ++j) {
      u32 cf_index = i * 2 + j;
      if (label_addresses_.find(cf_index) != label_addresses_.end()) {
        ucode_disasm_buffer.AppendFormat("                label L{}\n", cf_index);
      }
      ucode_disasm_buffer.AppendFormat("/* {:4d}.{} */ ", i, j);

      const ControlFlowInstruction& cf = cf_ab[j];
      u32 bool_constant_index = UINT32_MAX;
      switch (cf.GetOpcode()) {
        case ControlFlowOpcode::kNop:
          ucode_disasm_buffer.Append("      cnop\n");
          break;
        case ControlFlowOpcode::kExec:
        case ControlFlowOpcode::kExecEnd: {
          ParsedExecInstruction instr;
          ParseControlFlowExec(cf.exec, cf_index, instr);
          GatherExecInformation(instr, previous_vfetch_full, unique_texture_bindings,
                                ucode_disasm_buffer);
        } break;
        case ControlFlowOpcode::kCondExec:
        case ControlFlowOpcode::kCondExecEnd:
        case ControlFlowOpcode::kCondExecPredClean:
        case ControlFlowOpcode::kCondExecPredCleanEnd: {
          bool_constant_index = cf.cond_exec.GetBoolAddress();
          ParsedExecInstruction instr;
          ParseControlFlowCondExec(cf.cond_exec, cf_index, instr);
          GatherExecInformation(instr, previous_vfetch_full, unique_texture_bindings,
                                ucode_disasm_buffer);
        } break;
        case ControlFlowOpcode::kCondExecPred:
        case ControlFlowOpcode::kCondExecPredEnd: {
          ParsedExecInstruction instr;
          ParseControlFlowCondExecPred(cf.cond_exec_pred, cf_index, instr);
          GatherExecInformation(instr, previous_vfetch_full, unique_texture_bindings,
                                ucode_disasm_buffer);
        } break;
        case ControlFlowOpcode::kLoopStart: {
          ParsedLoopStartInstruction instr;
          ParseControlFlowLoopStart(cf.loop_start, cf_index, instr);
          instr.Disassemble(&ucode_disasm_buffer);
          constant_register_map_.loop_bitmap |= u32(1) << instr.loop_constant_index;
        } break;
        case ControlFlowOpcode::kLoopEnd: {
          ParsedLoopEndInstruction instr;
          ParseControlFlowLoopEnd(cf.loop_end, cf_index, instr);
          instr.Disassemble(&ucode_disasm_buffer);
          constant_register_map_.loop_bitmap |= u32(1) << instr.loop_constant_index;
        } break;
        case ControlFlowOpcode::kCondCall: {
          ParsedCallInstruction instr;
          ParseControlFlowCondCall(cf.cond_call, cf_index, instr);
          instr.Disassemble(&ucode_disasm_buffer);
          if (instr.type == ParsedCallInstruction::Type::kConditional) {
            bool_constant_index = instr.bool_constant_index;
          }
        } break;
        case ControlFlowOpcode::kReturn: {
          ParsedReturnInstruction instr;
          ParseControlFlowReturn(cf.ret, cf_index, instr);
          instr.Disassemble(&ucode_disasm_buffer);
        } break;
        case ControlFlowOpcode::kCondJmp: {
          ParsedJumpInstruction instr;
          ParseControlFlowCondJmp(cf.cond_jmp, cf_index, instr);
          instr.Disassemble(&ucode_disasm_buffer);
          if (instr.type == ParsedJumpInstruction::Type::kConditional) {
            bool_constant_index = instr.bool_constant_index;
          }
        } break;
        case ControlFlowOpcode::kAlloc: {
          ParsedAllocInstruction instr;
          ParseControlFlowAlloc(cf.alloc, cf_index, GetType() == xenos::ShaderType::kVertex, instr);
          instr.Disassemble(&ucode_disasm_buffer);
        } break;
        case ControlFlowOpcode::kMarkVSFetchDone:
          break;
        default:
          REX_UNHANDLED_CASE(cf.opcode);
          break;
      }
      if (bool_constant_index != UINT32_MAX) {
        constant_register_map_.bool_bitmap[bool_constant_index / 32] |=
            u32(1) << (bool_constant_index % 32);
      }
    }
  }
  ucode_disassembly_ = ucode_disasm_buffer.ToString();

  // A label jumped back to may be reentered after anything within the span of
  // the jumps back overlapping it. With subroutines, anything may be executed
  // before returning to a label.
  auto get_components_written = [this](u32 first, u32 last) {
    u64 components_written = 0;
    for (u32 cf_index = first; cf_index <= last; ++cf_index) {
      components_written |= cf_register_components_written_[cf_index];
    }
    return components_written;
  };
  u32 cf_index_count = cf_pair_index_bound_ * 2;
  reentered_label_register_components_written_.assign(cf_index_count, 0);
  std::set<u32> reentered_labels;
  for (const auto& backward_jump : backward_jumps) {
    reentered_labels.insert(backward_jump.second);
  }
  if (uses_subroutine_calls_) {
    reentered_labels = label_addresses_;
  }
  for (u32 label : reentered_labels) {
    if (label >= cf_index_count) {
      continue;
    }
    u32 span_first = label, span_last = label;
    if (uses_subroutine_calls_) {
      span_first = 0;
      span_last = cf_index_count - 1;
    } else {
      bool span_extended;
      do {
        span_extended = false;
        for (const auto& backward_jump : backward_jumps) {
          if (backward_jump.second <= span_last && backward_jump.first >= span_first &&
              (backward_jump.first > span_last || backward_jump.second < span_first)) {
            span_first = std::min(span_first, backward_jump.second);
            span_last = std::max(span_last, backward_jump.first);
            span_extended = true;
          }
        }
      } while (span_extended);
    }
    reentered_label_register_components_written_[label] =
        get_components_written(span_first, std::min(span_last, cf_index_count - 1));
  }

  if (constant_register_map_.float_dynamic_addressing) {
    // All potentially can be referenced.
    constant_register_map_.float_count = 256;
    memset(constant_register_map_.float_bitmap, UINT8_MAX,
           sizeof(constant_register_map_.float_bitmap));
  } else {
    constant_register_map_.float_count = 0;
    for (int i = 0; i < 4; ++i) {
      // Each bit indicates a vec4 (4 floats).
      constant_register_map_.float_count += rex::BitCount(constant_register_map_.float_bitmap[i]);
    }
  }

  if (!cf_memexport_info_.empty()) {
    // Gather potentially "dirty" memexport elements before each control flow
    // instruction. `alloc` (any, not only `export`) flushes the previous memory
    // export. On the guest GPU, yielding / serializing also terminates memory
    // exports, but for simplicity disregarding that, as that functionally does
    // nothing compared to flushing the previous memory export only at `alloc`
    // or even only specifically at `alloc export`, Microsoft's validator checks
    // if eM# aren't written after a `serialize`.
    std::vector<u32> successor_stack;
    for (u32 i = 0; i < cf_pair_index_bound_; ++i) {
      ControlFlowInstruction em_writing_cf_ab[2];
      UnpackControlFlowInstructions(ucode_dwords_.data() + i * 3, em_writing_cf_ab);
      for (u32 j = 0; j < 2; ++j) {
        u32 eM_writing_cf_index = i * 2 + j;
        u32 em_written_by_cf_instr =
            cf_memexport_info_[eM_writing_cf_index].eM_potentially_written_by_exec;
        if (em_writing_cf_ab[j].GetOpcode() == ControlFlowOpcode::kCondCall) {
          // Until subroutine calls are handled accurately, assume that all eM#
          // have potentially been written by the subroutine for simplicity.
          em_written_by_cf_instr = memexport_em_written_;
        }
        if (!em_written_by_cf_instr) {
          continue;
        }

        // If the control flow instruction potentially results in any eM# being
        // written, mark those eM# as potentially written before each successor.
        bool is_successor_graph_head = true;
        successor_stack.push_back(eM_writing_cf_index);
        while (!successor_stack.empty()) {
          u32 successor_cf_index = successor_stack.back();
          successor_stack.pop_back();

          ControlFlowMemExportState& successor_memexport_info =
              cf_memexport_info_[successor_cf_index];
          if ((successor_memexport_info.em_potentially_written_before & em_written_by_cf_instr) ==
              em_written_by_cf_instr) {
            // Already marked as written before this instruction (and thus
            // before all its successors too). Possibly this instruction is in a
            // loop, in this case an instruction may succeed itself.
            break;
          }
          // The first instruction in the traversal is the writing instruction
          // itself, not its successor. However, if it has been visited by the
          // traversal twice, it's in a loop, so it succeeds itself, and thus
          // writes from it are potentially done before it too.
          if (!is_successor_graph_head) {
            successor_memexport_info.em_potentially_written_before |= em_written_by_cf_instr;
          }
          is_successor_graph_head = false;

          ControlFlowInstruction successor_cf_ab[2];
          UnpackControlFlowInstructions(ucode_dwords_.data() + (successor_cf_index >> 1) * 3,
                                        successor_cf_ab);
          const ControlFlowInstruction& successor_cf = successor_cf_ab[successor_cf_index & 1];

          bool next_instr_is_new_successor = true;
          switch (successor_cf.GetOpcode()) {
            case ControlFlowOpcode::kExecEnd:
              // One successor: end.
              memexport_em_potentially_written_before_end_ |= em_written_by_cf_instr;
              next_instr_is_new_successor = false;
              break;
            case ControlFlowOpcode::kCondExecEnd:
            case ControlFlowOpcode::kCondExecPredEnd:
            case ControlFlowOpcode::kCondExecPredCleanEnd:
              // Two successors: next, end.
              memexport_em_potentially_written_before_end_ |= em_written_by_cf_instr;
              break;
            case ControlFlowOpcode::kLoopStart:
              // Two successors: next, skip.
              successor_stack.push_back(successor_cf.loop_start.GetAddress());
              break;
            case ControlFlowOpcode::kLoopEnd:
              // Two successors: next, repeat.
              successor_stack.push_back(successor_cf.loop_end.GetAddress());
              break;
            case ControlFlowOpcode::kCondCall:
              // Two successors: next, target.
              successor_stack.push_back(successor_cf.cond_call.GetAddress());
              break;
            case ControlFlowOpcode::kReturn:
              // Currently treating all subroutine calls as potentially writing
              // all eM# for simplicity, so just exit the subroutine.
              next_instr_is_new_successor = false;
              break;
            case ControlFlowOpcode::kCondJmp:
              // One or two successors: next if conditional, target.
              successor_stack.push_back(successor_cf.cond_jmp.GetAddress());
              if (successor_cf.cond_jmp.IsUnconditional()) {
                next_instr_is_new_successor = false;
              }
              break;
            case ControlFlowOpcode::kAlloc:
              // Any `alloc` ends the previous export.
              next_instr_is_new_successor = false;
              break;
            default:
              break;
          }
          if (next_instr_is_new_successor) {
            if (successor_cf_index < (cf_pair_index_bound_ << 1)) {
              successor_stack.push_back(successor_cf_index + 1);
            } else {
              memexport_em_potentially_written_before_end_ |= em_written_by_cf_instr;
            }
          }
        }
      }
    }
  }

  if (GetType() == xenos::ShaderType::kVertex) {
    GatherAluRoundingSensitivity();
  }

  is_ucode_analyzed_ = true;

  // An empty shader can be created internally by shader translators as a dummy,
  // don't dump it.
  if (!dump_path.empty() && !GetUcodeData().empty()) {
    DumpUcode(dump_path);
  }
}

u32 Shader::GetInterpolatorInputMask(xenos::reg::SQ_PROGRAM_CNTL sq_program_cntl,
                                     xenos::reg::SQ_CONTEXT_MISC sq_context_misc,
                                     u32& param_gen_pos_out) const {
  REX_ASSERT(GetType() == xenos::ShaderType::kPixel);
  u32 interpolator_count =
      std::min(xenos::kMaxInterpolators,
               std::max(GetRegisterStaticAddressBound(),
                        GetDynamicAddressableRegisterCount(sq_program_cntl.ps_num_reg)));
  u32 interpolator_mask = (UINT32_C(1) << interpolator_count) - 1;
  if (sq_program_cntl.param_gen && sq_context_misc.param_gen_pos < interpolator_count) {
    // Will be overwritten by PsParamGen.
    interpolator_mask &= ~(UINT32_C(1) << sq_context_misc.param_gen_pos);
    param_gen_pos_out = sq_context_misc.param_gen_pos;
  } else {
    param_gen_pos_out = UINT32_MAX;
  }
  return interpolator_mask;
}

void Shader::GatherExecInformation(const ParsedExecInstruction& instr,
                                   xenos::ucode::VertexFetchInstruction& previous_vfetch_full,
                                   u32& unique_texture_bindings,
                                   string::StringBuffer& ucode_disasm_buffer) {
  instr.Disassemble(&ucode_disasm_buffer);
  u32 sequence = instr.sequence;
  for (u32 instr_offset = instr.instruction_address;
       instr_offset < instr.instruction_address + instr.instruction_count;
       ++instr_offset, sequence >>= 2) {
    ucode_disasm_buffer.AppendFormat("/* {:4d}   */ ", instr_offset);
    if (sequence & 0b10) {
      ucode_disasm_buffer.Append("         serialize\n             ");
    }
    const u32* op_ptr = ucode_dwords_.data() + instr_offset * 3;
    if (sequence & 0b01) {
      auto& op = *reinterpret_cast<const FetchInstruction*>(op_ptr);
      if (op.GetOpcode() == FetchOpcode::kVertexFetch) {
        GatherVertexFetchInformation(op.GetVertexFetch(), instr.dword_index, previous_vfetch_full,
                                     ucode_disasm_buffer);
      } else {
        GatherTextureFetchInformation(op.GetTextureFetch(), instr.dword_index,
                                      unique_texture_bindings, ucode_disasm_buffer);
      }
    } else {
      auto& op = *reinterpret_cast<const AluInstruction*>(op_ptr);
      GatherALUInstructionInformation(op, instr.dword_index, ucode_disasm_buffer);
    }
  }
}

void Shader::GatherVertexFetchInformation(const VertexFetchInstruction& op, u32 exec_cf_index,
                                          VertexFetchInstruction& previous_vfetch_full,
                                          string::StringBuffer& ucode_disasm_buffer) {
  ParsedVertexFetchInstruction fetch_instr;
  if (ParseVertexFetchInstruction(op, previous_vfetch_full, fetch_instr)) {
    previous_vfetch_full = op;
  }
  fetch_instr.Disassemble(&ucode_disasm_buffer);

  GatherFetchResultInformation(fetch_instr.result, exec_cf_index);

  // Mini-fetches inherit the operands from full fetches.
  if (!fetch_instr.is_mini_fetch) {
    for (size_t i = 0; i < fetch_instr.operand_count; ++i) {
      GatherOperandInformation(fetch_instr.operands[i]);
    }
  }

  // Don't bother setting up a binding for an instruction that fetches nothing.
  // In case of vfetch_full, however, it may still be used to set up addressing
  // for the subsequent vfetch_mini, so operand information must still be
  // gathered.
  if (!fetch_instr.result.GetUsedResultComponents()) {
    return;
  }

  // Try to allocate an attribute on an existing binding.
  // If no binding for this fetch slot is found create it.
  using VertexBinding = Shader::VertexBinding;
  VertexBinding::Attribute* attrib = nullptr;
  for (auto& vertex_binding : vertex_bindings_) {
    if (vertex_binding.fetch_constant == op.GetFetchConstantIndex()) {
      // It may not hold that all strides are equal, but I hope it does.

      vertex_binding.attributes.push_back({});
      attrib = &vertex_binding.attributes.back();
      break;
    }
  }
  if (!attrib) {
    REX_ASSERT(fetch_instr.attributes.stride);
    VertexBinding vertex_binding;
    vertex_binding.binding_index = int(vertex_bindings_.size());
    vertex_binding.fetch_constant = op.GetFetchConstantIndex();
    vertex_binding.stride_words = fetch_instr.attributes.stride;
    vertex_binding.attributes.push_back({});
    vertex_bindings_.emplace_back(std::move(vertex_binding));
    attrib = &vertex_bindings_.back().attributes.back();
  }

  // Populate attribute.
  attrib->fetch_instr = fetch_instr;
}

void Shader::GatherTextureFetchInformation(const TextureFetchInstruction& op, u32 exec_cf_index,
                                           u32& unique_texture_bindings,
                                           string::StringBuffer& ucode_disasm_buffer) {
  TranslatedTextureBinding binding;
  ParseTextureFetchInstruction(op, binding.fetch_instr);
  binding.fetch_instr.Disassemble(&ucode_disasm_buffer);

  GatherFetchResultInformation(binding.fetch_instr.result, exec_cf_index);
  for (size_t i = 0; i < binding.fetch_instr.operand_count; ++i) {
    GatherOperandInformation(binding.fetch_instr.operands[i]);
  }
  const InstructionOperand& coordinates_operand = binding.fetch_instr.operands[0];
  if (binding.fetch_instr.CanSnapToTexelCenter(false) &&
      coordinates_operand.storage_source == InstructionStorageSource::kRegister &&
      coordinates_operand.storage_addressing_mode == InstructionStorageAddressingMode::kAbsolute &&
      coordinates_operand.storage_index < 16) {
    point_fetch_coordinate_registers_ |= UINT32_C(1) << coordinates_operand.storage_index;
  }

  if (binding.fetch_instr.result.GetUsedResultComponents()) {
    uses_texture_fetch_instruction_results_ = true;
  }

  switch (op.GetOpcode()) {
    case FetchOpcode::kSetTextureLOD:
    case FetchOpcode::kSetTextureGradientsHorz:
    case FetchOpcode::kSetTextureGradientsVert:
      // Doesn't use bindings.
      return;
    default:
      // Continue.
      break;
  }
  binding.binding_index = SIZE_MAX;
  binding.fetch_constant = binding.fetch_instr.operands[1].storage_index;

  // Check and see if this fetch constant was previously used...
  for (auto& tex_binding : translated_texture_bindings_) {
    if (tex_binding.fetch_constant == binding.fetch_constant) {
      binding.binding_index = tex_binding.binding_index;
      break;
    }
  }

  if (binding.binding_index == SIZE_MAX) {
    // Assign a unique binding index.
    binding.binding_index = unique_texture_bindings++;
  }

  translated_texture_bindings_.emplace_back(std::move(binding));
}

void Shader::GatherALUInstructionInformation(const AluInstruction& op, u32 exec_cf_index,
                                             string::StringBuffer& ucode_disasm_buffer) {
  ParsedALUInstruction instr;
  ParseAluInstruction(op, GetType(), instr);
  instr.Disassemble(&ucode_disasm_buffer);

  kills_pixels_ = kills_pixels_ ||
                  (xenos::ucode::GetAluVectorOpcodeTraits(op.GetVectorOpcode()).changed_state &
                   xenos::ucode::kAluOpChangedStatePixelKill) ||
                  (xenos::ucode::GetAluScalarOpcodeTraits(op.GetScalarOpcode()).changed_state &
                   xenos::ucode::kAluOpChangedStatePixelKill);

  GatherAluResultInformation(instr.vector_and_constant_result, exec_cf_index);
  GatherAluResultInformation(instr.scalar_result, exec_cf_index);
  for (size_t i = 0; i < instr.vector_operand_count; ++i) {
    GatherOperandInformation(instr.vector_operands[i]);
  }
  for (size_t i = 0; i < instr.scalar_operand_count; ++i) {
    GatherOperandInformation(instr.scalar_operands[i]);
  }

  // Store used memexport constants because CPU code needs addresses and sizes.
  // eA is (hopefully) always written to using:
  // mad eA, r#, const0100, c#
  // (though there are some exceptions, shaders in 4D5307E6 for some reason set
  // eA to zeros, but the swizzle of the constant is not .xyzw in this case, and
  // they don't write to eM#).
  // Export is done to vector_dest of the ucode instruction for both vector and
  // scalar operations - no need to check separately.
  if (instr.vector_and_constant_result.storage_target == InstructionStorageTarget::kExportAddress) {
    u32 memexport_stream_constant = instr.GetMemExportStreamConstant();
    if (memexport_stream_constant != UINT32_MAX) {
      memexport_stream_constants_.insert(memexport_stream_constant);
    } else {
      REXGPU_ERROR(
          "ShaderTranslator::GatherAluInstructionInformation: Couldn't extract "
          "memexport stream constant index");
    }
  }
}

void Shader::GatherOperandInformation(const InstructionOperand& operand) {
  switch (operand.storage_source) {
    case InstructionStorageSource::kRegister:
      if (operand.storage_addressing_mode == InstructionStorageAddressingMode::kAbsolute) {
        register_static_address_bound_ =
            std::max(register_static_address_bound_, operand.storage_index + u32(1));
      } else {
        uses_register_dynamic_addressing_ = true;
      }
      break;
    case InstructionStorageSource::kConstantFloat:
      if (operand.storage_addressing_mode == InstructionStorageAddressingMode::kAbsolute) {
        // Store used float constants before translating so the
        // translator can use tightly packed indices if not dynamically
        // indexed.
        constant_register_map_.float_bitmap[operand.storage_index >> 6] |=
            u64(1) << (operand.storage_index & 63);
      } else {
        constant_register_map_.float_dynamic_addressing = true;
      }
      break;
    case InstructionStorageSource::kVertexFetchConstant:
      constant_register_map_.vertex_fetch_bitmap[operand.storage_index >> 5] |=
          u32(1) << (operand.storage_index & 31);
      break;
    default:
      break;
  }
}

void Shader::GatherFetchResultInformation(const InstructionResult& result, u32 exec_cf_index) {
  if (!result.GetUsedWriteMask()) {
    return;
  }
  // Fetch instructions can't export - don't need the current memexport count
  // operand.
  REX_ASSERT(result.storage_target == InstructionStorageTarget::kRegister);
  GatherRegisterWriteInformation(result, exec_cf_index);
  if (result.storage_addressing_mode == InstructionStorageAddressingMode::kAbsolute) {
    register_static_address_bound_ =
        std::max(register_static_address_bound_, result.storage_index + u32(1));
  } else {
    uses_register_dynamic_addressing_ = true;
  }
}

void Shader::GatherRegisterWriteInformation(const InstructionResult& result, u32 exec_cf_index) {
  u64& cf_components_written = cf_register_components_written_[exec_cf_index];
  if (result.storage_addressing_mode != InstructionStorageAddressingMode::kAbsolute) {
    cf_components_written = ~UINT64_C(0);
  } else if (result.storage_index < 16) {
    cf_components_written |= u64(result.GetUsedWriteMask()) << (result.storage_index * 4);
  }
}

void Shader::GatherAluResultInformation(const InstructionResult& result, u32 exec_cf_index) {
  u32 used_write_mask = result.GetUsedWriteMask();
  if (!used_write_mask) {
    return;
  }
  switch (result.storage_target) {
    case InstructionStorageTarget::kRegister:
      GatherRegisterWriteInformation(result, exec_cf_index);
      if (result.storage_addressing_mode == InstructionStorageAddressingMode::kAbsolute) {
        register_static_address_bound_ =
            std::max(register_static_address_bound_, result.storage_index + u32(1));
      } else {
        uses_register_dynamic_addressing_ = true;
      }
      break;
    case InstructionStorageTarget::kInterpolator:
      writes_interpolators_ |= u32(1) << result.storage_index;
      break;
    case InstructionStorageTarget::kPointSizeEdgeFlagKillVertex:
      writes_point_size_edge_flag_kill_vertex_ |= used_write_mask;
      break;
    case InstructionStorageTarget::kExportData:
      memexport_em_written_ |= u8(1) << result.storage_index;
      if (cf_memexport_info_.empty()) {
        cf_memexport_info_.resize(2 * cf_pair_index_bound_);
      }
      cf_memexport_info_[exec_cf_index].eM_potentially_written_by_exec |= u32(1)
                                                                          << result.storage_index;
      break;
    case InstructionStorageTarget::kColor:
      writes_color_targets_ |= u32(1) << result.storage_index;
      break;
    case InstructionStorageTarget::kDepth:
      writes_depth_ = true;
      break;
    default:
      break;
  }
}

namespace {

// Temporary register components, 4 bits per register, and the previous scalar
// result whose values may reach a rounding-sensitive use.
struct RoundingSensitiveValues {
  u64 registers[xenos::kMaxShaderTempRegisters / 16] = {};
  bool previous_scalar = false;

  bool operator==(const RoundingSensitiveValues& other) const {
    return !std::memcmp(registers, other.registers, sizeof(registers)) &&
           previous_scalar == other.previous_scalar;
  }
  void Merge(const RoundingSensitiveValues& other) {
    for (size_t i = 0; i < rex::CountOf(registers); ++i) {
      registers[i] |= other.registers[i];
    }
    previous_scalar = previous_scalar || other.previous_scalar;
  }

  // aL-relative addressing may access any register.
  u32 GetComponents(u32 reg, bool is_relative, u32 components) const {
    if (!is_relative) {
      return u32(registers[reg >> 4] >> ((reg & 15) * 4)) & components;
    }
    u64 any_register = 0;
    for (u64 registers_16 : registers) {
      any_register |= registers_16;
    }
    any_register |= any_register >> 32;
    any_register |= any_register >> 16;
    any_register |= any_register >> 8;
    any_register |= any_register >> 4;
    return u32(any_register) & components;
  }
  void Add(u32 reg, bool is_relative, u32 components) {
    if (!is_relative) {
      registers[reg >> 4] |= u64(components) << ((reg & 15) * 4);
      return;
    }
    for (u64& registers_16 : registers) {
      registers_16 |= u64(components) * UINT64_C(0x1111111111111111);
    }
  }

  // Components of an ALU result that may reach a rounding-sensitive use.
  u32 GetResultComponents(const InstructionResult& result) const {
    u32 components = result.GetUsedResultComponents();
    switch (result.storage_target) {
      case InstructionStorageTarget::kRegister:
        return GetComponents(
            result.storage_index,
            result.storage_addressing_mode == InstructionStorageAddressingMode::kLoopRelative,
            components);
      case InstructionStorageTarget::kExportAddress:
      case InstructionStorageTarget::kExportData:
        return components;
      case InstructionStorageTarget::kPosition:
        // Z and W are clipped exactly at the near and far planes. Geometry on
        // a plane must not round past it.
        return components & 0b1100;
      default:
        return 0;
    }
  }
  void RemoveResult(const InstructionResult& result) {
    if (result.storage_target == InstructionStorageTarget::kRegister &&
        result.storage_addressing_mode == InstructionStorageAddressingMode::kAbsolute) {
      registers[result.storage_index >> 4] &=
          ~(u64(result.GetUsedWriteMask()) << ((result.storage_index & 15) * 4));
    }
  }
  void AddOperand(const InstructionOperand& operand, u32 operand_components) {
    if (operand.storage_source != InstructionStorageSource::kRegister) {
      return;
    }
    u32 components = 0;
    for (u32 i = 0; i < 4; ++i) {
      SwizzleSource component = operand.GetComponent(i);
      if ((operand_components & (1 << i)) && component <= SwizzleSource::kW) {
        components |= 1 << u32(component);
      }
    }
    Add(operand.storage_index,
        operand.storage_addressing_mode == InstructionStorageAddressingMode::kLoopRelative,
        components);
  }
};

// Goes back over an instruction from the values that may reach a
// rounding-sensitive use after it, and marks its ALU operations whose results
// may reach one.
void GatherInstructionRoundingSensitivity(const u32* op_ptr, bool is_fetch,
                                          RoundingSensitiveValues& values, u8& alu_results) {
  if (is_fetch) {
    auto& op = *reinterpret_cast<const FetchInstruction*>(op_ptr);
    if (op.GetOpcode() == FetchOpcode::kVertexFetch) {
      ParsedVertexFetchInstruction instr;
      ParseVertexFetchInstruction(op.GetVertexFetch(), op.GetVertexFetch(), instr);
      if (!instr.is_predicated) {
        values.RemoveResult(instr.result);
      }
      // vfetch_mini reuses the address calculated by vfetch_full.
      if (!instr.is_mini_fetch) {
        values.AddOperand(instr.operands[0], 0b0001);
      }
    } else {
      ParsedTextureFetchInstruction instr;
      ParseTextureFetchInstruction(op.GetTextureFetch(), instr);
      if (!instr.is_predicated) {
        values.RemoveResult(instr.result);
      }
    }
    return;
  }

  ParsedALUInstruction instr;
  ParseAluInstruction(*reinterpret_cast<const AluInstruction*>(op_ptr), xenos::ShaderType::kVertex,
                      instr);

  u32 vector_sensitive = values.GetResultComponents(instr.vector_and_constant_result);
  // Result components whose operands are needed, also for the operation's own
  // rounding-sensitive use of them.
  u32 vector_operands_used_for = vector_sensitive;
  bool vector_operands_used = vector_sensitive != 0;
  switch (instr.vector_opcode) {
    case AluVectorOpcode::kFrc:
    case AluVectorOpcode::kTrunc:
    case AluVectorOpcode::kFloor:
      vector_operands_used_for |= instr.vector_and_constant_result.GetUsedResultComponents();
      vector_operands_used = vector_operands_used_for != 0;
      break;
    case AluVectorOpcode::kMaxA:
      // a0 is set from W of the first operand.
      vector_operands_used = true;
      break;
    default:
      break;
  }

  // Retaining also passes the previous scalar result on.
  bool scalar_sensitive =
      values.GetResultComponents(instr.scalar_result) != 0 || values.previous_scalar;
  bool scalar_operands_used = scalar_sensitive;
  switch (instr.scalar_opcode) {
    case AluScalarOpcode::kMaxAs:
    case AluScalarOpcode::kMaxAsf:
    case AluScalarOpcode::kFrcs:
    case AluScalarOpcode::kTruncs:
    case AluScalarOpcode::kFloors:
      scalar_operands_used = true;
      break;
    default:
      break;
  }

  // Both operations read their operands before either writes its result.
  if (!instr.is_predicated) {
    values.RemoveResult(instr.vector_and_constant_result);
    values.RemoveResult(instr.scalar_result);
    if (instr.scalar_opcode != AluScalarOpcode::kRetainPrev) {
      values.previous_scalar = false;
    }
  }
  if (vector_operands_used) {
    for (u32 i = 0; i < instr.vector_operand_count; ++i) {
      values.AddOperand(instr.vector_operands[i],
                        GetAluVectorOpNeededSourceComponents(instr.vector_opcode, i + 1,
                                                             vector_operands_used_for));
    }
  }
  if (scalar_operands_used) {
    for (u32 i = 0; i < instr.scalar_operand_count; ++i) {
      const InstructionOperand& operand = instr.scalar_operands[i];
      values.AddOperand(operand, (UINT32_C(1) << operand.component_count) - 1);
    }
    switch (instr.scalar_opcode) {
      case AluScalarOpcode::kAddsPrev:
      case AluScalarOpcode::kMulsPrev:
      case AluScalarOpcode::kMulsPrev2:
      case AluScalarOpcode::kSubsPrev:
      case AluScalarOpcode::kRetainPrev:
        values.previous_scalar = true;
        break;
      default:
        break;
    }
  }

  if (vector_sensitive) {
    alu_results |= 0b01;
  }
  if (scalar_sensitive) {
    alu_results |= 0b10;
  }
}

}  // namespace

void Shader::GatherAluRoundingSensitivity() {
  // Backward data flow over the control flow graph, with subroutines returning
  // to after any call.
  u32 cf_index_count = cf_pair_index_bound_ * 2;
  std::vector<ParsedExecInstruction> execs(cf_index_count);
  std::vector<std::vector<u32>> successors(cf_index_count);
  std::vector<u32> returns;
  std::vector<u32> return_targets;
  for (u32 i = 0; i < cf_pair_index_bound_; ++i) {
    ControlFlowInstruction cf_ab[2];
    UnpackControlFlowInstructions(ucode_dwords_.data() + i * 3, cf_ab);
    for (u32 j = 0; j < 2; ++j) {
      u32 cf_index = i * 2 + j;
      const ControlFlowInstruction& cf = cf_ab[j];
      std::vector<u32>& cf_successors = successors[cf_index];
      auto add_successor = [&](u32 successor) {
        if (successor < cf_index_count) {
          cf_successors.push_back(successor);
        }
      };
      bool next_is_successor = true;
      switch (cf.GetOpcode()) {
        case ControlFlowOpcode::kExec:
        case ControlFlowOpcode::kExecEnd:
          ParseControlFlowExec(cf.exec, cf_index, execs[cf_index]);
          next_is_successor = cf.GetOpcode() != ControlFlowOpcode::kExecEnd;
          break;
        case ControlFlowOpcode::kCondExec:
        case ControlFlowOpcode::kCondExecEnd:
        case ControlFlowOpcode::kCondExecPredClean:
        case ControlFlowOpcode::kCondExecPredCleanEnd:
          ParseControlFlowCondExec(cf.cond_exec, cf_index, execs[cf_index]);
          break;
        case ControlFlowOpcode::kCondExecPred:
        case ControlFlowOpcode::kCondExecPredEnd:
          ParseControlFlowCondExecPred(cf.cond_exec_pred, cf_index, execs[cf_index]);
          break;
        case ControlFlowOpcode::kLoopStart:
          add_successor(cf.loop_start.GetAddress());
          break;
        case ControlFlowOpcode::kLoopEnd:
          add_successor(cf.loop_end.GetAddress());
          break;
        case ControlFlowOpcode::kCondCall:
          add_successor(cf.cond_call.GetAddress());
          return_targets.push_back(cf_index + 1);
          break;
        case ControlFlowOpcode::kReturn:
          // A return outside a call is skipped.
          returns.push_back(cf_index);
          break;
        case ControlFlowOpcode::kCondJmp:
          add_successor(cf.cond_jmp.GetAddress());
          next_is_successor = !cf.cond_jmp.IsUnconditional();
          break;
        default:
          break;
      }
      if (next_is_successor) {
        add_successor(cf_index + 1);
      }
    }
  }
  for (u32 cf_index : returns) {
    for (u32 return_target : return_targets) {
      if (return_target < cf_index_count) {
        successors[cf_index].push_back(return_target);
      }
    }
  }

  alu_rounding_sensitive_results_.assign(ucode_dwords_.size() / 3, 0);
  std::vector<RoundingSensitiveValues> values_before(cf_index_count);
  bool values_changed;
  do {
    values_changed = false;
    for (u32 cf_index = cf_index_count; cf_index-- > 0;) {
      RoundingSensitiveValues values;
      for (u32 successor : successors[cf_index]) {
        values.Merge(values_before[successor]);
      }
      const ParsedExecInstruction& exec = execs[cf_index];
      RoundingSensitiveValues values_if_skipped = values;
      for (u32 i = exec.instruction_count; i-- > 0;) {
        u32 address = exec.instruction_address + i;
        if (address >= alu_rounding_sensitive_results_.size()) {
          continue;
        }
        GatherInstructionRoundingSensitivity(ucode_dwords_.data() + address * 3,
                                             ((exec.sequence >> (i * 2)) & 0b01) != 0, values,
                                             alu_rounding_sensitive_results_[address]);
      }
      if (exec.type != ParsedExecInstruction::Type::kUnconditional) {
        values.Merge(values_if_skipped);
      }
      if (!(values == values_before[cf_index])) {
        values_before[cf_index] = values;
        values_changed = true;
      }
    }
  } while (values_changed);
}

ShaderTranslator::ShaderTranslator() = default;

ShaderTranslator::~ShaderTranslator() = default;

void ShaderTranslator::Reset() {
  errors_.clear();
  std::memset(&previous_vfetch_full_, 0, sizeof(previous_vfetch_full_));
}

bool ShaderTranslator::TranslateAnalyzedShader(Shader::Translation& translation) {
  const Shader& shader = translation.GetShader();
  REX_ASSERT(shader.IsUcodeAnalyzed());
  if (!shader.IsUcodeAnalyzed()) {
    REXGPU_ERROR("AnalyzeUcode must be done on the shader before translation");
    return false;
  }
  translation_ = &translation;

  Reset();

  register_count_ = shader.GetRegisterStaticAddressBound();
  if (shader.HasRegisterDynamicAddressing()) {
    // An array of registers at the end of the r# space may be dynamically
    // addressable - ensure enough space, as specified in SQ_PROGRAM_CNTL, is
    // allocated.
    register_count_ = std::max(register_count_, GetModificationRegisterCount());
  }

  StartTranslation();

  const u32* ucode_dwords = shader.GetUcodeData().data();

  // TODO(Triang3l): Remove when the old SPIR-V shader translator is deleted.
  u32 cf_pair_index_bound = shader.cf_pair_index_bound();
  std::vector<ControlFlowInstruction> cf_instructions;
  for (u32 i = 0; i < cf_pair_index_bound; ++i) {
    ControlFlowInstruction cf_ab[2];
    UnpackControlFlowInstructions(ucode_dwords + i * 3, cf_ab);
    cf_instructions.push_back(cf_ab[0]);
    cf_instructions.push_back(cf_ab[1]);
  }
  PreProcessControlFlowInstructions(cf_instructions);

  // Translate all instructions.
  const std::set<u32>& label_addresses = shader.GetLabelAddresses();
  for (u32 i = 0; i < cf_pair_index_bound; ++i) {
    ControlFlowInstruction cf_ab[2];
    UnpackControlFlowInstructions(ucode_dwords + i * 3, cf_ab);
    for (u32 j = 0; j < 2; ++j) {
      u32 cf_index = i * 2 + j;
      cf_index_ = cf_index;
      if (label_addresses.find(cf_index) != label_addresses.end()) {
        ProcessLabel(cf_index);
      }
      ProcessControlFlowInstructionBegin(cf_index);
      TranslateControlFlowInstruction(cf_ab[j]);
      ProcessControlFlowInstructionEnd(cf_index);
    }
  }

  translation.errors_ = std::move(errors_);
  translation.translated_binary_ = CompleteTranslation();

  bool is_valid = true;
  for (const auto& error : translation.errors_) {
    if (error.is_fatal) {
      is_valid = false;
      break;
    }
  }
  translation.is_valid_.store(is_valid, std::memory_order_relaxed);

  PostTranslation();

  // Publish last: a thread that lost TryClaimTranslation spins on
  // is_translated() and reads the validity and the binary right after, so all
  // of the above has to be visible once it observes this.
  translation.is_translated_.store(true, std::memory_order_release);

  // In case is_valid_ is modified by PostTranslation, reload.
  if (translation.IsValid()) {
    REXGPU_INFO("Shader {:016X} {} translated successfully ({} bytes)", shader.GetUcodeDataHash(),
                shader.GetType() == xenos::ShaderType::kVertex ? "vertex" : "pixel",
                translation.translated_binary_.size());
  }

  return translation.IsValid();
}

void ShaderTranslator::EmitTranslationError(const char* message, bool is_fatal) {
  Shader::Error error;
  error.is_fatal = is_fatal;
  error.message = message;
  // TODO(benvanik): location information.
  errors_.push_back(std::move(error));
  REXGPU_ERROR("Shader translation {}error: {}", is_fatal ? "fatal " : "", message);
}

void ShaderTranslator::TranslateControlFlowInstruction(const ControlFlowInstruction& cf) {
  switch (cf.GetOpcode()) {
    case ControlFlowOpcode::kNop:
      ProcessControlFlowNopInstruction(cf_index_);
      break;
    case ControlFlowOpcode::kExec:
    case ControlFlowOpcode::kExecEnd: {
      ParsedExecInstruction instr;
      ParseControlFlowExec(cf.exec, cf_index_, instr);
      TranslateExecInstructions(instr);
    } break;
    case ControlFlowOpcode::kCondExec:
    case ControlFlowOpcode::kCondExecEnd:
    case ControlFlowOpcode::kCondExecPredClean:
    case ControlFlowOpcode::kCondExecPredCleanEnd: {
      ParsedExecInstruction instr;
      ParseControlFlowCondExec(cf.cond_exec, cf_index_, instr);
      TranslateExecInstructions(instr);
    } break;
    case ControlFlowOpcode::kCondExecPred:
    case ControlFlowOpcode::kCondExecPredEnd: {
      ParsedExecInstruction instr;
      ParseControlFlowCondExecPred(cf.cond_exec_pred, cf_index_, instr);
      TranslateExecInstructions(instr);
    } break;
    case ControlFlowOpcode::kLoopStart: {
      ParsedLoopStartInstruction instr;
      ParseControlFlowLoopStart(cf.loop_start, cf_index_, instr);
      ProcessLoopStartInstruction(instr);
    } break;
    case ControlFlowOpcode::kLoopEnd: {
      ParsedLoopEndInstruction instr;
      ParseControlFlowLoopEnd(cf.loop_end, cf_index_, instr);
      ProcessLoopEndInstruction(instr);
    } break;
    case ControlFlowOpcode::kCondCall: {
      ParsedCallInstruction instr;
      ParseControlFlowCondCall(cf.cond_call, cf_index_, instr);
      ProcessCallInstruction(instr);
    } break;
    case ControlFlowOpcode::kReturn: {
      ParsedReturnInstruction instr;
      ParseControlFlowReturn(cf.ret, cf_index_, instr);
      ProcessReturnInstruction(instr);
    } break;
    case ControlFlowOpcode::kCondJmp: {
      ParsedJumpInstruction instr;
      ParseControlFlowCondJmp(cf.cond_jmp, cf_index_, instr);
      ProcessJumpInstruction(instr);
    } break;
    case ControlFlowOpcode::kAlloc: {
      ParsedAllocInstruction instr;
      ParseControlFlowAlloc(cf.alloc, cf_index_, IsVertexShader(), instr);
      const std::vector<Shader::ControlFlowMemExportState>& cf_memexport_info =
          GetCurrentShader().GetControlFlowMemExportState();
      ProcessAllocInstruction(
          instr, instr.dword_index < cf_memexport_info.size()
                     ? cf_memexport_info[instr.dword_index].em_potentially_written_before
                     : 0);
    } break;
    case ControlFlowOpcode::kMarkVSFetchDone:
      break;
    default:
      REX_UNHANDLED_CASE(cf.opcode);
      break;
  }
  // TODO(benvanik): return if (IsControlFlowOpcodeEnd(cf.opcode()))?
}

void ParseControlFlowExec(const ControlFlowExecInstruction& cf, u32 cf_index,
                          ParsedExecInstruction& instr) {
  instr.dword_index = cf_index;
  instr.opcode = cf.GetOpcode();
  instr.opcode_name = cf.GetOpcode() == ControlFlowOpcode::kExecEnd ? "exece" : "exec";
  instr.instruction_address = cf.GetAddress();
  instr.instruction_count = cf.GetCount();
  instr.type = ParsedExecInstruction::Type::kUnconditional;
  instr.is_end = cf.GetOpcode() == ControlFlowOpcode::kExecEnd;
  instr.is_predicate_clean = cf.IsPredicateClean();
  instr.is_yield = cf.IsYield();
  instr.sequence = cf.GetSequence();
}

void ParseControlFlowCondExec(const ControlFlowCondExecInstruction& cf, u32 cf_index,
                              ParsedExecInstruction& instr) {
  instr.dword_index = cf_index;
  instr.opcode = cf.GetOpcode();
  instr.opcode_name = "cexec";
  switch (cf.GetOpcode()) {
    case ControlFlowOpcode::kCondExecEnd:
    case ControlFlowOpcode::kCondExecPredCleanEnd:
      instr.opcode_name = "cexece";
      instr.is_end = true;
      break;
    default:
      break;
  }
  instr.instruction_address = cf.GetAddress();
  instr.instruction_count = cf.GetCount();
  instr.type = ParsedExecInstruction::Type::kConditional;
  instr.bool_constant_index = cf.GetBoolAddress();
  instr.condition = cf.GetCondition();
  switch (cf.GetOpcode()) {
    case ControlFlowOpcode::kCondExec:
    case ControlFlowOpcode::kCondExecEnd:
      instr.is_predicate_clean = false;
      break;
    default:
      break;
  }
  instr.is_yield = cf.IsYield();
  instr.sequence = cf.GetSequence();
}

void ParseControlFlowCondExecPred(const ControlFlowCondExecPredInstruction& cf, u32 cf_index,
                                  ParsedExecInstruction& instr) {
  instr.dword_index = cf_index;
  instr.opcode = cf.GetOpcode();
  instr.opcode_name = cf.GetOpcode() == ControlFlowOpcode::kCondExecPredEnd ? "exece" : "exec";
  instr.instruction_address = cf.GetAddress();
  instr.instruction_count = cf.GetCount();
  instr.type = ParsedExecInstruction::Type::kPredicated;
  instr.condition = cf.GetCondition();
  instr.is_end = cf.GetOpcode() == ControlFlowOpcode::kCondExecPredEnd;
  instr.is_predicate_clean = cf.IsPredicateClean();
  instr.is_yield = cf.IsYield();
  instr.sequence = cf.GetSequence();
}

void ParseControlFlowLoopStart(const ControlFlowLoopStartInstruction& cf, u32 cf_index,
                               ParsedLoopStartInstruction& instr) {
  instr.dword_index = cf_index;
  instr.loop_constant_index = cf.GetLoopID();
  instr.is_repeat = cf.IsRepeat();
  instr.loop_skip_address = cf.GetAddress();
}

void ParseControlFlowLoopEnd(const ControlFlowLoopEndInstruction& cf, u32 cf_index,
                             ParsedLoopEndInstruction& instr) {
  instr.dword_index = cf_index;
  instr.is_predicated_break = cf.IsPredicatedBreak();
  instr.predicate_condition = cf.GetCondition();
  instr.loop_constant_index = cf.GetLoopID();
  instr.loop_body_address = cf.GetAddress();
}

void ParseControlFlowCondCall(const ControlFlowCondCallInstruction& cf, u32 cf_index,
                              ParsedCallInstruction& instr) {
  instr.dword_index = cf_index;
  instr.target_address = cf.GetAddress();
  if (cf.IsUnconditional()) {
    instr.type = ParsedCallInstruction::Type::kUnconditional;
  } else if (cf.IsPredicated()) {
    instr.type = ParsedCallInstruction::Type::kPredicated;
    instr.condition = cf.GetCondition();
  } else {
    instr.type = ParsedCallInstruction::Type::kConditional;
    instr.bool_constant_index = cf.GetBoolAddress();
    instr.condition = cf.GetCondition();
  }
}

void ParseControlFlowReturn([[maybe_unused]] const ControlFlowReturnInstruction& cf, u32 cf_index,
                            ParsedReturnInstruction& instr) {
  instr.dword_index = cf_index;
}

void ParseControlFlowCondJmp(const ControlFlowCondJmpInstruction& cf, u32 cf_index,
                             ParsedJumpInstruction& instr) {
  instr.dword_index = cf_index;
  instr.target_address = cf.GetAddress();
  if (cf.IsUnconditional()) {
    instr.type = ParsedJumpInstruction::Type::kUnconditional;
  } else if (cf.IsPredicated()) {
    instr.type = ParsedJumpInstruction::Type::kPredicated;
    instr.condition = cf.GetCondition();
  } else {
    instr.type = ParsedJumpInstruction::Type::kConditional;
    instr.bool_constant_index = cf.GetBoolAddress();
    instr.condition = cf.GetCondition();
  }
}

void ParseControlFlowAlloc(const ControlFlowAllocInstruction& cf, u32 cf_index,
                           bool is_vertex_shader, ParsedAllocInstruction& instr) {
  instr.dword_index = cf_index;
  instr.type = cf.GetAllocType();
  instr.count = cf.GetSize();
  instr.is_vertex_shader = is_vertex_shader;
}

void ShaderTranslator::TranslateExecInstructions(const ParsedExecInstruction& instr) {
  ProcessExecInstructionBegin(instr);

  const std::vector<Shader::ControlFlowMemExportState>& cf_memexport_info =
      GetCurrentShader().GetControlFlowMemExportState();
  u8 em_potentially_written_before =
      instr.dword_index < cf_memexport_info.size()
          ? cf_memexport_info[instr.dword_index].em_potentially_written_before
          : 0;

  const u32* ucode_dwords = GetCurrentShader().GetUcodeData().data();
  u32 sequence = instr.sequence;
  for (u32 instr_offset = instr.instruction_address;
       instr_offset < instr.instruction_address + instr.instruction_count;
       ++instr_offset, sequence >>= 2) {
    instruction_address_ = instr_offset;
    const u32* op_ptr = ucode_dwords + instr_offset * 3;
    if (sequence & 0b01) {
      auto& op = *reinterpret_cast<const FetchInstruction*>(op_ptr);
      if (op.GetOpcode() == FetchOpcode::kVertexFetch) {
        const VertexFetchInstruction& vfetch_op = op.GetVertexFetch();
        ParsedVertexFetchInstruction vfetch_instr;
        if (ParseVertexFetchInstruction(vfetch_op, previous_vfetch_full_, vfetch_instr)) {
          previous_vfetch_full_ = vfetch_op;
        }
        ProcessVertexFetchInstruction(vfetch_instr);
      } else {
        ParsedTextureFetchInstruction tfetch_instr;
        ParseTextureFetchInstruction(op.GetTextureFetch(), tfetch_instr);
        ProcessTextureFetchInstruction(tfetch_instr);
      }
    } else {
      auto& op = *reinterpret_cast<const AluInstruction*>(op_ptr);
      ParsedALUInstruction alu_instr;
      ParseAluInstruction(op, GetCurrentShader().GetType(), alu_instr);
      ProcessALUInstruction(alu_instr, em_potentially_written_before);
      if (alu_instr.vector_and_constant_result.storage_target ==
              InstructionStorageTarget::kExportData &&
          alu_instr.vector_and_constant_result.GetUsedWriteMask()) {
        em_potentially_written_before |= u8(1)
                                         << alu_instr.vector_and_constant_result.storage_index;
      }
      if (alu_instr.scalar_result.storage_target == InstructionStorageTarget::kExportData &&
          alu_instr.scalar_result.GetUsedWriteMask()) {
        em_potentially_written_before |= u8(1) << alu_instr.scalar_result.storage_index;
      }
    }
  }

  ProcessExecInstructionEnd(instr);
}

static void ParseFetchInstructionResult(u32 dest, u32 swizzle, bool is_relative,
                                        InstructionResult& result) {
  result.storage_target = InstructionStorageTarget::kRegister;
  result.storage_index = dest;
  result.is_clamped = false;
  result.storage_addressing_mode = is_relative ? InstructionStorageAddressingMode::kLoopRelative
                                               : InstructionStorageAddressingMode::kAbsolute;
  result.original_write_mask = 0b1111;
  for (int i = 0; i < 4; ++i) {
    SwizzleSource component_source = SwizzleSource::k0;
    xenos::ucode::FetchDestinationSwizzle component_swizzle =
        xenos::ucode::GetFetchDestinationComponentSwizzle(swizzle, i);
    switch (component_swizzle) {
      case xenos::ucode::FetchDestinationSwizzle::kX:
        component_source = SwizzleSource::kX;
        break;
      case xenos::ucode::FetchDestinationSwizzle::kY:
        component_source = SwizzleSource::kY;
        break;
      case xenos::ucode::FetchDestinationSwizzle::kZ:
        component_source = SwizzleSource::kZ;
        break;
      case xenos::ucode::FetchDestinationSwizzle::kW:
        component_source = SwizzleSource::kW;
        break;
      case xenos::ucode::FetchDestinationSwizzle::k1:
        component_source = SwizzleSource::k1;
        break;
      case xenos::ucode::FetchDestinationSwizzle::kKeep:
        result.original_write_mask &= ~(UINT32_C(1) << i);
        break;
      default:
        // xenos::ucode::FetchDestinationSwizzle::k0 or the invalid swizzle 6.
        // TODO(Triang3l): Find the correct handling of the invalid swizzle 6.
        REX_ASSERT(component_swizzle == xenos::ucode::FetchDestinationSwizzle::k0);
        component_source = SwizzleSource::k0;
        break;
    }
    result.components[i] = component_source;
  }
}

bool ParseVertexFetchInstruction(const VertexFetchInstruction& op,
                                 const VertexFetchInstruction& previous_full_op,
                                 ParsedVertexFetchInstruction& instr) {
  instr.opcode = FetchOpcode::kVertexFetch;
  instr.opcode_name = op.IsMiniFetch() ? "vfetch_mini" : "vfetch_full";
  instr.is_mini_fetch = op.IsMiniFetch();
  instr.is_predicated = op.IsPredicated();
  instr.predicate_condition = op.GetPredicateCondition();

  ParseFetchInstructionResult(op.GetDest(), op.GetDestSwizzle(), op.IsDestRelative(), instr.result);

  // Reuse previous vfetch_full if this is a mini.
  const auto& full_op = op.IsMiniFetch() ? previous_full_op : op;
  auto& src_op = instr.operands[instr.operand_count++];
  src_op.storage_source = InstructionStorageSource::kRegister;
  src_op.storage_index = full_op.GetSrcReg();
  src_op.storage_addressing_mode = full_op.IsSrcRelative()
                                       ? InstructionStorageAddressingMode::kLoopRelative
                                       : InstructionStorageAddressingMode::kAbsolute;
  src_op.is_negated = false;
  src_op.is_absolute_value = false;
  src_op.component_count = 1;
  u32 swizzle = full_op.GetSrcSwizzle();
  for (u32 j = 0; j < src_op.component_count; ++j, swizzle >>= 2) {
    src_op.components[j] = GetSwizzleFromComponentIndex(swizzle & 0x3);
  }

  auto& const_op = instr.operands[instr.operand_count++];
  const_op.storage_source = InstructionStorageSource::kVertexFetchConstant;
  const_op.storage_index = full_op.GetFetchConstantIndex();

  instr.attributes.data_format = op.GetDataFormat();
  instr.attributes.offset = op.GetOffset();
  instr.attributes.stride = full_op.GetStride();
  instr.attributes.exp_adjust = op.GetExpAdjust();
  instr.attributes.prefetch_count = op.GetPrefetchCount();
  instr.attributes.is_index_rounded = full_op.IsIndexRounded();
  instr.attributes.is_signed = op.IsSigned();
  instr.attributes.is_integer = !op.IsNormalized();
  instr.attributes.signed_rf_mode = op.GetSignedRFMode();

  return !op.IsMiniFetch();
}

void ParseTextureFetchInstruction(const TextureFetchInstruction& op,
                                  ParsedTextureFetchInstruction& instr) {
  struct TextureFetchOpcodeInfo {
    const char* name;
    bool has_dest;
    bool has_const;
    bool has_attributes;
    u32 override_component_count;
  } opcode_info;
  switch (op.GetOpcode()) {
    case FetchOpcode::kTextureFetch: {
      static const char* kNames[] = {"tfetch1D", "tfetch2D", "tfetch3D", "tfetchCube"};
      opcode_info = {kNames[static_cast<int>(op.GetDimension())], true, true, true, 0};
    } break;
    case FetchOpcode::kGetTextureBorderColorFrac: {
      static const char* kNames[] = {"getBCF1D", "getBCF2D", "getBCF3D", "getBCFCube"};
      opcode_info = {kNames[static_cast<int>(op.GetDimension())], true, true, true, 0};
    } break;
    case FetchOpcode::kGetTextureComputedLOD: {
      static const char* kNames[] = {"getCompTexLOD1D", "getCompTexLOD2D", "getCompTexLOD3D",
                                     "getCompTexLODCube"};
      opcode_info = {kNames[static_cast<int>(op.GetDimension())], true, true, true, 0};
    } break;
    case FetchOpcode::kGetTextureGradients:
      opcode_info = {"getGradients", true, true, true, 2};
      break;
    case FetchOpcode::kGetTextureWeights: {
      static const char* kNames[] = {"getWeights1D", "getWeights2D", "getWeights3D",
                                     "getWeightsCube"};
      opcode_info = {kNames[static_cast<int>(op.GetDimension())], true, true, true, 0};
    } break;
    case FetchOpcode::kSetTextureLOD:
      opcode_info = {"setTexLOD", false, false, false, 1};
      break;
    case FetchOpcode::kSetTextureGradientsHorz:
      opcode_info = {"setGradientH", false, false, false, 3};
      break;
    case FetchOpcode::kSetTextureGradientsVert:
      opcode_info = {"setGradientV", false, false, false, 3};
      break;
    default:
      REX_UNHANDLED_CASE(fetch_opcode);
      return;
  }

  instr.opcode = op.GetOpcode();
  instr.opcode_name = opcode_info.name;
  instr.dimension = op.GetDimension();
  instr.is_predicated = op.IsPredicated();
  instr.predicate_condition = op.GetPredicateCondition();

  if (opcode_info.has_dest) {
    ParseFetchInstructionResult(op.GetDest(), op.GetDestSwizzle(), op.IsDestRelative(),
                                instr.result);
  } else {
    instr.result.storage_target = InstructionStorageTarget::kNone;
  }

  auto& src_op = instr.operands[instr.operand_count++];
  src_op.storage_source = InstructionStorageSource::kRegister;
  src_op.storage_index = op.GetSrcReg();
  src_op.storage_addressing_mode = op.IsSrcRelative()
                                       ? InstructionStorageAddressingMode::kLoopRelative
                                       : InstructionStorageAddressingMode::kAbsolute;
  src_op.is_negated = false;
  src_op.is_absolute_value = false;
  src_op.component_count = opcode_info.override_component_count
                               ? opcode_info.override_component_count
                               : xenos::GetFetchOpDimensionComponentCount(op.GetDimension());
  // getBCF goes with a tfetch and needs the same coordinates.
  if ((op.GetOpcode() == FetchOpcode::kTextureFetch ||
       op.GetOpcode() == FetchOpcode::kGetTextureBorderColorFrac) &&
      op.GetDimension() == xenos::FetchOpDimension::k1D) {
    u32 src_swizzle = op.GetSrcSwizzle();
    u32 src_select_x = src_swizzle & 0x3;
    if (((src_swizzle >> 2) & 0x3) != src_select_x || ((src_swizzle >> 4) & 0x3) != src_select_x) {
      // 1D may provide XY for a 2D fetch constant. 545407D4's UI shader does
      // this, and it seems like we have to support it, even if it doesn't
      // make sense on paper.
      src_op.component_count = 2;
    }
  }
  u32 swizzle = op.GetSrcSwizzle();
  for (u32 j = 0; j < src_op.component_count; ++j, swizzle >>= 2) {
    src_op.components[j] = GetSwizzleFromComponentIndex(swizzle & 0x3);
  }

  if (opcode_info.has_const) {
    auto& const_op = instr.operands[instr.operand_count++];
    const_op.storage_source = InstructionStorageSource::kTextureFetchConstant;
    const_op.storage_index = op.GetFetchConstantIndex();
  }

  if (opcode_info.has_attributes) {
    instr.attributes.fetch_valid_only = op.IsFetchValidOnly();
    instr.attributes.unnormalized_coordinates = op.HasUnnormalizedCoordinates();
    instr.attributes.mag_filter = op.GetMagFilter();
    instr.attributes.min_filter = op.GetMinFilter();
    instr.attributes.mip_filter = op.GetMipFilter();
    instr.attributes.aniso_filter = op.GetAnisoFilter();
    instr.attributes.vol_mag_filter = op.GetVolMagFilter();
    instr.attributes.vol_min_filter = op.GetVolMinFilter();
    instr.attributes.use_computed_lod = op.IsComputedLODUsed();
    instr.attributes.use_register_lod = op.IsRegisterLODUsed();
    instr.attributes.use_register_gradients = op.HasRegisterGradients();
    instr.attributes.lod_bias = op.GetLODBias();
    instr.attributes.offset_x = op.GetOffsetX();
    instr.attributes.offset_y = op.GetOffsetY();
    instr.attributes.offset_z = op.GetOffsetZ();
  }
}

u32 ParsedTextureFetchInstruction::GetNonZeroResultComponents() const {
  u32 components = 0b0000;
  switch (opcode) {
    case FetchOpcode::kTextureFetch:
    case FetchOpcode::kGetTextureGradients:
    case FetchOpcode::kGetTextureBorderColorFrac:
      components = 0b1111;
      break;
    case FetchOpcode::kGetTextureComputedLOD:
      // Not checking if the MipFilter is basemap because XNA doesn't accept
      // MipFilter for getCompTexLOD.
      components = 0b0001;
      break;
    case FetchOpcode::kGetTextureWeights:
      // FIXME(Triang3l): Not caring about mag/min filters currently for
      // simplicity. It's very unlikely that this instruction is ever seriously
      // used to retrieve weights of zero though.
      switch (dimension) {
        case xenos::FetchOpDimension::k1D:
          components = 0b1001;
          break;
        case xenos::FetchOpDimension::k2D:
        case xenos::FetchOpDimension::kCube:
          // TODO(Triang3l): Is the depth lerp factor always 0 for cube maps?
          components = 0b1011;
          break;
        case xenos::FetchOpDimension::k3DOrStacked:
          components = 0b1111;
          break;
      }
      if (attributes.mip_filter == xenos::TextureFilter::kBaseMap ||
          attributes.mip_filter == xenos::TextureFilter::kPoint) {
        components &= ~u32(0b1000);
      }
      break;
    case FetchOpcode::kSetTextureLOD:
    case FetchOpcode::kSetTextureGradientsHorz:
    case FetchOpcode::kSetTextureGradientsVert:
      components = 0b0000;
      break;
    default:
      REX_UNHANDLED_CASE(opcode);
  }
  return result.GetUsedResultComponents() & components;
}

static void ParseAluInstructionOperand(const AluInstruction& op, u32 i, u32 swizzle_component_count,
                                       InstructionOperand& out_op,
                                       u32 scalar_second_component = 0) {
  out_op.is_negated = op.IsSrcNegated(i);
  u32 reg = op.GetSrcReg(i);
  if (op.IsSrcTemp(i)) {
    out_op.storage_source = InstructionStorageSource::kRegister;
    out_op.storage_index = AluInstruction::GetSrcTempReg(reg);
    out_op.is_absolute_value = AluInstruction::IsSrcTempValueAbsolute(reg);
    out_op.storage_addressing_mode = AluInstruction::IsSrcTempRelative(reg)
                                         ? InstructionStorageAddressingMode::kLoopRelative
                                         : InstructionStorageAddressingMode::kAbsolute;
  } else {
    out_op.storage_source = InstructionStorageSource::kConstantFloat;
    out_op.storage_index = reg;
    if (op.IsSrcConstAddressed(i)) {
      if (op.IsConstAddressRegisterRelative()) {
        out_op.storage_addressing_mode = InstructionStorageAddressingMode::kAddressRegisterRelative;
      } else {
        out_op.storage_addressing_mode = InstructionStorageAddressingMode::kLoopRelative;
      }
    } else {
      out_op.storage_addressing_mode = InstructionStorageAddressingMode::kAbsolute;
    }
    out_op.is_absolute_value = op.HasAbsConstants();
  }
  out_op.component_count = swizzle_component_count;
  u32 swizzle = op.GetSrcSwizzle(i);
  if (swizzle_component_count == 1) {
    // Scalar `a` (W).
    out_op.components[0] = GetSwizzledALUSourceComponent(swizzle, 3);
  } else if (swizzle_component_count == 2) {
    // Scalar left-hand `a` (W) and right-hand `b` (X or Z).
    out_op.components[0] = GetSwizzledALUSourceComponent(swizzle, 3);
    out_op.components[1] = GetSwizzledALUSourceComponent(swizzle, scalar_second_component);
  } else if (swizzle_component_count == 3) {
    REX_ASSERT_ALWAYS();
  } else if (swizzle_component_count == 4) {
    for (u32 j = 0; j < swizzle_component_count; ++j) {
      out_op.components[j] = GetSwizzledALUSourceComponent(swizzle, j);
    }
  }
}

bool ParsedALUInstruction::IsVectorOpDefaultNop() const {
  if (vector_opcode != xenos::ucode::AluVectorOpcode::kMax ||
      vector_and_constant_result.original_write_mask || vector_and_constant_result.is_clamped ||
      vector_operands[0].storage_source != InstructionStorageSource::kRegister ||
      vector_operands[0].storage_index != 0 ||
      vector_operands[0].storage_addressing_mode != InstructionStorageAddressingMode::kAbsolute ||
      vector_operands[0].is_negated || vector_operands[0].is_absolute_value ||
      !vector_operands[0].IsStandardSwizzle() ||
      vector_operands[1].storage_source != InstructionStorageSource::kRegister ||
      vector_operands[1].storage_index != 0 ||
      vector_operands[1].storage_addressing_mode != InstructionStorageAddressingMode::kAbsolute ||
      vector_operands[1].is_negated || vector_operands[1].is_absolute_value ||
      !vector_operands[1].IsStandardSwizzle()) {
    return false;
  }
  if (vector_and_constant_result.storage_target == InstructionStorageTarget::kRegister) {
    if (vector_and_constant_result.storage_index != 0 ||
        vector_and_constant_result.storage_addressing_mode !=
            InstructionStorageAddressingMode::kAbsolute) {
      return false;
    }
  } else {
    // In case both vector and scalar operations are nop, still need to write
    // somewhere that it's an export, not mov r0._, r0 + retain_prev r0._.
    // Accurate round trip is possible only if the target is o0 or oC0, because
    // if the total write mask is empty, the XNA assembler forces the
    // destination to be o0/oC0, but this doesn't really matter in this case.
    if (IsScalarOpDefaultNop()) {
      return false;
    }
  }
  return true;
}

void ParseAluInstruction(const AluInstruction& op, xenos::ShaderType shader_type,
                         ParsedALUInstruction& instr) {
  instr.is_predicated = op.IsPredicated();
  instr.predicate_condition = op.GetPredicateCondition();

  bool is_export = op.IsExport();

  InstructionStorageTarget storage_target = InstructionStorageTarget::kRegister;
  u32 storage_index_export = 0;
  if (is_export) {
    storage_target = InstructionStorageTarget::kNone;
    // Both vector and scalar operation export to vector_dest.
    ExportRegister export_register = ExportRegister(op.GetVectorDest());
    if (export_register == ExportRegister::kExportAddress) {
      storage_target = InstructionStorageTarget::kExportAddress;
    } else if (export_register >= ExportRegister::kExportData0 &&
               export_register <= ExportRegister::kExportData4) {
      storage_target = InstructionStorageTarget::kExportData;
      storage_index_export = u32(export_register) - u32(ExportRegister::kExportData0);
    } else if (shader_type == xenos::ShaderType::kVertex) {
      if (export_register >= ExportRegister::kVSInterpolator0 &&
          export_register <= ExportRegister::kVSInterpolator15) {
        storage_target = InstructionStorageTarget::kInterpolator;
        storage_index_export = u32(export_register) - u32(ExportRegister::kVSInterpolator0);
      } else if (export_register == ExportRegister::kVSPosition) {
        storage_target = InstructionStorageTarget::kPosition;
      } else if (export_register == ExportRegister::kVSPointSizeEdgeFlagKillVertex) {
        storage_target = InstructionStorageTarget::kPointSizeEdgeFlagKillVertex;
      }
    } else if (shader_type == xenos::ShaderType::kPixel) {
      if (export_register >= ExportRegister::kPSColor0 &&
          export_register <= ExportRegister::kPSColor3) {
        storage_target = InstructionStorageTarget::kColor;
        storage_index_export = u32(export_register) - u32(ExportRegister::kPSColor0);
      } else if (export_register == ExportRegister::kPSDepth) {
        storage_target = InstructionStorageTarget::kDepth;
      }
    }
    if (storage_target == InstructionStorageTarget::kNone) {
      REX_ASSERT_ALWAYS();
      REXGPU_ERROR(
          "ShaderTranslator::ParseAluInstruction: Unsupported write to export "
          "{}",
          u32(export_register));
    }
  }

  // Vector operation and constant 0/1 writes.

  xenos::ucode::AluVectorOpcode vector_opcode = op.GetVectorOpcode();
  instr.vector_opcode = vector_opcode;
  const xenos::ucode::AluVectorOpcodeTraits& vector_opcode_info =
      xenos::ucode::GetAluVectorOpcodeTraits(vector_opcode);
  instr.vector_opcode_name = vector_opcode_info.name;

  instr.vector_and_constant_result.storage_target = storage_target;
  instr.vector_and_constant_result.storage_addressing_mode =
      InstructionStorageAddressingMode::kAbsolute;
  if (is_export) {
    instr.vector_and_constant_result.storage_index = storage_index_export;
  } else {
    instr.vector_and_constant_result.storage_index = op.GetVectorDest();
    if (op.IsVectorDestRelative()) {
      instr.vector_and_constant_result.storage_addressing_mode =
          InstructionStorageAddressingMode::kLoopRelative;
    }
  }
  instr.vector_and_constant_result.is_clamped = op.IsVectorClamped();
  u32 constant_0_mask = op.GetConstant0WriteMask();
  u32 constant_1_mask = op.GetConstant1WriteMask();
  instr.vector_and_constant_result.original_write_mask =
      op.GetVectorOpResultWriteMask() | constant_0_mask | constant_1_mask;
  for (u32 i = 0; i < 4; ++i) {
    SwizzleSource component = GetSwizzleFromComponentIndex(i);
    if (constant_0_mask & (1 << i)) {
      component = SwizzleSource::k0;
    } else if (constant_1_mask & (1 << i)) {
      component = SwizzleSource::k1;
    }
    instr.vector_and_constant_result.components[i] = component;
  }

  instr.vector_operand_count = vector_opcode_info.GetOperandCount();
  for (u32 i = 0; i < instr.vector_operand_count; ++i) {
    InstructionOperand& vector_operand = instr.vector_operands[i];
    ParseAluInstructionOperand(op, i + 1, 4, vector_operand);
  }

  // Scalar operation.

  xenos::ucode::AluScalarOpcode scalar_opcode = op.GetScalarOpcode();
  instr.scalar_opcode = scalar_opcode;
  const xenos::ucode::AluScalarOpcodeTraits& scalar_opcode_info =
      xenos::ucode::GetAluScalarOpcodeTraits(scalar_opcode);
  instr.scalar_opcode_name = scalar_opcode_info.name;

  instr.scalar_result.storage_target = storage_target;
  instr.scalar_result.storage_addressing_mode = InstructionStorageAddressingMode::kAbsolute;
  if (is_export) {
    instr.scalar_result.storage_index = storage_index_export;
  } else {
    instr.scalar_result.storage_index = op.GetScalarDest();
    if (op.IsScalarDestRelative()) {
      instr.scalar_result.storage_addressing_mode = InstructionStorageAddressingMode::kLoopRelative;
    }
  }
  instr.scalar_result.is_clamped = op.IsScalarClamped();
  instr.scalar_result.original_write_mask = op.GetScalarOpResultWriteMask();
  for (u32 i = 0; i < 4; ++i) {
    instr.scalar_result.components[i] = GetSwizzleFromComponentIndex(i);
  }

  instr.scalar_operand_count = scalar_opcode_info.operand_count;
  if (instr.scalar_operand_count) {
    if (instr.scalar_operand_count == 1) {
      // The scalar operation shares source 3 with the vector operation. If the
      // vector operation uses source 3, the scalar `b` component is Z;
      // otherwise it is X.
      ParseAluInstructionOperand(op, 3, scalar_opcode_info.single_operand_is_two_component ? 2 : 1,
                                 instr.scalar_operands[0],
                                 vector_opcode_info.GetOperandCount() == 3 ? 2 : 0);
    } else {
      // Constant and temporary register.

      bool src3_negate = op.IsSrcNegated(3);
      u32 src3_swizzle = op.GetSrcSwizzle(3);

      // Left-hand constant operand (`a` - W swizzle).
      InstructionOperand& const_op = instr.scalar_operands[0];
      const_op.is_negated = src3_negate;
      const_op.is_absolute_value = op.HasAbsConstants();
      const_op.storage_source = InstructionStorageSource::kConstantFloat;
      const_op.storage_index = op.GetSrcReg(3);
      if (op.IsSrcConstAddressed(3)) {
        if (op.IsConstAddressRegisterRelative()) {
          const_op.storage_addressing_mode =
              InstructionStorageAddressingMode::kAddressRegisterRelative;
        } else {
          const_op.storage_addressing_mode = InstructionStorageAddressingMode::kLoopRelative;
        }
      } else {
        const_op.storage_addressing_mode = InstructionStorageAddressingMode::kAbsolute;
      }
      const_op.component_count = 1;
      const_op.components[0] = GetSwizzledALUSourceComponent(src3_swizzle, 3);

      // Right-hand temporary register operand (`b` - X swizzle).
      InstructionOperand& temp_op = instr.scalar_operands[1];
      temp_op.is_negated = src3_negate;
      temp_op.is_absolute_value = op.HasAbsConstants();
      temp_op.storage_source = InstructionStorageSource::kRegister;
      temp_op.storage_index = op.GetScalarConstRegOpSrcTempReg();
      temp_op.storage_addressing_mode = InstructionStorageAddressingMode::kAbsolute;
      temp_op.component_count = 1;
      temp_op.components[0] = GetSwizzledALUSourceComponent(src3_swizzle, 0);
    }
  }
}

bool ParsedALUInstruction::IsScalarOpDefaultNop() const {
  if (scalar_opcode != xenos::ucode::AluScalarOpcode::kRetainPrev ||
      scalar_result.original_write_mask || scalar_result.is_clamped) {
    return false;
  }
  if (scalar_result.storage_target == InstructionStorageTarget::kRegister) {
    if (scalar_result.storage_index != 0 ||
        scalar_result.storage_addressing_mode != InstructionStorageAddressingMode::kAbsolute) {
      return false;
    }
  }
  // For exports, if both are nop, the vector operation will be kept to state in
  // the microcode that the destination in the microcode is an export.
  return true;
}

bool ParsedALUInstruction::IsNop() const {
  return scalar_opcode == xenos::ucode::AluScalarOpcode::kRetainPrev &&
         !scalar_result.GetUsedWriteMask() && !vector_and_constant_result.GetUsedWriteMask() &&
         !xenos::ucode::GetAluVectorOpcodeTraits(vector_opcode).changed_state;
}

u32 ParsedALUInstruction::GetMemExportStreamConstant() const {
  if (vector_and_constant_result.storage_target == InstructionStorageTarget::kExportAddress &&
      vector_opcode == xenos::ucode::AluVectorOpcode::kMad &&
      vector_and_constant_result.GetUsedResultComponents() == 0b1111 &&
      !vector_and_constant_result.is_clamped &&
      vector_operands[2].storage_source == InstructionStorageSource::kConstantFloat &&
      vector_operands[2].storage_addressing_mode == InstructionStorageAddressingMode::kAbsolute &&
      vector_operands[2].IsStandardSwizzle() && !vector_operands[2].is_negated &&
      !vector_operands[2].is_absolute_value) {
    return vector_operands[2].storage_index;
  }
  return UINT32_MAX;
}

}  // namespace rex::gpu
