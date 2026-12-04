#pragma once

using namespace rex::xenos;

// Helper function to get constant type name for debug markers.
inline const char* GetConstantTypeName(u32 type) {
  switch (type) {
    case 0:
      return "ALU";
    case 1:
      return "FETCH";
    case 2:
      return "BOOL";
    case 3:
      return "LOOP";
    case 4:
      return "REGISTERS";
    default:
      return "UNKNOWN";
  }
}

// Helper function to get event name for debug markers.
inline const char* GetEventName(u32 event) {
  switch (event) {
    case 0:
      return "VS_DEALLOC";
    case 1:
      return "PS_DEALLOC";
    case 2:
      return "VS_DONE_TS";
    case 3:
      return "PS_DONE_TS";
    case 4:
      return "CACHE_FLUSH_TS";
    case 5:
      return "CONTEXT_DONE";
    case 6:
      return "CACHE_FLUSH";
    case 7:
      return "VIZQUERY_START";
    case 8:
      return "VIZQUERY_END";
    case 9:
      return "SC_WAIT_WC";
    case 10:
      return "MPASS_PS_CP_REFETCH";
    case 11:
      return "MPASS_PS_RST_START";
    case 12:
      return "MPASS_PS_INCR_START";
    case 13:
      return "RST_PIX_CNT";
    case 14:
      return "RST_VTX_CNT";
    case 15:
      return "TILE_FLUSH";
    case 20:
      return "CACHE_FLUSH_AND_INV_TS";
    case 21:
      return "ZPASS_DONE";
    case 22:
      return "CACHE_FLUSH_AND_INV";
    case 23:
      return "PERFCOUNTER_START";
    case 24:
      return "PERFCOUNTER_STOP";
    case 25:
      return "SCREEN_EXT_INIT";
    case 26:
      return "SCREEN_EXT_RPT";
    case 27:
      return "VS_FETCH_DONE_TS";
    default:
      return "UNKNOWN";
  }
}
void COMMAND_PROCESSOR::ExecuteIndirectBuffer(u32 ptr, u32 count) REX_RESTRICT_VAR {
  REX_PROFILE_SCOPE("gpu");

  if (count != 0) {
    memory::RingBuffer old_reader = reader_;

    // Execute commands!
    new (&reader_)
        memory::RingBuffer(GetPhysicalToEndForWrite<u8>(*memory_, ptr), count * sizeof(u32));
    reader_.SetWriteOffset(count * sizeof(u32));
    // prefetch the wraparound range
    // it likely is already in L3 cache, but in a zen system it may be another
    // chiplets l3
    reader_.BeginPrefetchedRead<swcache::PrefetchTag::Level2>(
        COMMAND_PROCESSOR::GetCurrentRingReadCount());
    do {
      if (COMMAND_PROCESSOR::ExecutePacket()) {
        continue;
      } else {
        // Return up a level if we encounter a bad packet. A wait that shutdown cut short is not
        // one.
        if (worker_running_) {
          REXGPU_ERROR("**** INDIRECT RINGBUFFER: Failed to execute packet.");
          REX_ASSERT_ALWAYS();
        }
        break;
      }
    } while (reader_.GetReadCount());

    reader_ = old_reader;
  } else {
    // rare, but i've seen it happen! (and then a division by 0 occurs)
    return;
  }
}

bool COMMAND_PROCESSOR::ExecutePacket() {
  const u32 packet = reader_.ReadAndSwap<u32>();
  const u32 packet_type = packet >> 30;

  REX_LIKELY_IF(packet && packet != 0x0BADF00D) {
    REX_LIKELY_IF((packet != 0xCDCDCDCD)) {
    actually_execute_packet:
      // chrispy: reorder checks by probability
      REX_LIKELY_IF(packet_type == 3) {
        return COMMAND_PROCESSOR::ExecutePacketType3(packet);
      }
      else {
        if (packet_type == 0) {  // dont know whether 0 or 1 are the next most frequent
          return COMMAND_PROCESSOR::ExecutePacketType0(packet);
        } else {
          if (packet_type == 1) {
            return COMMAND_PROCESSOR::ExecutePacketType1(packet);
          } else {
            // originally there was a default case that msvc couldn't optimize
            // away because it doesnt have value range analysis but in reality
            // there is no default, a uint32_t >> 30 only has 4 possible values
            // and all are covered here
            // return COMMAND_PROCESSOR::ExecutePacketType2(packet);
            // executepackettype2 is identical
            goto handle_bad_packet;
          }
        }
      }
    }
    else {
      REXGPU_WARN("GPU packet is CDCDCDCD - probably read uninitialized memory!");
      goto actually_execute_packet;
    }
  }
  else {
  handle_bad_packet:
    return true;
  }
}
REX_NOINLINE
REX_COLD
bool COMMAND_PROCESSOR::ExecutePacketType0_CountOverflow(u32 count) {
  REXGPU_ERROR("ExecutePacketType0 overflow (read count {:08X}, packet count {:08X})",
               COMMAND_PROCESSOR::GetCurrentRingReadCount(), count * sizeof(u32));
  return false;
}
/*
    Todo: optimize this function this one along with execute packet type III are
   the most frequently called functions for PM4
*/
REX_NOINLINE
bool COMMAND_PROCESSOR::ExecutePacketType0(u32 packet) REX_RESTRICT_VAR {
  // Type-0 packet.
  // Write count registers in sequence to the registers starting at
  // (base_index << 2).

  u32 count = ((packet >> 16) & 0x3FFF) + 1;

  if (COMMAND_PROCESSOR::GetCurrentRingReadCount() >= count * sizeof(u32)) {
    u32 base_index = (packet & 0x7FFF);
    u32 write_one_reg = (packet >> 15) & 0x1;

    if (!write_one_reg) {
      COMMAND_PROCESSOR::WriteRegisterRangeFromRing(&reader_, base_index, count);

    } else {
      COMMAND_PROCESSOR::WriteOneRegisterFromRing(base_index, count);
    }

    return true;
  } else {
    return COMMAND_PROCESSOR::ExecutePacketType0_CountOverflow(count);
  }
}
REX_NOINLINE
bool COMMAND_PROCESSOR::ExecutePacketType1(u32 packet) REX_RESTRICT_VAR {
  // Type-1 packet.
  // Contains two registers of data. Type-0 should be more common.
  u32 reg_index_1 = packet & 0x7FF;
  u32 reg_index_2 = (packet >> 11) & 0x7FF;
  u32 reg_data_1 = reader_.ReadAndSwap<u32>();
  u32 reg_data_2 = reader_.ReadAndSwap<u32>();
  COMMAND_PROCESSOR::WriteRegister(reg_index_1, reg_data_1);
  COMMAND_PROCESSOR::WriteRegister(reg_index_2, reg_data_2);
  return true;
}

