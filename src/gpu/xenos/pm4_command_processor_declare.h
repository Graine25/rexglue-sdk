// Class-body fragment, so whole-file and range formatting disagree on indent.
// clang-format off
#if defined(OVERRIDING_BASE_CMDPROCESSOR)
#define PM4_OVERRIDE override
#else
#define PM4_OVERRIDE
#endif
void ExecuteIndirectBuffer(u32 ptr, u32 count) REX_RESTRICT_VAR;
virtual u32 ExecutePrimaryBuffer(u32 start_index, u32 end_index)
    REX_RESTRICT_VAR PM4_OVERRIDE;
virtual bool ExecutePacket() PM4_OVERRIDE;

public:
// Virtual so trace playback, which only holds a CommandProcessor*, reaches the
// backend's executor instead of the base one whose IssueDraw is a stub.
virtual void ExecutePacket(u32 ptr, u32 count) PM4_OVERRIDE;

protected:
REX_NOINLINE
REX_NOINLINE
bool ExecutePacketType0(u32 packet) REX_RESTRICT_VAR;
REX_NOINLINE
bool ExecutePacketType1(u32 packet) REX_RESTRICT_VAR;

bool ExecutePacketType2(u32 packet) REX_RESTRICT_VAR;
REX_NOINLINE
bool ExecutePacketType3(u32 packet) REX_RESTRICT_VAR;
REX_NOINLINE
bool ExecutePacketType3_ME_INIT(u32 packet, u32 count) REX_RESTRICT_VAR;
bool ExecutePacketType3_NOP(u32 packet, u32 count) REX_RESTRICT_VAR;
REX_NOINLINE
bool ExecutePacketType3_INTERRUPT(u32 packet, u32 count) REX_RESTRICT_VAR;
REX_NOINLINE
bool ExecutePacketType3_XE_SWAP(u32 packet, u32 count) REX_RESTRICT_VAR;
REX_NOINLINE
bool ExecutePacketType3_XE_SET_SCALER(u32 packet,
                                      u32 count) REX_RESTRICT_VAR;
REX_NOINLINE
void IssueScalerSwap() REX_RESTRICT_VAR;

bool ExecutePacketType3_INDIRECT_BUFFER(u32 packet,
                                        u32 count) REX_RESTRICT_VAR;
REX_NOINLINE
bool ExecutePacketType3_WAIT_REG_MEM(u32 packet,
                                     u32 count) REX_RESTRICT_VAR;
REX_NOINLINE
bool ExecutePacketType3_REG_RMW(u32 packet, u32 count) REX_RESTRICT_VAR;

bool ExecutePacketType3_REG_TO_MEM(u32 packet, u32 count) REX_RESTRICT_VAR;
REX_NOINLINE
bool ExecutePacketType3_MEM_WRITE(u32 packet, u32 count) REX_RESTRICT_VAR;
REX_NOINLINE
bool ExecutePacketType3_COND_WRITE(u32 packet, u32 count) REX_RESTRICT_VAR;

bool ExecutePacketType3_EVENT_WRITE(u32 packet,
                                    u32 count) REX_RESTRICT_VAR;
REX_NOINLINE
bool ExecutePacketType3_EVENT_WRITE_SHD(u32 packet,
                                        u32 count) REX_RESTRICT_VAR;

bool ExecutePacketType3_EVENT_WRITE_EXT(u32 packet,
                                        u32 count) REX_RESTRICT_VAR;
REX_NOINLINE
bool ExecutePacketType3_EVENT_WRITE_ZPD(u32 packet,
                                        u32 count) REX_RESTRICT_VAR;

bool ExecutePacketType3Draw(u32 packet, const char* opcode_name,
                            u32 viz_query_condition,
                            u32 count_remaining) REX_RESTRICT_VAR;

bool ExecutePacketType3_DRAW_INDX(u32 packet, u32 count) REX_RESTRICT_VAR;

bool ExecutePacketType3_DRAW_INDX_2(u32 packet,
                                    u32 count) REX_RESTRICT_VAR;
REX_FORCEINLINE
bool ExecutePacketType3_SET_CONSTANT(u32 packet,
                                     u32 count) REX_RESTRICT_VAR;
REX_NOINLINE
bool ExecutePacketType3_SET_CONSTANT2(u32 packet,
                                      u32 count) REX_RESTRICT_VAR;
REX_FORCEINLINE
bool ExecutePacketType3_LOAD_ALU_CONSTANT(u32 packet,
                                          u32 count) REX_RESTRICT_VAR;

bool ExecutePacketType3_SET_SHADER_CONSTANTS(u32 packet,
                                             u32 count) REX_RESTRICT_VAR;

bool ExecutePacketType3_IM_LOAD(u32 packet, u32 count) REX_RESTRICT_VAR;

bool ExecutePacketType3_IM_LOAD_IMMEDIATE(u32 packet,
                                          u32 count) REX_RESTRICT_VAR;

bool ExecutePacketType3_INVALIDATE_STATE(u32 packet,
                                         u32 count) REX_RESTRICT_VAR;

bool ExecutePacketType3_VIZ_QUERY(u32 packet, u32 count) REX_RESTRICT_VAR;

REX_FORCEINLINE
void WriteEventInitiator(u32 value) REX_RESTRICT_VAR;

REX_NOINLINE
REX_COLD
bool HitUnimplementedOpcode(u32 opcode, u32 count) REX_RESTRICT_VAR;

REX_FORCEINLINE
u32 GetCurrentRingReadCount();

REX_NOINLINE
REX_COLD
bool ExecutePacketType3_CountOverflow(u32 count);
REX_NOINLINE
REX_COLD
bool ExecutePacketType0_CountOverflow(u32 count);

#undef PM4_OVERRIDE
// clang-format on
