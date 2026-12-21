/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include <array>
#include <cstring>
#include <mutex>
#include <vector>

#include "xenia/cpu/backend/backend.h"
#include "xenia/cpu/processor.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/util/shim_utils.h"
#include "xenia/kernel/xboxkrnl/fpu_save_pool.h"
#include "xenia/kernel/xboxkrnl/xboxkrnl_private.h"
#include "xenia/kernel/xthread.h"
#include "xenia/xbox.h"

namespace xe {
namespace kernel {
namespace xboxkrnl {

void KeEnableFpuExceptions_entry(
    const ppc_context_t& ctx) {  // dword_t enabled) {
  // TODO(benvanik): can we do anything about exceptions?
  // theres a lot more thats supposed to happen here, the floating point state
  // has to be saved to kthread, the irql changes, the machine state register is
  // changed to enable exceptions

  X_KTHREAD* kthread = ctx->TranslateVirtual(
      ctx->TranslateVirtualGPR<X_KPCR*>(ctx->r[13])->prcb_data.current_thread);
  kthread->fpu_exceptions_on = static_cast<uint32_t>(ctx->r[3]) != 0;
}
DECLARE_XBOXKRNL_EXPORT1(KeEnableFpuExceptions, kNone, kStub);

namespace {

// Xbox 360 PKFLOATING_SAVE is an opaque 4-byte token in guest memory; keeping
// the guest struct at 4 bytes avoids overflowing callers that allocate a
// single-dword KFLOATING_SAVE on the stack while storing full f[0..31] and
// FPSCR in a validated host slot.
struct X_KFLOATING_SAVE {
  xe::be<uint32_t> cookie;
};
static_assert(sizeof(X_KFLOATING_SAVE) == 4, "X_KFLOATING_SAVE size mismatch");

bool ValidateGuestFloatingSaveAddress(xe::Memory* memory, uint32_t guest_addr) {
  if (!memory || guest_addr == 0) {
    return false;
  }
  return memory->LookupHeap(guest_addr) != nullptr &&
         memory->LookupHeap(guest_addr + sizeof(X_KFLOATING_SAVE) - 1) !=
             nullptr;
}

uint32_t CurrentFpuSaveThreadTag(const ppc_context_t& ctx) {
  if (XThread::IsInThread()) {
    if (auto* thread = XThread::GetCurrentThread()) {
      return thread->thread_id();
    }
  }
  return static_cast<uint32_t>(ctx->r[13]);
}

}  // namespace

dword_result_t KeSaveFloatingPointState_entry(dword_t save_ptr,
                                              const ppc_context_t& ctx) {
  if (!ctx || !ctx->thread_state) {
    return X_STATUS_INVALID_PARAMETER;
  }
  xe::Memory* memory = ctx->thread_state->memory();
  const uint32_t guest_addr = save_ptr;
  if (!ValidateGuestFloatingSaveAddress(memory, guest_addr)) {
    return X_STATUS_INVALID_PARAMETER;
  }

  const uint32_t thread_tag = CurrentFpuSaveThreadTag(ctx);
  KernelState* kstate = ctx->kernel_state;
  auto is_thread_alive = [kstate](uint32_t tag) -> bool {
    if (!kstate) {
      return true;
    }
    auto thread = kstate->GetThreadByID(tag);
    return thread && thread->is_running();
  };

  uint32_t cookie = 0;
  if (!GlobalFloatingPointSavePool().Save(guest_addr, thread_tag,
                                         ctx->fpscr.value, ctx->f, &cookie,
                                         is_thread_alive)) {
    return X_STATUS_NO_MEMORY;
  }

  auto* guest_save = memory->TranslateVirtual<X_KFLOATING_SAVE*>(guest_addr);
  guest_save->cookie = cookie;

  if (ctx->processor && ctx->processor->backend()) {
    ctx->processor->backend()->SetGuestRoundingMode(ctx.value(), 0);
  }
  ctx->fpscr.value = 0;
  return X_STATUS_SUCCESS;
}
DECLARE_XBOXKRNL_EXPORT1(KeSaveFloatingPointState, kNone, kImplemented);

dword_result_t KeRestoreFloatingPointState_entry(dword_t save_ptr,
                                                 const ppc_context_t& ctx) {
  if (!ctx || !ctx->thread_state) {
    return X_STATUS_INVALID_PARAMETER;
  }
  xe::Memory* memory = ctx->thread_state->memory();
  const uint32_t guest_addr = save_ptr;
  if (!ValidateGuestFloatingSaveAddress(memory, guest_addr)) {
    return X_STATUS_INVALID_PARAMETER;
  }

  auto* guest_save = memory->TranslateVirtual<X_KFLOATING_SAVE*>(guest_addr);
  const uint32_t cookie = guest_save->cookie;
  const uint32_t thread_tag = CurrentFpuSaveThreadTag(ctx);

  uint32_t restored_fpscr = 0;
  if (!GlobalFloatingPointSavePool().Restore(guest_addr, thread_tag, cookie,
                                            &restored_fpscr, ctx->f)) {
    return X_STATUS_INVALID_PARAMETER;
  }

  guest_save->cookie = 0;
  ctx->fpscr.value = restored_fpscr;
  if (ctx->processor && ctx->processor->backend()) {
    ctx->processor->backend()->SetGuestRoundingMode(ctx.value(),
                                                    ctx->fpscr.bits.rn);
  }
  return X_STATUS_SUCCESS;
}
DECLARE_XBOXKRNL_EXPORT1(KeRestoreFloatingPointState, kNone, kImplemented);
static qword_result_t KeQueryInterruptTime_entry(const ppc_context_t& ctx) {
  auto kstate = ctx->kernel_state;
  uint32_t ts_bundle = kstate->GetKeTimestampBundle();
  X_TIME_STAMP_BUNDLE* bundle =
      ctx->TranslateVirtual<X_TIME_STAMP_BUNDLE*>(ts_bundle);

  return xe::load_and_swap<uint64_t>(&bundle->interrupt_time);
}
DECLARE_XBOXKRNL_EXPORT1(KeQueryInterruptTime, kNone, kImplemented);
}  // namespace xboxkrnl
}  // namespace kernel
}  // namespace xe

DECLARE_XBOXKRNL_EMPTY_REGISTER_EXPORTS(Misc);