bool COMMAND_PROCESSOR::ExecutePacketType2([[maybe_unused]] u32 packet) REX_RESTRICT_VAR {
  // Type-2 packet.
  // No-op. Do nothing.
  return true;
}
REX_FORCEINLINE
u32 COMMAND_PROCESSOR::GetCurrentRingReadCount() {
  return reader_.GetReadCount();
}
REX_NOINLINE
REX_COLD
bool COMMAND_PROCESSOR::ExecutePacketType3_CountOverflow(u32 count) {
  REXGPU_ERROR("ExecutePacketType3 overflow (read count {:08X}, packet count {:08X})",
               COMMAND_PROCESSOR::GetCurrentRingReadCount(), count * sizeof(u32));
  return false;
}
REX_NOINLINE
bool COMMAND_PROCESSOR::ExecutePacketType3(u32 packet) REX_RESTRICT_VAR {
  // Type-3 packet.
  u32 opcode = (packet >> 8) & 0x7F;
  u32 count = ((packet >> 16) & 0x3FFF) + 1;
  auto data_start_offset = reader_.GetReadOffset();

  if (COMMAND_PROCESSOR::GetCurrentRingReadCount() >= count * sizeof(u32)) {
    // To handle nesting behavior when tracing we special case indirect buffers.
    if (opcode == PM4_INDIRECT_BUFFER) {
    } else {
    }

    // & 1 == predicate - when set, we do bin check to see if we should execute
    // the packet. Only type 3 packets are affected.
    // We also skip predicated swaps, as they are never valid (probably?).
    if (packet & 1) {
      bool any_pass = (bin_select_ & bin_mask_) != 0;
      if (!any_pass || opcode == PM4_XE_SWAP) {
        reader_.AdvanceRead(count * sizeof(u32));
        return true;
      }
    }

    bool result = false;
    switch (opcode) {
      case PM4_ME_INIT:
        result = COMMAND_PROCESSOR::ExecutePacketType3_ME_INIT(packet, count);
        break;
      case PM4_NOP:
        result = COMMAND_PROCESSOR::ExecutePacketType3_NOP(packet, count);
        break;
      case PM4_INTERRUPT:
        result = COMMAND_PROCESSOR::ExecutePacketType3_INTERRUPT(packet, count);
        break;
      case PM4_XE_SWAP:
        result = COMMAND_PROCESSOR::ExecutePacketType3_XE_SWAP(packet, count);
        break;
      case PM4_XE_SET_SCALER:
        result = COMMAND_PROCESSOR::ExecutePacketType3_XE_SET_SCALER(packet, count);
        break;
      case PM4_INDIRECT_BUFFER:
      case PM4_INDIRECT_BUFFER_PFD:
        result = COMMAND_PROCESSOR::ExecutePacketType3_INDIRECT_BUFFER(packet, count);
        break;
      case PM4_WAIT_REG_MEM:
        result = COMMAND_PROCESSOR::ExecutePacketType3_WAIT_REG_MEM(packet, count);
        break;
      case PM4_REG_RMW:
        result = COMMAND_PROCESSOR::ExecutePacketType3_REG_RMW(packet, count);
        break;
      case PM4_REG_TO_MEM:
        result = COMMAND_PROCESSOR::ExecutePacketType3_REG_TO_MEM(packet, count);
        break;
      case PM4_MEM_WRITE:
        result = COMMAND_PROCESSOR::ExecutePacketType3_MEM_WRITE(packet, count);
        break;
      case PM4_COND_WRITE:
        result = COMMAND_PROCESSOR::ExecutePacketType3_COND_WRITE(packet, count);
        break;
      case PM4_EVENT_WRITE:
        result = COMMAND_PROCESSOR::ExecutePacketType3_EVENT_WRITE(packet, count);
        break;
      case PM4_EVENT_WRITE_SHD:
      // Cache flush done event. Same initiator/address/value layout as SHD.
      case PM4_EVENT_WRITE_CFL:
        result = COMMAND_PROCESSOR::ExecutePacketType3_EVENT_WRITE_SHD(packet, count);
        break;
      case PM4_EVENT_WRITE_EXT:
        result = COMMAND_PROCESSOR::ExecutePacketType3_EVENT_WRITE_EXT(packet, count);
        break;
      case PM4_EVENT_WRITE_ZPD:
        result = COMMAND_PROCESSOR::ExecutePacketType3_EVENT_WRITE_ZPD(packet, count);
        break;
      case PM4_DRAW_INDX:
        result = COMMAND_PROCESSOR::ExecutePacketType3_DRAW_INDX(packet, count);
        break;
      case PM4_DRAW_INDX_2:
        result = COMMAND_PROCESSOR::ExecutePacketType3_DRAW_INDX_2(packet, count);
        break;
      case PM4_SET_CONSTANT:
        result = COMMAND_PROCESSOR::ExecutePacketType3_SET_CONSTANT(packet, count);
        break;
      case PM4_SET_CONSTANT2:
        result = COMMAND_PROCESSOR::ExecutePacketType3_SET_CONSTANT2(packet, count);
        break;
      case PM4_LOAD_ALU_CONSTANT:
        result = COMMAND_PROCESSOR::ExecutePacketType3_LOAD_ALU_CONSTANT(packet, count);
        break;
      case PM4_SET_SHADER_CONSTANTS:
        result = COMMAND_PROCESSOR::ExecutePacketType3_SET_SHADER_CONSTANTS(packet, count);
        break;
      case PM4_IM_LOAD:
        result = COMMAND_PROCESSOR::ExecutePacketType3_IM_LOAD(packet, count);
        break;
      case PM4_IM_LOAD_IMMEDIATE:
        result = COMMAND_PROCESSOR::ExecutePacketType3_IM_LOAD_IMMEDIATE(packet, count);
        break;
      case PM4_INVALIDATE_STATE:
        result = COMMAND_PROCESSOR::ExecutePacketType3_INVALIDATE_STATE(packet, count);
        break;
      case PM4_VIZ_QUERY:
        result = COMMAND_PROCESSOR::ExecutePacketType3_VIZ_QUERY(packet, count);
        break;

      case PM4_SET_BIN_MASK_LO: {
        u32 value = reader_.ReadAndSwap<u32>();
        if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
          COMMAND_PROCESSOR::InsertDebugMarker("PM4_SET_BIN_MASK_LO: 0x%08X", value);
        }
        bin_mask_ = (bin_mask_ & 0xFFFFFFFF00000000ull) | value;
        result = true;
      } break;
      case PM4_SET_BIN_MASK_HI: {
        u32 value = reader_.ReadAndSwap<u32>();
        if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
          COMMAND_PROCESSOR::InsertDebugMarker("PM4_SET_BIN_MASK_HI: 0x%08X", value);
        }
        bin_mask_ = (bin_mask_ & 0xFFFFFFFFull) | (static_cast<u64>(value) << 32);
        result = true;
      } break;
      case PM4_SET_BIN_SELECT_LO: {
        u32 value = reader_.ReadAndSwap<u32>();
        if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
          COMMAND_PROCESSOR::InsertDebugMarker("PM4_SET_BIN_SELECT_LO: 0x%08X", value);
        }
        bin_select_ = (bin_select_ & 0xFFFFFFFF00000000ull) | value;
        result = true;
      } break;
      case PM4_SET_BIN_SELECT_HI: {
        u32 value = reader_.ReadAndSwap<u32>();
        if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
          COMMAND_PROCESSOR::InsertDebugMarker("PM4_SET_BIN_SELECT_HI: 0x%08X", value);
        }
        bin_select_ = (bin_select_ & 0xFFFFFFFFull) | (static_cast<u64>(value) << 32);
        result = true;
      } break;
      case PM4_SET_BIN_MASK: {
        REX_ASSERT(count == 2);
        u64 val_hi = reader_.ReadAndSwap<u32>();
        u64 val_lo = reader_.ReadAndSwap<u32>();
        if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
          COMMAND_PROCESSOR::InsertDebugMarker("PM4_SET_BIN_MASK: 0x%08X%08X", u32(val_hi),
                                               u32(val_lo));
        }
        bin_mask_ = (val_hi << 32) | val_lo;
        result = true;
      } break;
      case PM4_SET_BIN_SELECT: {
        REX_ASSERT(count == 2);
        u64 val_hi = reader_.ReadAndSwap<u32>();
        u64 val_lo = reader_.ReadAndSwap<u32>();
        if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
          COMMAND_PROCESSOR::InsertDebugMarker("PM4_SET_BIN_SELECT: 0x%08X%08X", u32(val_hi),
                                               u32(val_lo));
        }
        bin_select_ = (val_hi << 32) | val_lo;
        result = true;
      } break;
      case PM4_CONTEXT_UPDATE: {
        REX_ASSERT(count == 1);
        u32 value = reader_.ReadAndSwap<u32>();
        if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
          COMMAND_PROCESSOR::InsertDebugMarker("PM4_CONTEXT_UPDATE: 0x%08X", value);
        }
        REXGPU_DEBUG("GPU context update = {:08X}", value);
        REX_ASSERT(value == 0);
        result = true;
        break;
      }
      case PM4_WAIT_IB_PFD_COMPLETE: {
        // Waits for earlier INDIRECT_BUFFER_PFD base and size writes.
        // No wait is needed since we process indirect buffers synchronously.
        reader_.AdvanceRead(count * sizeof(u32));
        result = true;
        break;
      }
      case PM4_WAIT_FOR_IDLE: {
        // This opcode is used by 5454084E while going / being ingame.
        REX_ASSERT(count == 1);
        u32 value = reader_.ReadAndSwap<u32>();
        if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
          COMMAND_PROCESSOR::InsertDebugMarker("PM4_WAIT_FOR_IDLE: 0x%08X", value);
        }
        REXGPU_DEBUG("GPU wait for idle = {:08X}", value);
        // Writes after this have to land after the GPU's work before it.
        COMMAND_PROCESSOR::AwaitHeldSignalsAndMemexport();
        result = true;
        break;
      }

      default:
        return COMMAND_PROCESSOR::HitUnimplementedOpcode(opcode, count);
    }

    REX_ASSERT(reader_.GetReadOffset() ==
               (data_start_offset + (count * sizeof(u32))) % reader_.GetCapacity());
    return result;
  } else {
    return COMMAND_PROCESSOR::ExecutePacketType3_CountOverflow(count);
  }
}

