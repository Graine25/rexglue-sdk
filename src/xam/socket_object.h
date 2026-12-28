/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2015 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @file        xam/socket_object.h
 * @brief       Socket object, socket addresses and pending receives
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#pragma once

#include <atomic>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>

#include <rex/platform.h>
#include <rex/math.h>
#include <rex/utility.h>
#include <rex/platform/socket.h>
#include <rex/platform/thread.h>
#include <rex/platform/sync.h>
#include <rex/kernel/object/xam_object.h>
#include <rex/kernel/object/object_pin.h>
#include <rex/kernel/object/object_table.h>
#include <rex/kernel/types/status.h>
#include <rex/types.h>

namespace rex::xam {

inline constexpr u32 kXInvalidSocket = ~u32{0};
inline constexpr u32 kXSocketError = static_cast<u32>(-1);

inline constexpr u32 kMaxSocketLength = static_cast<u32>(std::numeric_limits<i32>::max());

struct PendingReceive;

struct XSOCKADDR {
  be_u16 address_family;
  char sa_data[14];
};

struct N_XSOCKADDR {
  N_XSOCKADDR() {}
  N_XSOCKADDR(const XSOCKADDR* other) { *this = *other; }
  N_XSOCKADDR& operator=(const XSOCKADDR& other) {
    address_family = other.address_family;
    std::memcpy(sa_data, other.sa_data, rex::CountOf(sa_data));
    return *this;
  }

  u16 address_family;
  char sa_data[14];
};

struct XSOCKADDR_IN {
  be_u16 sin_family;
  be_u16 sin_port;
  be_u32 sin_addr;
  char x_sin_zero[8];
};

struct N_XSOCKADDR_IN {
  N_XSOCKADDR_IN() {}
  N_XSOCKADDR_IN(const XSOCKADDR_IN* other) { *this = *other; }
  N_XSOCKADDR_IN& operator=(const XSOCKADDR_IN& other) {
    sin_family = other.sin_family;
    sin_port = other.sin_port;
    sin_addr = other.sin_addr;
    std::memset(x_sin_zero, 0, sizeof(x_sin_zero));

    return *this;
  }

  u16 sin_family;
  be_u16 sin_port;
  be_u32 sin_addr;
  char x_sin_zero[8];
};

enum SocketAddressFamily : u8 {
  kXAFInet = 2,
};

enum SocketType : u8 {
  kXSockStream = 1,
  kXSockDgram = 2,
};

enum SocketProtocol : u8 {
  kXIPProtoTCP = 6,
  kXIPProtoUDP = 17,

  kXIPProtoVDP = 254,
};

struct ReceiveResult {
  bool canceled = false;
  bool would_block = false;
  int received = -1;
  u32 error = 0;
  N_XSOCKADDR_IN from;
  u32 from_len = 0;
};

using ReceiveCompletion = rex::MoveOnlyFunction<void(const ReceiveResult&)>;

struct SocketObject final : kernel::IXAMObject {
  static constexpr u32 kTag = 0x534F434B;

  SocketObject(SocketAddressFamily af_in, SocketType type_in, SocketProtocol proto_in);

  ~SocketObject() override;

  u32 GetTag() const override { return kTag; }

  SocketAddressFamily af;
  SocketType type;
  SocketProtocol proto;
  bool option_5801_set = false;
  bool option_5802_set = false;
  bool nonblocking = false;
  std::unique_ptr<rex::platform::Event> event;
  std::atomic<bool> closed = false;
  mutable std::atomic<bool> bound_seen = false;
  rex::platform::Socket socket;
  std::mutex receive_mutex;
  std::unique_ptr<PendingReceive> pending_receive;

  kernel::X_STATUS Initialize();

  bool Cancel();

  kernel::X_STATUS SetOption(u32 level, u32 optname, void* optval_ptr, u32 optlen);

  kernel::X_STATUS GetOption(u32 level, u32 optname, void* optval_ptr, u32* optlen) const;

  kernel::X_STATUS IOControl(u32 cmd, u8* arg_ptr);

  kernel::X_STATUS Connect(N_XSOCKADDR* name, u32 name_len) const;

  kernel::X_STATUS Bind(N_XSOCKADDR_IN* name, u32 name_len) const;

  kernel::X_STATUS GetName(N_XSOCKADDR* name) const;

  kernel::X_STATUS Listen(int backlog) const;

  kernel::X_HANDLE Accept(N_XSOCKADDR* name, int* name_len);

  int Shutdown(int how) const;

  int RecvFrom(u8* buf, u32 buf_len, u32 flags, N_XSOCKADDR_IN* from, u32* from_len) const;

  int Recv(u8* buf, u32 buf_len, u32 flags) const;

  ReceiveResult TryRecvFrom(u8* buf, u32 buf_len, u32 flags) const;

  bool StartReceive(kernel::IObjectTable& table, kernel::ObjectPin pin, u8* buf, u32 buf_len,
                    u32 flags, ReceiveCompletion complete);

  void CancelReceive();

  int SendTo(u8* buf, u32 buf_len, u32 flags, N_XSOCKADDR_IN* to, u32 to_len) const;

  int Send(const u8* buf, u32 buf_len, u32 flags) const;
};

void ShutdownSockets(kernel::IObjectTable& table);

}  // namespace rex::xam