REX_NOINLINE
REX_COLD
bool COMMAND_PROCESSOR::HitUnimplementedOpcode(u32 opcode, u32 count) REX_RESTRICT_VAR {
  REXGPU_DEBUG("Unimplemented GPU OPCODE: 0x{:02X}\t\tCOUNT: {}\n", opcode, count);
  REX_ASSERT_ALWAYS();
  reader_.AdvanceRead(count * sizeof(u32));
  return false;
}
REX_NOINLINE
bool COMMAND_PROCESSOR::ExecutePacketType3_ME_INIT([[maybe_unused]] u32 packet,
                                                   u32 count) REX_RESTRICT_VAR {
  // initialize CP's micro-engine
  if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
    COMMAND_PROCESSOR::InsertDebugMarker("PM4_ME_INIT: %u dwords", count);
  }
  me_bin_.resize(count);
  for (u32 i = 0; i < count; i++) {
    me_bin_[i] = reader_.ReadAndSwap<u32>();
  }
  return true;
}

bool COMMAND_PROCESSOR::ExecutePacketType3_NOP([[maybe_unused]] u32 packet,
                                               u32 count) REX_RESTRICT_VAR {
  // skip N 32-bit words to get to the next packet
  // No-op, ignore some data.
  reader_.AdvanceRead(count * sizeof(u32));
  return true;
}
REX_NOINLINE
bool COMMAND_PROCESSOR::ExecutePacketType3_INTERRUPT([[maybe_unused]] u32 packet,
                                                     [[maybe_unused]] u32 count) REX_RESTRICT_VAR {
  REX_PROFILE_SCOPE("gpu");

  // generate interrupt from the command stream
  u32 cpu_mask = reader_.ReadAndSwap<u32>();

  if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
    COMMAND_PROCESSOR::InsertDebugMarker("PM4_INTERRUPT: cpu_mask=0x%02X", cpu_mask);
  }

  // The handler runs as if everything before this point in the command stream
  // is done, export output reaching guest RAM included.
  COMMAND_PROCESSOR::SubmitResolvesForGuestSync();
  COMMAND_PROCESSOR::DispatchGuestInterrupt(cpu_mask);
  return true;
}
REX_NOINLINE
bool COMMAND_PROCESSOR::ExecutePacketType3_XE_SWAP([[maybe_unused]] u32 packet,
                                                   u32 count) REX_RESTRICT_VAR {
  REX_PROFILE_SCOPE("gpu");

  REX_PROFILE_FRAME();

  // Xenia-specific VdSwap hook.
  // VdSwap will post this to tell us we need to swap the screen/fire an
  // interrupt.
  // 63 words here, but only the first has any data.
  u32 magic = reader_.ReadAndSwap<memory::FourCCT>();
  REX_ASSERT(magic == kSwapSignature);

  // TODO(benvanik): only swap frontbuffer ptr.
  u32 frontbuffer_ptr = reader_.ReadAndSwap<u32>();
  u32 frontbuffer_width = reader_.ReadAndSwap<u32>();
  u32 frontbuffer_height = reader_.ReadAndSwap<u32>();
  u32 read_count = 4;
  // Traces recorded before the color space was added end here.
  swap_color_space_ = 0;
  if (count > read_count) {
    swap_color_space_ = reader_.ReadAndSwap<u32>();
    ++read_count;
  }
  reader_.AdvanceRead((count - read_count) * sizeof(u32));

  if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
    COMMAND_PROCESSOR::InsertDebugMarker("PM4_XE_SWAP: 0x%08X %ux%u", frontbuffer_ptr,
                                         frontbuffer_width, frontbuffer_height);
  }

  std::memcpy(
      swap_fetch_,
      &register_file_->values[std::to_underlying(xenos::Register::SHADER_CONSTANT_FETCH_00_0)],
      sizeof(swap_fetch_));
  swap_frontbuffer_ptr_ = frontbuffer_ptr;
  swap_frontbuffer_width_ = frontbuffer_width;
  swap_frontbuffer_height_ = frontbuffer_height;
  COMMAND_PROCESSOR::IssueScalerSwap();
  swap_representable_ = true;
  graphics_system_->NotifySwap();

  // Apply host frame rate limiting (separate from guest vblank timing)

  return true;
}

REX_NOINLINE
bool COMMAND_PROCESSOR::ExecutePacketType3_XE_SET_SCALER([[maybe_unused]] u32 packet,
                                                         u32 count) REX_RESTRICT_VAR {
  // Xenia-specific VdInitializeScalerCommandBuffer hook.
  if (count < 3) {
    reader_.AdvanceRead(count * sizeof(u32));
    return true;
  }
  u32 magic = reader_.ReadAndSwap<memory::FourCCT>();
  u32 source_xy = reader_.ReadAndSwap<u32>();
  u32 source_wh = reader_.ReadAndSwap<u32>();
  reader_.AdvanceRead((count - 3) * sizeof(u32));
  if (magic != kScalerSignature) {
    return true;
  }
  u32 source_width = 0;
  u32 source_height = 0;
  if (source_xy) {
    // A tiled front buffer can't be offset through its fetch constant.
    REXGPU_WARN("Scaler source offset {},{} is not supported", source_xy >> 16, source_xy & 0xFFFF);
  } else {
    source_width = source_wh >> 16;
    source_height = source_wh & 0xFFFF;
  }
  if (source_width == scaler_source_width_ && source_height == scaler_source_height_) {
    return true;
  }
  scaler_source_width_ = source_width;
  scaler_source_height_ = source_height;
  REXGPU_DEBUG("PM4_XE_SET_SCALER: source {}x{}", source_width, source_height);
  // A scaler change applies to the swap emitted just before it.
  if (swap_representable_) {
    COMMAND_PROCESSOR::IssueScalerSwap();
  }
  return true;
}

REX_NOINLINE
void COMMAND_PROCESSOR::IssueScalerSwap() REX_RESTRICT_VAR {
  // The scaler scans out only its source rect, so fetch constant 0 holds the
  // swap's front buffer cut down to it while the swap is issued.
  u32* fetch_registers =
      &register_file_->values[std::to_underlying(xenos::Register::SHADER_CONSTANT_FETCH_00_0)];
  u32 current_fetch[6];
  std::memcpy(current_fetch, fetch_registers, sizeof(current_fetch));
  std::memcpy(fetch_registers, swap_fetch_, sizeof(swap_fetch_));
  u32 width = swap_frontbuffer_width_;
  u32 height = swap_frontbuffer_height_;
  if (scaler_source_width_ && scaler_source_height_) {
    xenos::TextureFetch fetch = register_file_->GetTextureFetch(0);
    u32 fetch_width = u32(fetch.size_2d.width) + 1;
    u32 fetch_height = u32(fetch.size_2d.height) + 1;
    u32 crop_width = std::min(fetch_width, scaler_source_width_);
    u32 crop_height = std::min(fetch_height, scaler_source_height_);
    if (crop_width != fetch_width || crop_height != fetch_height) {
      fetch.size_2d.width = crop_width - 1;
      fetch.size_2d.height = crop_height - 1;
      fetch_registers[2] = fetch.dword_2;
      width = crop_width;
      height = crop_height;
    }
  }
  COMMAND_PROCESSOR::IssueSwap(swap_frontbuffer_ptr_, width, height);
  std::memcpy(fetch_registers, current_fetch, sizeof(current_fetch));
}

bool COMMAND_PROCESSOR::ExecutePacketType3_INDIRECT_BUFFER(
    [[maybe_unused]] u32 packet, [[maybe_unused]] u32 count) REX_RESTRICT_VAR {
  // indirect buffer dispatch
  u32 list_ptr = CPUToGPU(reader_.ReadAndSwap<u32>());
  u32 list_length = reader_.ReadAndSwap<u32>();
  REX_ASSERT(!(list_length & ~0xFFFFF));
  list_length &= 0xFFFFF;

  if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
    COMMAND_PROCESSOR::InsertDebugMarker("PM4_INDIRECT_BUFFER: 0x%08X (%u)", list_ptr, list_length);
  }

  COMMAND_PROCESSOR::ExecuteIndirectBuffer(GPUToCPU(list_ptr), list_length);
  return true;
}

/*
        chrispy: this is fine to inline, as a noinline function it compiled down
   to 54 bytes
*/
static bool MatchValueAndRef(u32 value, u32 ref, u32 wait_info) {
  // smaller code is generated than the #else path, although whether it is
  // faster i do not know. i don't think games do an enormous number of
  // cond_write though, so we have picked the path with the smaller codegen. we
  // do technically have more instructions executed vs the switch case method,
  // but we have no mispredicts and most of our instructions are 0.25/0.3
  // throughput
  return ((((value < ref) << 1) | ((value <= ref) << 2) | ((value == ref) << 3) |
           ((value != ref) << 4) | ((value >= ref) << 5) | ((value > ref) << 6) | (1 << 7)) >>
          (wait_info & 7)) &
         1;
}
REX_NOINLINE
bool COMMAND_PROCESSOR::ExecutePacketType3_WAIT_REG_MEM(
    [[maybe_unused]] u32 packet, [[maybe_unused]] u32 count) REX_RESTRICT_VAR {
  REX_PROFILE_SCOPE("gpu");

  // wait until a register or memory location is a specific value
  u32 wait_info = reader_.ReadAndSwap<u32>();
  u32 poll_reg_addr = reader_.ReadAndSwap<u32>();
  u32 ref = reader_.ReadAndSwap<u32>();
  u32 mask = reader_.ReadAndSwap<u32>();
  u32 wait = reader_.ReadAndSwap<u32>();

  bool is_memory = (wait_info & 0x10) != 0;

  if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
    COMMAND_PROCESSOR::InsertDebugMarker("PM4_WAIT_REG_MEM: %s 0x%08X ref=0x%08X mask=0x%08X",
                                         is_memory ? "mem" : "reg", poll_reg_addr, ref, mask);
  }
  bool matched = false;
  // Don't read what a held-back fence is yet to write there.
  if (is_memory) {
    COMMAND_PROCESSOR::AwaitHeldSignalsWriting(poll_reg_addr & ~u32(0x3));
  }

  // Yields first, then sleeps up to a millisecond, so a long wait doesn't take a core.
  u32 attempts = 0;
  const auto back_off = [&attempts] {
    constexpr u32 kYields = 16;
    constexpr u32 kLongestSleepMicroseconds = 1000;
    if (attempts < kYields) {
      rex::platform::MaybeYield();
    } else {
      const u32 doublings = std::min<u32>(attempts - kYields, 5);
      rex::platform::SleepFor(
          std::chrono::microseconds(std::min<u32>(kLongestSleepMicroseconds, 50u << doublings)));
    }
    ++attempts;
  };
  do {
    u32 value;
    if (is_memory) {
      value = xenos::GPUSwap(LoadAcquire(*memory_, poll_reg_addr & ~u32(0x3)),
                             static_cast<xenos::Endian>(poll_reg_addr & 0x3));
    } else {
      value = COMMAND_PROCESSOR::ReadRegisterValue(poll_reg_addr);
      if (poll_reg_addr == std::to_underlying(xenos::Register::COHER_STATUS_HOST)) {
        // A pending request (non-zero status, cleared by MakeCoherent) is the
        // guest asking for a range to be made visible to it, so awaited export
        // output landing there has to have reached guest RAM first.
        if (register_file_->values[std::to_underlying(xenos::Register::COHER_STATUS_HOST)]) {
          COMMAND_PROCESSOR::AwaitMemexportForCoherency(
              register_file_->values[std::to_underlying(xenos::Register::COHER_BASE_HOST)],
              register_file_->values[std::to_underlying(xenos::Register::COHER_SIZE_HOST)]);
        }
        MakeCoherent();
        value = COMMAND_PROCESSOR::ReadRegisterValue(poll_reg_addr);
      }
    }
    matched = MatchValueAndRef(value & mask, ref, wait_info);

    if (!matched) {
      // The guest may be waiting for a held-back signal before it writes what
      // this waits for. Checked again before waiting if any was performed.
      if (!held_guest_signals_.empty()) {
        size_t held_count = held_guest_signals_.size();
        COMMAND_PROCESSOR::SubmitHeldSignals();
        if (held_guest_signals_.size() != held_count) {
          continue;
        }
      }
      PrepareForWait(is_memory, poll_reg_addr, attempts);
      back_off();
      if (wait >= 0x100) {
        rex::platform::SyncMemory();
      }
      ReturnFromWait(is_memory, poll_reg_addr, attempts);
      if (!worker_running_) {
        // Short-circuited exit.
        return false;
      }
    }
  } while (!matched);

  return true;
}
REX_NOINLINE
bool COMMAND_PROCESSOR::ExecutePacketType3_REG_RMW([[maybe_unused]] u32 packet,
                                                   [[maybe_unused]] u32 count) REX_RESTRICT_VAR {
  // register read/modify/write
  // ? (used during shader upload and edram setup)
  u32 rmw_info = reader_.ReadAndSwap<u32>();
  u32 and_mask = reader_.ReadAndSwap<u32>();
  u32 or_mask = reader_.ReadAndSwap<u32>();

  if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
    COMMAND_PROCESSOR::InsertDebugMarker("PM4_REG_RMW: reg[0x%04X] &=0x%08X |=0x%08X",
                                         rmw_info & 0x1FFF, and_mask, or_mask);
  }

  u32 value = register_file_->values[rmw_info & 0x1FFF];
  if ((rmw_info >> 31) & 0x1) {
    // & reg
    value &= register_file_->values[and_mask & 0x1FFF];
  } else {
    // & imm
    value &= and_mask;
  }
  if ((rmw_info >> 30) & 0x1) {
    // | reg
    value |= register_file_->values[or_mask & 0x1FFF];
  } else {
    // | imm
    value |= or_mask;
  }
  COMMAND_PROCESSOR::WriteRegister(rmw_info & 0x1FFF, value);
  return true;
}

bool COMMAND_PROCESSOR::ExecutePacketType3_REG_TO_MEM([[maybe_unused]] u32 packet,
                                                      [[maybe_unused]] u32 count) REX_RESTRICT_VAR {
  // Copy Register to Memory (?)
  // Count is 2, assuming a Register Addr and a Memory Addr.

  u32 reg_addr = reader_.ReadAndSwap<u32>();
  u32 mem_addr = reader_.ReadAndSwap<u32>();

  if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
    COMMAND_PROCESSOR::InsertDebugMarker("PM4_REG_TO_MEM: reg[0x%04X] -> 0x%08X", reg_addr,
                                         mem_addr & ~0x3);
  }

  u32 reg_val;

  reg_val = COMMAND_PROCESSOR::ReadRegisterValue(reg_addr);

  auto endianness = static_cast<xenos::Endian>(mem_addr & 0x3);
  mem_addr &= ~0x3;
  reg_val = GPUSwap(reg_val, endianness);
  StoreRelease(*memory_, mem_addr, reg_val);

  return true;
}
REX_NOINLINE
bool COMMAND_PROCESSOR::ExecutePacketType3_MEM_WRITE([[maybe_unused]] u32 packet,
                                                     u32 count) REX_RESTRICT_VAR {
  u32 write_addr = reader_.ReadAndSwap<u32>();

  if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
    COMMAND_PROCESSOR::InsertDebugMarker("PM4_MEM_WRITE: 0x%08X (%u dwords)", write_addr & ~0x3,
                                         count - 1);
  }
  COMMAND_PROCESSOR::SubmitResolvesForGuestSync();

  for (u32 i = 0; i < count - 1; i++) {
    u32 write_data = reader_.ReadAndSwap<u32>();

    auto endianness = static_cast<xenos::Endian>(write_addr & 0x3);
    auto addr = write_addr & ~0x3;
    write_data = GPUSwap(write_data, endianness);
    StoreRelease(*memory_, addr, write_data);
    write_addr += 4;
  }

  return true;
}
REX_NOINLINE
bool COMMAND_PROCESSOR::ExecutePacketType3_COND_WRITE([[maybe_unused]] u32 packet,
                                                      [[maybe_unused]] u32 count) REX_RESTRICT_VAR {
  // conditional write to memory or register
  u32 wait_info = reader_.ReadAndSwap<u32>();
  u32 poll_reg_addr = reader_.ReadAndSwap<u32>();
  u32 ref = reader_.ReadAndSwap<u32>();
  u32 mask = reader_.ReadAndSwap<u32>();
  u32 write_reg_addr = reader_.ReadAndSwap<u32>();
  u32 write_data = reader_.ReadAndSwap<u32>();

  if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
    bool poll_memory = (wait_info & 0x10) != 0;
    bool write_memory = (wait_info & 0x100) != 0;
    COMMAND_PROCESSOR::InsertDebugMarker("PM4_COND_WRITE: poll %s 0x%08X -> write %s 0x%08X",
                                         poll_memory ? "mem" : "reg", poll_reg_addr,
                                         write_memory ? "mem" : "reg", write_reg_addr);
  }

  u32 value;
  if (wait_info & 0x10) {
    // Memory, which a held-back fence may be yet to write.
    auto endianness = static_cast<xenos::Endian>(poll_reg_addr & 0x3);
    poll_reg_addr &= ~0x3;
    COMMAND_PROCESSOR::AwaitHeldSignalsWriting(poll_reg_addr);
    value = LoadAcquire(*memory_, poll_reg_addr);
    value = GPUSwap(value, endianness);
  } else {
    // Register.
    value = COMMAND_PROCESSOR::ReadRegisterValue(poll_reg_addr);
  }
  bool matched = MatchValueAndRef(value & mask, ref, wait_info);

  if (matched) {
    // Write.
    if (wait_info & 0x100) {
      // Memory.
      COMMAND_PROCESSOR::SubmitResolvesForGuestSync();
      auto endianness = static_cast<xenos::Endian>(write_reg_addr & 0x3);
      write_reg_addr &= ~0x3;
      write_data = GPUSwap(write_data, endianness);
      StoreRelease(*memory_, write_reg_addr, write_data);
    } else {
      // Register.
      COMMAND_PROCESSOR::WriteRegister(write_reg_addr, write_data);
    }
  }
  return true;
}
REX_FORCEINLINE
void COMMAND_PROCESSOR::WriteEventInitiator(u32 value) REX_RESTRICT_VAR {
  register_file_->values[std::to_underlying(xenos::Register::VGT_EVENT_INITIATOR)] = value;
}
bool COMMAND_PROCESSOR::ExecutePacketType3_EVENT_WRITE([[maybe_unused]] u32 packet,
                                                       u32 count) REX_RESTRICT_VAR {
  // generate an event that creates a write to memory when completed
  u32 initiator = reader_.ReadAndSwap<u32>();
  u32 event_type = initiator & 0x3f;

  if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
    COMMAND_PROCESSOR::InsertDebugMarker("PM4_EVENT_WRITE: %s", GetEventName(event_type));
  }

  // Writeback initiator.
  COMMAND_PROCESSOR::WriteEventInitiator(event_type);
  if (count == 1) {
    // Just an event flag? Where does this write?
  } else {
    // Write to an address.
    REX_ASSERT_ALWAYS();
    reader_.AdvanceRead((count - 1) * sizeof(u32));
  }
  return true;
}
REX_NOINLINE
bool COMMAND_PROCESSOR::ExecutePacketType3_EVENT_WRITE_SHD(
    [[maybe_unused]] u32 packet, [[maybe_unused]] u32 count) REX_RESTRICT_VAR {
  // generate a VS|PS_done event
  u32 initiator = reader_.ReadAndSwap<u32>();
  u32 address = reader_.ReadAndSwap<u32>();
  u32 value = reader_.ReadAndSwap<u32>();
  u32 event_type = initiator & 0x3F;

  if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
    COMMAND_PROCESSOR::InsertDebugMarker("PM4_EVENT_WRITE_SHD: %s @ 0x%08X",
                                         GetEventName(event_type), address);
  }

  // Writeback initiator.
  COMMAND_PROCESSOR::WriteEventInitiator(event_type);

  COMMAND_PROCESSOR::SubmitResolvesForGuestSync();

  u32 data_value;
  if ((initiator >> 31) & 0x1) {
    // Write counter (GPU vblank counter?).
    data_value = counter_;
  } else {
    // Write value.
    data_value = value;
  }
  auto endianness = static_cast<xenos::Endian>(address & 0x3);
  address &= ~0x3;
  data_value = GPUSwap(data_value, endianness);
  u8* write_destination = GetPhysicalToEndForWrite<u8>(*memory_, address);
  u32 write_physical_address = address;
  if (address > 0x1FFFFFFF) {
    u32 writeback_base =
        register_file_->values[std::to_underlying(xenos::Register::WRITEBACK_START)];
    u32 writeback_size =
        register_file_->values[std::to_underlying(xenos::Register::WRITEBACK_SIZE)];
    u32 writeback_offset = address - writeback_base;
    // check whether the guest has written writeback base. if they haven't, skip
    // the offset check
    if (writeback_base != 0 && writeback_offset < writeback_size) {
      write_destination = GetPhysicalToEndForWrite<u8>(*memory_, writeback_offset);
      // The same memory as this physical address.
      write_physical_address = writeback_offset;
    }
  }
  // The guest treats this fence as "the GPU is done", export output ahead of it
  // included.
  COMMAND_PROCESSOR::WriteGuestFence(write_destination, write_physical_address, data_value);
  return true;
}

bool COMMAND_PROCESSOR::ExecutePacketType3_EVENT_WRITE_EXT(
    [[maybe_unused]] u32 packet, [[maybe_unused]] u32 count) REX_RESTRICT_VAR {
  // generate a screen extent event
  u32 initiator = reader_.ReadAndSwap<u32>();
  u32 address = reader_.ReadAndSwap<u32>();
  u32 event_type = initiator & 0x3F;

  if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
    COMMAND_PROCESSOR::InsertDebugMarker("PM4_EVENT_WRITE_EXT: %s @ 0x%08X",
                                         GetEventName(event_type), address);
  }

  // Writeback initiator.
  COMMAND_PROCESSOR::WriteEventInitiator(event_type);
  auto endianness = static_cast<xenos::Endian>(address & 0x3);
  address &= ~0x3;

  // Let us hope we can fake this.
  // This callback tells the driver the xy coordinates affected by a previous
  // drawcall.
  // https://www.google.com/patents/US20060055701
  u16 extents[] = {
      byte_swap<unsigned short>(0 >> 3),                                    // min x
      byte_swap<unsigned short>(xenos::kTexture2DCubeMaxWidthHeight >> 3),  // max x
      byte_swap<unsigned short>(0 >> 3),                                    // min y
      byte_swap<unsigned short>(xenos::kTexture2DCubeMaxWidthHeight >> 3),  // max y
      byte_swap<unsigned short>(0),                                         // min z
      byte_swap<unsigned short>(1),                                         // max z
  };
  REX_ASSERT(endianness == xenos::Endian::k8in16);

  u16* destination = (u16*)GetPhysicalToEndForWrite<u8>(*memory_, address);

  for (unsigned i = 0; i < 6; ++i) {
    destination[i] = extents[i];
  }

  return true;
}

REX_NOINLINE
// This is not a simple BEGIN/END around a host occlusion query. One slot can
// span multiple submissions, be force closed by a colliding BEGIN, or get an
// orphaned END with no matching BEGIN. Hardware only uses a single register
// (RB_SAMPLE_COUNT_ADDR) for the target address, no explicit handle passing.
// Debugging RB_SAMPLE_COUNT_CTL has not yet revealed any helpful bits.
bool COMMAND_PROCESSOR::ExecutePacketType3_EVENT_WRITE_ZPD([[maybe_unused]] u32 packet,
                                                           u32 count) REX_RESTRICT_VAR {
  REX_ASSERT(count == 1);
  u32 initiator = reader_.ReadAndSwap<u32>();
  u32 event_type = initiator & 0x3F;

  if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
    COMMAND_PROCESSOR::InsertDebugMarker("PM4_EVENT_WRITE_ZPD: %s", GetEventName(event_type));
  }

  // Writeback initiator.
  COMMAND_PROCESSOR::WriteEventInitiator(event_type);

  u32 report_address =
      register_file_->values[std::to_underlying(xenos::Register::RB_SAMPLE_COUNT_ADDR)];
  // RB_SAMPLE_COUNT_CTL is unused by real hardware.

  if (!report_address) {
    return true;
  }

  if (GetXenosSettings().occlusion_query_log.Get()) {
    const auto* report = GetPhysicalToEndForWrite<DepthSampleCounts>(*memory_, report_address);
    REXGPU_INFO(
        "ZPD: EVENT_WRITE_ZPD event={} address=0x{:08X} Total=({:08X},{:08X}) "
        "ZFail=({:08X},{:08X}) ZPass=({:08X},{:08X}) Stencil=({:08X},{:08X})",
        GetEventName(event_type), report_address, u32(report->Total_A), u32(report->Total_B),
        u32(report->ZFail_A), u32(report->ZFail_B), u32(report->ZPass_A), u32(report->ZPass_B),
        u32(report->StencilFail_A), u32(report->StencilFail_B));
  }

  if (zpd_mode_ != ZPDMode::kFake && !zpd_force_fake_fallback_) {
    // Z-Pass Done (ZPD) facilitates all D3D occlusion queries.
    // D3D fills the counters (usually ZPass_A + ZPass_B, but some 2005-2006 D3D
    // versions use ZFail_A + ZFail_B, and sometimes even both counters' B
    // fields are kept zero) with a swapped 0xFFFFFEED sentinel while counting.
    // Rather than trying to clumsily infer boundaries here, the command
    // processor treats each event as a free-running sample counter snapshot.
    // VIZ_QUERY is a coarse hi-Z visibility test, not strictly an OQ.
    COMMAND_PROCESSOR::QueueZPDReport(report_address);
    return true;
  }

  // Fake / fallback mode.
  if (GetXenosSettings().occlusion_query_fake_lower_threshold.Get() < 0) {
    return true;
  }
  fake_zpd_sample_count_ =
      (fake_zpd_sample_count_ <=
       static_cast<u32>(GetXenosSettings().occlusion_query_fake_lower_threshold.Get()))
          ? static_cast<u32>(GetXenosSettings().occlusion_query_fake_upper_threshold.Get())
          : fake_zpd_sample_count_ - 1;

  zpd_speculative_sample_counter_ += XenosZPDReport::FromNativeQuery(fake_zpd_sample_count_);
  zpd_sample_counter_ = zpd_speculative_sample_counter_;
  COMMAND_PROCESSOR::WriteZPDReport(report_address, zpd_sample_counter_);
  return true;
}

bool COMMAND_PROCESSOR::ExecutePacketType3Draw([[maybe_unused]] u32 packet, const char* opcode_name,
                                               u32 viz_query_condition,
                                               u32 count_remaining) REX_RESTRICT_VAR {
  // viz_query_condition is the VIZ token.
  // Bit 8 makes the draw conditional on the ID's visibility in bits 0:5,
  // from an earlier PM4_VIZ_QUERY.

  swap_representable_ = false;
  REX_ASSERT(count_remaining);
  if (!count_remaining) {
    REXGPU_ERROR("{}: Packet too small, can't read VGT_DRAW_INITIATOR", opcode_name);
    return false;
  }
  xenos::reg::VGT_DRAW_INITIATOR vgt_draw_initiator;
  vgt_draw_initiator.value = reader_.ReadAndSwap<u32>();
  --count_remaining;

  register_file_->values[std::to_underlying(xenos::Register::VGT_DRAW_INITIATOR)] =
      vgt_draw_initiator.value;
  bool draw_succeeded = true;
  // TODO(Triang3l): Remove IndexBufferInfo and replace handling of all this
  // with PrimitiveProcessor when the old Vulkan renderer is removed.
  bool is_indexed = false;
  IndexBuffer index_buffer_info;
  switch (vgt_draw_initiator.source_select) {
    case xenos::SourceSelect::kDMA: {
      // Indexed draw.
      is_indexed = true;

      // Two separate bounds checks so if there's only one missing register
      // value out of two, one uint32_t will be skipped in the command buffer,
      // not two.
      REX_ASSERT(count_remaining);
      if (!count_remaining) {
        REXGPU_ERROR("{}: Packet too small, can't read VGT_DMA_BASE", opcode_name);
        return false;
      }
      u32 vgt_dma_base = reader_.ReadAndSwap<u32>();
      --count_remaining;
      register_file_->values[std::to_underlying(xenos::Register::VGT_DMA_BASE)] = vgt_dma_base;
      xenos::reg::VGT_DMA_SIZE vgt_dma_size;
      REX_ASSERT(count_remaining);
      if (!count_remaining) {
        REXGPU_ERROR("{}: Packet too small, can't read VGT_DMA_SIZE", opcode_name);
        return false;
      }
      vgt_dma_size.value = reader_.ReadAndSwap<u32>();
      --count_remaining;
      register_file_->values[std::to_underlying(xenos::Register::VGT_DMA_SIZE)] =
          vgt_dma_size.value;

      u32 index_size_bytes =
          vgt_draw_initiator.index_size == xenos::IndexFormat::kInt16 ? sizeof(u16) : sizeof(u32);
      // The base address must already be word-aligned according to the R6xx
      // documentation, but for safety.
      index_buffer_info.guest_base = vgt_dma_base & ~(index_size_bytes - 1);
      index_buffer_info.endianness = vgt_dma_size.swap_mode;
      index_buffer_info.format = vgt_draw_initiator.index_size;
      index_buffer_info.length = vgt_dma_size.num_words * index_size_bytes;
      index_buffer_info.count = vgt_draw_initiator.num_indices;
    } break;
    case xenos::SourceSelect::kImmediate: {
      // TODO(Triang3l): VGT_IMMED_DATA.
      REXGPU_ERROR(
          "{}: Using immediate vertex indices, which are not supported yet. "
          "Report the game to Xenia developers!",
          opcode_name, u32(vgt_draw_initiator.source_select));
      draw_succeeded = false;
      REX_ASSERT_ALWAYS();
    } break;
    case xenos::SourceSelect::kAutoIndex: {
      // Auto draw.
      index_buffer_info.guest_base = 0;
      index_buffer_info.length = 0;
    } break;
    default: {
      // Invalid source selection.
      draw_succeeded = false;
      REX_UNHANDLED_CASE(vgt_draw_initiator.source_select);
    } break;
  }

  // Skip to the next command, for example, if there are immediate indexes that
  // we don't support yet.
  reader_.AdvanceRead(count_remaining * sizeof(u32));

  if (draw_succeeded) {
    // A consumer draw whose survey is still outstanding runs under the
    // backend's predicate instead of blocking. Surveys themselves are
    // ordinary draws here.
    if (COMMAND_PROCESSOR::PrepareVIZDraw(viz_query_condition)) {
      // Push PM4 command marker as parent for IssueDraw/IssueCopy operations.
      if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
        COMMAND_PROCESSOR::PushDebugMarker("%s", opcode_name);
      }

      draw_succeeded = COMMAND_PROCESSOR::IssueDraw(
          vgt_draw_initiator.prim_type, vgt_draw_initiator.num_indices,
          is_indexed ? &index_buffer_info : nullptr,
          xenos::IsMajorModeExplicit(vgt_draw_initiator.major_mode, vgt_draw_initiator.prim_type));
      viz_draw_predicate_ = {};

      // Pop PM4 command marker.
      if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
        COMMAND_PROCESSOR::PopDebugMarker();
      }

      if (!draw_succeeded) {
        REXGPU_ERROR("{}({}, {}, {}): Failed in backend", opcode_name,
                     u32(vgt_draw_initiator.num_indices), u32(vgt_draw_initiator.prim_type),
                     u32(vgt_draw_initiator.source_select));
      }
    }
  }

  if (!draw_succeeded) {
    COMMAND_PROCESSOR::OnVIZSurveyDraw(false);
  }

  // If read the packed correctly, but merely couldn't execute it (because of,
  // for instance, features not supported by the host), don't terminate command
  // buffer processing as that would leave rendering in a way more inconsistent
  // state than just a single dropped draw command.
  return true;
}

bool COMMAND_PROCESSOR::ExecutePacketType3_DRAW_INDX(u32 packet, u32 count) REX_RESTRICT_VAR {
  // "initiate fetch of index buffer and draw"
  // Generally used by Xbox 360 Direct3D 9 for kDMA and kAutoIndex sources.
  // With a viz query token as the first one.
  u32 count_remaining = count;
  REX_ASSERT(count_remaining);
  if (!count_remaining) {
    REXGPU_ERROR("PM4_DRAW_INDX: Packet too small, can't read the viz query token");
    return false;
  }
  u32 viz_query_condition = reader_.ReadAndSwap<u32>();
  --count_remaining;
  return COMMAND_PROCESSOR::ExecutePacketType3Draw(packet, "PM4_DRAW_INDX", viz_query_condition,
                                                   count_remaining);
}

bool COMMAND_PROCESSOR::ExecutePacketType3_DRAW_INDX_2(u32 packet, u32 count) REX_RESTRICT_VAR {
  // "draw using supplied indices in packet"
  // Generally used by Xbox 360 Direct3D 9 for kAutoIndex source.
  // No viz query token.
  return COMMAND_PROCESSOR::ExecutePacketType3Draw(packet, "PM4_DRAW_INDX_2", 0, count);
}
REX_FORCEINLINE
bool COMMAND_PROCESSOR::ExecutePacketType3_SET_CONSTANT([[maybe_unused]] u32 packet,
                                                        u32 count) REX_RESTRICT_VAR {
  // load constant into chip and to memory
  // PM4_REG(reg) ((0x4 << 16) | (GSL_HAL_SUBBLOCK_OFFSET(reg)))
  //                                     reg - 0x2000
  u32 offset_type = reader_.ReadAndSwap<u32>();
  u32 index = offset_type & 0x7FF;
  u32 type = (offset_type >> 16) & 0xFF;
  u32 countm1 = count - 1;

  if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
    COMMAND_PROCESSOR::InsertDebugMarker("PM4_SET_CONSTANT: %s[%u] x%u", GetConstantTypeName(type),
                                         index, countm1);
  }

  switch (type) {
    case 0:  // ALU
      // index += 0x4000;
      // COMMAND_PROCESSOR::WriteRegisterRangeFromRing( index, countm1);
      COMMAND_PROCESSOR::WriteALURangeFromRing(&reader_, index, countm1);
      break;
    case 1:  // FETCH

      COMMAND_PROCESSOR::WriteFetchRangeFromRing(&reader_, index, countm1);

      break;
    case 2:  // BOOL
      COMMAND_PROCESSOR::WriteBoolRangeFromRing(&reader_, index, countm1);

      break;
    case 3:  // LOOP

      COMMAND_PROCESSOR::WriteLoopRangeFromRing(&reader_, index, countm1);

      break;
    case 4:  // REGISTERS

      COMMAND_PROCESSOR::WriteREGISTERSRangeFromRing(&reader_, index, countm1);

      break;
    default:
      REX_ASSERT_ALWAYS();
      reader_.AdvanceRead((count - 1) * sizeof(u32));
      return true;
  }

  return true;
}
REX_NOINLINE
bool COMMAND_PROCESSOR::ExecutePacketType3_SET_CONSTANT2([[maybe_unused]] u32 packet,
                                                         u32 count) REX_RESTRICT_VAR {
  u32 offset_type = reader_.ReadAndSwap<u32>();
  u32 index = offset_type & 0xFFFF;
  u32 countm1 = count - 1;

  if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
    COMMAND_PROCESSOR::InsertDebugMarker("PM4_SET_CONSTANT2: reg[0x%04X] x%u", index, countm1);
  }

  COMMAND_PROCESSOR::WriteRegisterRangeFromRing(&reader_, index, countm1);

  return true;
}
REX_FORCEINLINE
bool COMMAND_PROCESSOR::ExecutePacketType3_LOAD_ALU_CONSTANT(
    [[maybe_unused]] u32 packet, [[maybe_unused]] u32 count) REX_RESTRICT_VAR {
  // load constants from memory
  u32 address = reader_.ReadAndSwap<u32>();
  address &= 0x3FFFFFFF;
  u32 offset_type = reader_.ReadAndSwap<u32>();
  u32 index = offset_type & 0x7FF;
  u32 size_dwords = reader_.ReadAndSwap<u32>();
  size_dwords &= 0xFFF;
  u32 type = (offset_type >> 16) & 0xFF;

  if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
    COMMAND_PROCESSOR::InsertDebugMarker("PM4_LOAD_ALU_CONSTANT: %s[%u] x%u @ 0x%08X",
                                         GetConstantTypeName(type), index, size_dwords, address);
  }

  auto xlat_address = (u32*)GetPhysicalToEndForWrite<u8>(*memory_, address);

  switch (type) {
    case 0:  // ALU
      COMMAND_PROCESSOR::WriteALURangeFromMem(index, xlat_address, size_dwords);

      break;
    case 1:  // FETCH
      COMMAND_PROCESSOR::WriteFetchRangeFromMem(index, xlat_address, size_dwords);
      break;
    case 2:  // BOOL

      COMMAND_PROCESSOR::WriteBoolRangeFromMem(index, xlat_address, size_dwords);
      break;
    case 3:  // LOOP

      COMMAND_PROCESSOR::WriteLoopRangeFromMem(index, xlat_address, size_dwords);

      break;
    case 4:  // REGISTERS
      // chrispy: todo, REGISTERS cannot write any special regs, so optimize for
      // that

      COMMAND_PROCESSOR::WriteREGISTERSRangeFromMem(index, xlat_address, size_dwords);
      break;
    default:
      REX_ASSERT_ALWAYS();
      return true;
  }

  return true;
}

bool COMMAND_PROCESSOR::ExecutePacketType3_SET_SHADER_CONSTANTS([[maybe_unused]] u32 packet,
                                                                u32 count) REX_RESTRICT_VAR {
  u32 offset_type = reader_.ReadAndSwap<u32>();
  u32 index = offset_type & 0xFFFF;
  u32 countm1 = count - 1;

  if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
    COMMAND_PROCESSOR::InsertDebugMarker("PM4_SET_SHADER_CONSTANTS: reg[0x%04X] x%u", index,
                                         countm1);
  }

  COMMAND_PROCESSOR::WriteRegisterRangeFromRing(&reader_, index, countm1);

  return true;
}

bool COMMAND_PROCESSOR::ExecutePacketType3_IM_LOAD([[maybe_unused]] u32 packet,
                                                   [[maybe_unused]] u32 count) REX_RESTRICT_VAR {
  REX_PROFILE_SCOPE("gpu");

  // load sequencer instruction memory (pointer-based)
  u32 addr_type = reader_.ReadAndSwap<u32>();
  auto shader_type = static_cast<xenos::ShaderType>(addr_type & 0x3);
  u32 addr = addr_type & ~0x3;
  u32 start_size = reader_.ReadAndSwap<u32>();
  u32 start = start_size >> 16;
  u32 size_dwords = start_size & 0xFFFF;  // dwords
  REX_ASSERT(start == 0);

  if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
    COMMAND_PROCESSOR::InsertDebugMarker("PM4_IM_LOAD: %s @ 0x%08X (%u dwords)",
                                         shader_type == xenos::ShaderType::kVertex ? "VS" : "PS",
                                         addr, size_dwords);
  }

  auto shader = COMMAND_PROCESSOR::LoadShader(
      shader_type, GetPhysicalToEndForWrite<u32>(*memory_, addr), size_dwords);
  switch (shader_type) {
    case xenos::ShaderType::kVertex:
      active_vertex_shader_ = shader;
      active_vertex_shader_ucode_address_ = addr;
      break;
    case xenos::ShaderType::kPixel:
      active_pixel_shader_ = shader;
      break;
    default:
      REX_UNHANDLED_CASE(shader_type);
      return false;
  }
  return true;
}

bool COMMAND_PROCESSOR::ExecutePacketType3_IM_LOAD_IMMEDIATE([[maybe_unused]] u32 packet,
                                                             u32 count) REX_RESTRICT_VAR {
  REX_PROFILE_SCOPE("gpu");

  // load sequencer instruction memory (code embedded in packet)
  u32 dword0 = reader_.ReadAndSwap<u32>();
  u32 dword1 = reader_.ReadAndSwap<u32>();
  auto shader_type = static_cast<xenos::ShaderType>(dword0);
  u32 start_size = dword1;
  u32 start = start_size >> 16;
  u32 size_dwords = start_size & 0xFFFF;  // dwords
  REX_ASSERT(start == 0);
  REX_ASSERT(reader_.GetReadCount() >= size_dwords * 4);
  REX_ASSERT(count - 2 >= size_dwords);

  if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
    COMMAND_PROCESSOR::InsertDebugMarker("PM4_IM_LOAD_IMMEDIATE: %s (%u dwords)",
                                         shader_type == xenos::ShaderType::kVertex ? "VS" : "PS",
                                         size_dwords);
  }
  auto shader = COMMAND_PROCESSOR::LoadShader(
      shader_type, reinterpret_cast<u32*>(reader_.GetReadPtr()), size_dwords);
  switch (shader_type) {
    case xenos::ShaderType::kVertex:
      active_vertex_shader_ = shader;
      // Embedded in the command buffer, no tracked address - the interpreter
      // placeholder falls back to synchronous translation for these.
      active_vertex_shader_ucode_address_ = 0;
      break;
    case xenos::ShaderType::kPixel:
      active_pixel_shader_ = shader;
      break;
    default:
      REX_UNHANDLED_CASE(shader_type);
      return false;
  }
  reader_.AdvanceRead(size_dwords * sizeof(u32));
  return true;
}

/*
        todo: shouldn't this do something?
*/

bool COMMAND_PROCESSOR::ExecutePacketType3_INVALIDATE_STATE(
    [[maybe_unused]] u32 packet, [[maybe_unused]] u32 count) REX_RESTRICT_VAR {
  // selective invalidation of state pointers
  u32 mask = reader_.ReadAndSwap<u32>();

  if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
    COMMAND_PROCESSOR::InsertDebugMarker("PM4_INVALIDATE_STATE: mask=0x%08X", mask);
  }

  // driver_->InvalidateState(mask);
  return true;
}

bool COMMAND_PROCESSOR::ExecutePacketType3_VIZ_QUERY([[maybe_unused]] u32 packet,
                                                     u32 count) REX_RESTRICT_VAR {
  // https://www.google.com/patents/US20050195186
  // VIZ_QUERY (VIZ) is Xenos' GPU-side conditional rendering / predication
  // query mechanism. It's not actually an occlusion query like EVENT_WRITE_ZPD.
  // There's no sample counts to return to the guest and no buffer that the CPU
  // needs to read. Mercifully, VIZ has distinct BEGIN and END event types which
  // clear the internal state of the scan converter.
  //
  // The scan converter tracks a state of 64 IDs, and geometry submissions
  // between BEGIN/END events update one of those IDs, and later draw packets
  // can use the results so the command processor can discard them. It's
  // actually pretty similar to modern D3D12 predication or Vulkan conditional
  // rendering, except geometry can be killed by hi-Z before any later tests.
  //
  // As a close-enough approximation, native occlusion queries are used for host
  // RT and ZPass-like counting in-shader for interlock, and any passing sample
  // is treated like a visible result.
  REX_ASSERT(count == 1);

  u32 dword0 = reader_.ReadAndSwap<u32>();

  u32 id = dword0 & 0x3F;
  u32 end = dword0 & 0x100;

  if (COMMAND_PROCESSOR::AreDebugMarkersEnabled()) {
    COMMAND_PROCESSOR::InsertDebugMarker("PM4_VIZ_QUERY: %s id=%u", end ? "end" : "begin", id);
  }

  if (!end) {
    COMMAND_PROCESSOR::WriteEventInitiator(VIZQUERY_START);
    COMMAND_PROCESSOR::SyncVIZEnabled();
    if (viz_enabled_) {
      COMMAND_PROCESSOR::BeginVIZQuery(id);
    }
  } else {
    COMMAND_PROCESSOR::WriteEventInitiator(VIZQUERY_END);
    COMMAND_PROCESSOR::SyncVIZEnabled();
    if (viz_enabled_) {
      COMMAND_PROCESSOR::EndVIZQuery(id);
    }
  }

  return true;
}

u32 COMMAND_PROCESSOR::ExecutePrimaryBuffer(u32 read_index, u32 index) {
  REX_PROFILE_SCOPE("gpu");
  // Adjust pointer base.
  u32 start_ptr = primary_buffer_ptr_ + read_index * sizeof(u32);
  start_ptr = (primary_buffer_ptr_ & ~0x1FFFFFFF) | (start_ptr & 0x1FFFFFFF);
  u32 end_ptr = primary_buffer_ptr_ + index * sizeof(u32);
  end_ptr = (primary_buffer_ptr_ & ~0x1FFFFFFF) | (end_ptr & 0x1FFFFFFF);

  // Execute commands!

  memory::RingBuffer old_reader = reader_;
  new (&reader_) memory::RingBuffer(GetPhysicalToEndForWrite<u8>(*memory_, primary_buffer_ptr_),
                                    primary_buffer_size_);

  reader_.SetReadOffset(read_index * sizeof(u32));
  reader_.SetWriteOffset(index * sizeof(u32));
  // prefetch the wraparound range
  // it likely is already in L3 cache, but in a zen system it may be another
  // chiplets l3
  u32 remaining = GetCurrentRingReadCount();
  reader_.BeginPrefetchedRead<swcache::PrefetchTag::Level2>(remaining);

  // The guest polls the read pointer write-back to see how much ring space it
  // has, and hardware advances it as the ring drains. Publishing only once the
  // burst ends leaves the guest waiting on work we have already done, so
  // republish every RB_BLKSZ dwords on the way through. A zero stride means
  // the guest never armed the write-back.
  const u32 writeback_stride = read_ptr_update_freq_ * u32(sizeof(u32));
  u32 remaining_at_writeback = remaining;
  do {
    if (!COMMAND_PROCESSOR::ExecutePacket()) {
      // This probably should be fatal - but we're going to continue anyways. A wait that shutdown
      // cut short is not a bad packet.
      if (worker_running_) {
        REXGPU_ERROR("**** PRIMARY RINGBUFFER: Failed to execute packet.");
        REX_ASSERT_ALWAYS();
      }
      break;
    }
    remaining = GetCurrentRingReadCount();
    // remaining only grows back if a malformed packet ran the read offset past
    // the end of the burst, and then there is nothing honest to publish.
    if (writeback_stride && remaining <= remaining_at_writeback &&
        remaining_at_writeback - remaining >= writeback_stride) {
      // Held-back signals the GPU is past go out at the same pace.
      COMMAND_PROCESSOR::PerformCompletedHeldSignals();
      // Re-read the target, the guest can re-point or disable the write-back
      // from its own thread while we are draining.
      u32 writeback_ptr = read_ptr_writeback_ptr_;
      if (writeback_ptr) {
        // Publishing the read pointer hands that ring space back, so it has to
        // land after our reads of it.
        std::atomic_thread_fence(std::memory_order_release);
        StoreReleaseHost(*memory_, writeback_ptr, u32(reader_.GetReadOffset() / sizeof(u32)));
      }
      remaining_at_writeback = remaining;
    }
  } while (remaining);

  COMMAND_PROCESSOR::OnPrimaryBufferEnd();

  reader_ = old_reader;
  return index;
}

void COMMAND_PROCESSOR::ExecutePacket(u32 ptr, u32 count) {
  // Execute commands!
  memory::RingBuffer old_reader = reader_;

  new (&reader_)
      memory::RingBuffer{GetPhysicalToEndForWrite<u8>(*memory_, ptr), count * sizeof(u32)};

  reader_.SetWriteOffset(count * sizeof(u32));

  do {
    if (!COMMAND_PROCESSOR::ExecutePacket()) {
      REXGPU_ERROR("**** ExecutePacket: Failed to execute packet.");
      REX_ASSERT_ALWAYS();
      break;
    }
  } while (reader_.GetReadCount());
  reader_ = old_reader;
}
