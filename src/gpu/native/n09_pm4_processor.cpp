// nascar09 - Phase 1: Passive Xenos PM4 Ring-Buffer Processor & Telemetry Collector

#include "gpu/native/n09_pm4_processor.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstring>
#include <format>
#include <string>
#include <thread>
#include <utility>

#include <rex/bit.h>
#include <rex/chrono.h>
#include <rex/logging/log_category.h>
#include <rex/xenos/format.h>
#include <rex/xenos/packet.h>
#include <rex/xenos/state.h>

namespace n09::native_gpu {
namespace {

using namespace rex::xenos;

constexpr u32 kPhysicalMask = 0x1FFFFFFFu;
constexpr u32 kQueryFinished = 0xFFFFFEEDu;
constexpr u64 kGpuClocksPerGuestTick = 10;
constexpr u32 kFakeOcclusionSamples = 1000;
constexpr u64 kFnvOffset = 14695981039346656037ULL;
constexpr u64 kFnvPrime = 1099511628211ULL;

inline u64 Fnv1a64(const u8* data, size_t len) noexcept {
  u64 h = kFnvOffset;
  for (size_t i = 0; i < len; ++i) {
    h ^= static_cast<u64>(data[i]);
    h *= kFnvPrime;
  }
  return h;
}

inline u32 ReadRingDwordSwap(const u8* ring_base, u32 cap_bytes, u32& off_bytes) noexcept {
  u32 raw = 0;
  std::memcpy(&raw, ring_base + off_bytes, sizeof(u32));
  off_bytes = (off_bytes + 4u) % cap_bytes;
  return rex::byte_swap(raw);
}

inline void AdvanceRingBytes(u32 cap_bytes, u32& off_bytes, u32 byte_count) noexcept {
  off_bytes = (off_bytes + byte_count) % cap_bytes;
}

inline u32 RingReadableBytes(u32 cap_bytes, u32 read_off, u32 write_off) noexcept {
  if (write_off >= read_off) {
    return write_off - read_off;
  }
  return cap_bytes - read_off + write_off;
}

const char* PrimTypeName(u32 pt) noexcept {
  switch (static_cast<PrimitiveType>(pt)) {
    case PrimitiveType::kNone: return "NONE";
    case PrimitiveType::kPointList: return "POINTLIST";
    case PrimitiveType::kLineList: return "LINELIST";
    case PrimitiveType::kLineStrip: return "LINESTRIP";
    case PrimitiveType::kTriangleList: return "TRILIST";
    case PrimitiveType::kTriangleFan: return "TRIFAN";
    case PrimitiveType::kTriangleStrip: return "TRISTRIP";
    case PrimitiveType::kTriangleWithWFlags: return "TRIWFLAGS";
    case PrimitiveType::kRectangleList: return "RECTLIST";
    case PrimitiveType::kLineLoop: return "LINELOOP";
    case PrimitiveType::kQuadList: return "QUADLIST";
    case PrimitiveType::kQuadStrip: return "QUADSTRIP";
    case PrimitiveType::kPolygon: return "POLYGON";
    default: return "OTHER";
  }
}

}  // namespace

N09Pm4Processor::N09Pm4Processor() {
  for (auto& r : guest_reg_mirror_) {
    r.store(0u, std::memory_order_relaxed);
  }
}

N09Pm4Processor::~N09Pm4Processor() {
  Stop();
}

rex::Result<void> N09Pm4Processor::Start(const rex::TitleInfo& info, rex::IPhysicalMemory& memory,
                                         rex::IPhysicalWriteWatch& watch,
                                         rex::IGuestInterrupts& interrupts, SwapCallback on_swap) {
  Stop();
  title_info_ = info;
  memory_ = &memory;
  watch_ = &watch;
  interrupts_ = &interrupts;
  on_swap_ = std::move(on_swap);

  primary_buffer_ptr_ = 0;
  primary_buffer_size_ = 0;
  read_ptr_index_ = 0;
  read_ptr_published_ = 0;
  read_ptr_writeback_ptr_ = 0;
  read_ptr_update_freq_ = 1;
  primary_packet_start_ = 0;
  write_ptr_index_.store(0xBAADF00Du, std::memory_order_relaxed);
  bin_mask_ = 0;
  bin_select_ = 0;
  std::memset(regs_.values, 0, sizeof(regs_.values));
  for (auto& r : guest_reg_mirror_) {
    r.store(0u, std::memory_order_relaxed);
  }

  packets_.store(0, std::memory_order_relaxed);
  swaps_.store(0, std::memory_order_relaxed);
  draws_.store(0, std::memory_order_relaxed);
  resolves_.store(0, std::memory_order_relaxed);
  predicated_skipped_.store(0, std::memory_order_relaxed);
  interrupts_raised_.store(0, std::memory_order_relaxed);
  unknown_opcodes_.store(0, std::memory_order_relaxed);
  {
    std::lock_guard<std::mutex> lock(telemetry_mutex_);
    unique_vs_hashes_.clear();
    unique_ps_hashes_.clear();
    seen_unknown_opcodes_.clear();
    prim_type_counts_.clear();
    rt_config_counts_.clear();
    resolve_config_counts_.clear();
    window_offset_counts_.clear();
    swap_res_counts_.clear();
    last_front_ptr_ = 0;
  }

  running_.store(true, std::memory_order_release);
  auto thread = interrupts_->StartHostThread(
      "N09 GPU Commands", [this](std::stop_token stop) { WorkerMain(stop); });
  if (!thread) {
    running_.store(false, std::memory_order_release);
    memory_ = nullptr;
    watch_ = nullptr;
    interrupts_ = nullptr;
    on_swap_ = nullptr;
    return std::unexpected(thread.error());
  }
  worker_thread_ = std::move(*thread);
  return {};
}

void N09Pm4Processor::Stop() {
  const bool was_running = running_.exchange(false, std::memory_order_acq_rel);
  if (was_running) {
    {
      std::lock_guard<std::mutex> lock(wake_mutex_);
      wake_signaled_.store(true, std::memory_order_release);
    }
    wake_cv_.notify_all();
  }
  worker_thread_ = rex::ScopeGuard{};
  if (was_running) {
    LogSummary("final");
  }
  memory_ = nullptr;
  watch_ = nullptr;
  interrupts_ = nullptr;
  on_swap_ = nullptr;
}

void N09Pm4Processor::CallInThreadNoWait(rex::MoveOnlyFunction<void()> fn) {
  {
    std::lock_guard<std::mutex> lock(pending_mutex_);
    pending_fns_.push(std::move(fn));
  }
  {
    std::lock_guard<std::mutex> lock(wake_mutex_);
    wake_signaled_.store(true, std::memory_order_release);
  }
  wake_cv_.notify_one();
}

bool N09Pm4Processor::HasPendingFns() const {
  std::lock_guard<std::mutex> lock(pending_mutex_);
  return !pending_fns_.empty();
}

void N09Pm4Processor::RunPendingFns() {
  while (true) {
    rex::MoveOnlyFunction<void()> fn;
    {
      std::lock_guard<std::mutex> lock(pending_mutex_);
      if (pending_fns_.empty()) return;
      fn = std::move(pending_fns_.front());
      pending_fns_.pop();
    }
    fn();
  }
}

void N09Pm4Processor::InitializeRingBuffer(u32 address, u32 size_log2) {
  CallInThreadNoWait([this, address, size_log2]() {
    read_ptr_index_ = 0;
    read_ptr_published_ = 0;
    primary_buffer_ptr_ = address & kPhysicalMask;
    primary_buffer_size_ = (1u << (size_log2 + 3u));
    REXLOG_INFO("[N09-PM4] Ring buffer initialized: phys=0x{:08X} size={} KB",
                primary_buffer_ptr_, primary_buffer_size_ / 1024u);
  });
}

void N09Pm4Processor::EnableReadPointerWriteBack(u32 address, u32 block_size_log2) {
  CallInThreadNoWait([this, address, block_size_log2]() {
    read_ptr_writeback_ptr_ = address & kPhysicalMask;
    read_ptr_update_freq_ = (1u << std::min<u32>(block_size_log2, 19u)) * 2u;
    PublishReadPointer(read_ptr_index_);
    REXLOG_INFO("[N09-PM4] RPTR writeback enabled: phys=0x{:08X} update_freq={} dwords",
                read_ptr_writeback_ptr_, read_ptr_update_freq_);
  });
}

u32 N09Pm4Processor::ReadRegister(u32 index) {
  if (auto fixed = rex::xenos::ReadFixedRegister(index, title_info_.video_mode)) {
    return *fixed;
  }
  if (index < guest_reg_mirror_.size()) {
    return guest_reg_mirror_[index].load(std::memory_order_relaxed);
  }
  return 0;
}

void N09Pm4Processor::WriteRegister(u32 index, u32 value) {
  if (index < guest_reg_mirror_.size()) {
    guest_reg_mirror_[index].store(value, std::memory_order_relaxed);
  }
  if (index == std::to_underlying(Register::CP_RB_WPTR)) {
    write_ptr_index_.store(value, std::memory_order_release);
    {
      std::lock_guard<std::mutex> lock(wake_mutex_);
      wake_signaled_.store(true, std::memory_order_release);
    }
    wake_cv_.notify_one();
  }
}

void N09Pm4Processor::PublishReadPointer(u32 index) {
  if (!read_ptr_writeback_ptr_ || !memory_) return;
  (void)memory_->StoreRelease32(read_ptr_writeback_ptr_, index);
  read_ptr_published_ = index;
}

void N09Pm4Processor::StorePacketDword(u32 operand, u32 value) {
  if (!memory_) return;
  const u32 addr = operand & ~3u;
  const auto endian = static_cast<Endian>(operand & 3u);
  const u32 be_word = rex::byte_swap(rex::xenos::GPUSwap(value, endian));
  (void)memory_->StoreRelease32(addr & kPhysicalMask, be_word);
}

u32 N09Pm4Processor::LoadPacketDword(u32 operand) const {
  if (!memory_) return 0;
  const u32 addr = operand & ~3u;
  const auto endian = static_cast<Endian>(operand & 3u);
  auto val = memory_->LoadAcquire32(addr & kPhysicalMask);
  if (!val) return 0;
  return rex::xenos::GPUSwap(rex::byte_swap(*val), endian);
}

void N09Pm4Processor::SyncCoherency() {
  constexpr u32 kIdx = static_cast<u32>(Register::COHER_STATUS_HOST);
  auto status = std::bit_cast<reg::COHER_STATUS_HOST>(regs_.values[kIdx]);
  if (status.status) {
    regs_.values[kIdx] = 0;
    guest_reg_mirror_[kIdx].store(0, std::memory_order_relaxed);
  }
}

void N09Pm4Processor::WriteRegisterInternal(u32 index, u32 value) {
  if (index >= RegisterFile::kRegisterCount) return;
  regs_.values[index] = value;
  guest_reg_mirror_[index].store(value, std::memory_order_relaxed);
  if (index >= std::to_underlying(Register::SCRATCH_REG0) &&
      index <= std::to_underlying(Register::SCRATCH_REG7)) {
    if (memory_) {
      const u32 scratch_reg = index - std::to_underlying(Register::SCRATCH_REG0);
      if ((1u << scratch_reg) & regs_.values[std::to_underlying(Register::SCRATCH_UMSK)]) {
        const u32 scratch_addr = regs_.values[std::to_underlying(Register::SCRATCH_ADDR)];
        (void)memory_->StoreRelease32((scratch_addr + scratch_reg * 4u) & kPhysicalMask, value);
      }
    }
  } else if (index == std::to_underlying(Register::COHER_STATUS_HOST)) {
    SyncCoherency();
  }
}

void N09Pm4Processor::WriteRegistersFromMem(u32 start_index, const u32* base, u32 num_registers) {
  for (u32 i = 0; i < num_registers; ++i) {
    WriteRegisterInternal(start_index + i, rex::byte_swap(base[i]));
  }
}

void N09Pm4Processor::WorkerMain(std::stop_token stop) {
  REXLOG_INFO("[N09-PM4] Worker thread started");
  while (running_.load(std::memory_order_acquire) && !stop.stop_requested()) {
    RunPendingFns();

    u32 wptr = write_ptr_index_.load(std::memory_order_acquire);
    if (wptr == 0xBAADF00Du || read_ptr_index_ == wptr || primary_buffer_size_ == 0) {
      std::unique_lock<std::mutex> lock(wake_mutex_);
      wake_cv_.wait_for(lock, std::chrono::milliseconds(5), [this, &stop]() {
        return wake_signaled_.load(std::memory_order_acquire) ||
               !running_.load(std::memory_order_acquire) || stop.stop_requested() ||
               HasPendingFns();
      });
      wake_signaled_.store(false, std::memory_order_relaxed);
      continue;
    }

    read_ptr_index_ = ExecutePrimaryBuffer(read_ptr_index_, wptr, stop);
    PublishReadPointer(read_ptr_index_);
  }
  RunPendingFns();
  REXLOG_INFO("[N09-PM4] Worker thread stopped");
}

u32 N09Pm4Processor::ExecutePrimaryBuffer(u32 read_index, u32 write_index, std::stop_token stop) {
  if (!memory_ || primary_buffer_size_ == 0) return write_index;
  auto span = memory_->GetReadOnlyPhysicalSpan({primary_buffer_ptr_, primary_buffer_size_});
  if (!span) {
    REXLOG_ERROR("[N09-PM4] Primary ring outside physical memory (0x{:08X}+0x{:X})",
                 primary_buffer_ptr_, primary_buffer_size_);
    return write_index;
  }

  const u8* base = reinterpret_cast<const u8*>(span->data());
  const u32 cap = primary_buffer_size_;
  const u32 ring_mask = (cap / 4u) - 1u;
  u32 read_off = (read_index * 4u) % cap;
  const u32 write_off = (write_index * 4u) % cap;

  while (read_off != write_off && running_.load(std::memory_order_acquire) &&
         !stop.stop_requested()) {
    primary_packet_start_ = read_off / 4u;
    if (!ExecutePacket(base, cap, read_off, write_off, true, stop)) {
      REXLOG_ERROR("[N09-PM4] Aborting primary batch due to packet error at off=0x{:X}", read_off);
      break;
    }
    if (read_ptr_writeback_ptr_) {
      const u32 idx = read_off / 4u;
      if (((idx - read_ptr_published_) & ring_mask) >= read_ptr_update_freq_) {
        PublishReadPointer(idx);
      }
    }
  }
  return write_index;
}

void N09Pm4Processor::ExecuteIndirectBuffer(u32 phys_addr, u32 count_dwords, std::stop_token stop) {
  if (!memory_ || count_dwords == 0) return;
  const u32 size_bytes = count_dwords * 4u;
  auto span = memory_->GetReadOnlyPhysicalSpan({phys_addr & kPhysicalMask, size_bytes});
  if (!span) {
    REXLOG_WARN("[N09-PM4] Indirect buffer out of bounds: 0x{:08X} ({} dwords)", phys_addr,
                count_dwords);
    return;
  }

  const u8* base = reinterpret_cast<const u8*>(span->data());
  u32 read_off = 0;
  // Indirect buffers are linear (non-wrapping); use sentinel cap > size_bytes.
  const u32 linear_cap = size_bytes + 4u;
  while (read_off < size_bytes && running_.load(std::memory_order_acquire) &&
         !stop.stop_requested()) {
    if (!ExecutePacket(base, linear_cap, read_off, size_bytes, false, stop)) {
      break;
    }
  }
}

bool N09Pm4Processor::ExecutePacket(const u8* ring_base, u32 cap, u32& read_off, u32 end_off,
                                    bool is_primary, std::stop_token stop) {
  if (RingReadableBytes(cap, read_off, end_off) < 4u) return false;
  const u32 packet = ReadRingDwordSwap(ring_base, cap, read_off);
  packets_.fetch_add(1, std::memory_order_relaxed);
  if (packet == 0) return true;

  const u32 type = packet >> 30;
  switch (type) {
    case 0: return ExecuteType0(ring_base, cap, read_off, packet);
    case 1: return ExecuteType1(ring_base, cap, read_off, packet);
    case 2: return true;
    case 3: return ExecuteType3(ring_base, cap, read_off, packet, is_primary, stop);
    default: return false;
  }
}

bool N09Pm4Processor::ExecuteType0(const u8* ring_base, u32 cap, u32& read_off, u32 packet) {
  const u32 count = ((packet >> 16) & 0x3FFFu) + 1u;
  const u32 base_idx = packet & 0x7FFFu;
  const bool one_reg = ((packet >> 15) & 1u) != 0;
  for (u32 i = 0; i < count; ++i) {
    const u32 val = ReadRingDwordSwap(ring_base, cap, read_off);
    WriteRegisterInternal(one_reg ? base_idx : (base_idx + i), val);
  }
  return true;
}

bool N09Pm4Processor::ExecuteType1(const u8* ring_base, u32 cap, u32& read_off, u32 packet) {
  const u32 reg1 = packet & 0x7FFu;
  const u32 reg2 = (packet >> 11) & 0x7FFu;
  const u32 d1 = ReadRingDwordSwap(ring_base, cap, read_off);
  const u32 d2 = ReadRingDwordSwap(ring_base, cap, read_off);
  WriteRegisterInternal(reg1, d1);
  WriteRegisterInternal(reg2, d2);
  return true;
}

void N09Pm4Processor::WaitForRegMem(bool is_memory, u32 poll_addr, u32 wait_func, u32 ref,
                                    u32 mask, u32 wait, bool is_primary, u32 read_off_dwords,
                                    std::stop_token stop) {
  auto matched = [&]() -> bool {
    u32 val = 0;
    if (is_memory) {
      val = LoadPacketDword(poll_addr);
    } else {
      val = ReadRegister(poll_addr);
      if (poll_addr == std::to_underlying(Register::COHER_STATUS_HOST)) {
        SyncCoherency();
        val = ReadRegister(poll_addr);
      }
    }
    switch (wait_func) {
      case 0: return false;
      case 1: return (val & mask) < ref;
      case 2: return (val & mask) <= ref;
      case 3: return (val & mask) == ref;
      case 4: return (val & mask) != ref;
      case 5: return (val & mask) >= ref;
      case 6: return (val & mask) > ref;
      case 7: return true;
      default: return true;
    }
  };

  if (matched()) return;
  u32 attempts = 0;
  do {
    if (attempts == 0) {
      PublishReadPointer(is_primary ? read_off_dwords : primary_packet_start_);
    }
    if (attempts < 16) {
      std::this_thread::yield();
    } else {
      const u32 shift = std::min<u32>(attempts - 16, 5u);
      std::this_thread::sleep_for(std::chrono::microseconds(std::min<u32>(1000u, 50u << shift)));
    }
    ++attempts;
    (void)wait;
    if (!running_.load(std::memory_order_acquire) || stop.stop_requested()) return;
  } while (!matched());
}

void N09Pm4Processor::RecordShaderTelemetry(u32 shader_type, const u8* ucode_ptr, u32 size_dwords) {
  if (!ucode_ptr || size_dwords == 0) return;
  const u64 h = Fnv1a64(ucode_ptr, static_cast<size_t>(size_dwords) * 4u);
  std::lock_guard<std::mutex> lock(telemetry_mutex_);
  if (shader_type == std::to_underlying(ShaderType::kVertex)) {
    unique_vs_hashes_.insert(h);
  } else if (shader_type == std::to_underlying(ShaderType::kPixel)) {
    unique_ps_hashes_.insert(h);
  }
}

void N09Pm4Processor::RecordDrawOrResolveTelemetry(u32 prim_type, u32, bool) {
  const auto rb_mode = std::bit_cast<reg::RB_MODECONTROL>(
      regs_.values[std::to_underlying(Register::RB_MODECONTROL)]);
  const auto surf = std::bit_cast<reg::RB_SURFACE_INFO>(
      regs_.values[std::to_underlying(Register::RB_SURFACE_INFO)]);
  const auto col0 = std::bit_cast<reg::RB_COLOR_INFO>(
      regs_.values[std::to_underlying(Register::RB_COLOR_INFO)]);
  const auto depth = std::bit_cast<reg::RB_DEPTH_INFO>(
      regs_.values[std::to_underlying(Register::RB_DEPTH_INFO)]);
  const u32 win_off = regs_.values[std::to_underlying(Register::PA_SC_WINDOW_OFFSET)];

  std::lock_guard<std::mutex> lock(telemetry_mutex_);
  if (rb_mode.edram_mode == EDRAMMode::kCopy) {
    resolves_.fetch_add(1, std::memory_order_relaxed);
    const auto copy_ctrl = std::bit_cast<reg::RB_COPY_CONTROL>(
        regs_.values[std::to_underlying(Register::RB_COPY_CONTROL)]);
    const auto dst_info = std::bit_cast<reg::RB_COPY_DEST_INFO>(
        regs_.values[std::to_underlying(Register::RB_COPY_DEST_INFO)]);
    const u32 dst_base = regs_.values[std::to_underlying(Register::RB_COPY_DEST_BASE)] & kPhysicalMask;
    const u64 key = (static_cast<u64>(static_cast<u32>(dst_info.copy_dest_format)) << 48) |
                    (static_cast<u64>(static_cast<u32>(dst_info.copy_dest_exp_bias) & 0x3Fu) << 40) |
                    (static_cast<u64>(copy_ctrl.copy_src_select & 0x7u) << 36) |
                    (static_cast<u64>(dst_base >> 12) & 0xFFFFFu);
    ++resolve_config_counts_[key];
    return;
  }

  draws_.fetch_add(1, std::memory_order_relaxed);
  ++prim_type_counts_[prim_type];
  ++window_offset_counts_[win_off];
  const u64 rt_key = (static_cast<u64>(static_cast<u32>(col0.color_format)) << 32) |
                     (static_cast<u64>(static_cast<u32>(surf.msaa_samples)) << 28) |
                     (static_cast<u64>(static_cast<u32>(depth.depth_format)) << 24) |
                     (static_cast<u64>(surf.surface_pitch) & 0x3FFFu);
  ++rt_config_counts_[rt_key];
}

bool N09Pm4Processor::ExecuteType3(const u8* ring_base, u32 cap, u32& read_off, u32 packet,
                                   bool is_primary, std::stop_token stop) {
  const u32 opcode = (packet >> 8) & 0x7Fu;
  const u32 count = ((packet >> 16) & 0x3FFFu) + 1u;
  const u32 next_off = (read_off + count * 4u) % cap;

  if (packet & 1u) {
    if ((bin_select_ & bin_mask_) == 0 || opcode == PM4_XE_SWAP) {
      predicated_skipped_.fetch_add(1, std::memory_order_relaxed);
      AdvanceRingBytes(cap, read_off, count * 4u);
      return true;
    }
  }

  auto load_constants_from_mem = [&](u32 mem_addr, u32 offset_type, u32 size_dwords) {
    if (!memory_ || size_dwords == 0) return;
    const u32 idx = offset_type & 0x7FFu;
    const u32 type = (offset_type >> 16) & 0xFFu;
    u32 base_reg = 0;
    switch (type) {
      case 0: base_reg = 0x4000u + idx; break;
      case 1: base_reg = 0x4800u + idx; break;
      case 2: base_reg = 0x4900u + idx; break;
      case 3: base_reg = 0x4908u + idx; break;
      case 4: base_reg = 0x2000u + idx; break;
      default: return;
    }
    auto span = memory_->GetReadOnlyPhysicalSpan({mem_addr & kPhysicalMask, size_dwords * 4u});
    if (!span) return;
    WriteRegistersFromMem(base_reg, reinterpret_cast<const u32*>(span->data()), size_dwords);
  };

  switch (opcode) {
    case PM4_ME_INIT:
    case PM4_NOP:
    case PM4_EVENT_WRITE_CFL:
    case PM4_WAIT_FOR_IDLE:
    case PM4_WAIT_IB_PFD_COMPLETE:
    case PM4_CONTEXT_UPDATE:
    case PM4_INVALIDATE_STATE:
      AdvanceRingBytes(cap, read_off, count * 4u);
      break;

    case PM4_INTERRUPT: {
      const u32 cpu_mask = ReadRingDwordSwap(ring_base, cap, read_off);
      if (interrupts_) {
        for (u32 n = 0; n < 6; ++n) {
          if (cpu_mask & (1u << n)) {
            (void)interrupts_->RaiseGraphicsInterrupt(1, n);
            interrupts_raised_.fetch_add(1, std::memory_order_relaxed);
          }
        }
      }
      break;
    }

    case PM4_XE_SWAP: {
      const u32 magic = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 front_ptr = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 width = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 height = ReadRingDwordSwap(ring_base, cap, read_off);
      if (count > 4u) {
        AdvanceRingBytes(cap, read_off, (count - 4u) * 4u);
      }
      if (magic != kSwapSignature) {
        REXLOG_WARN("[N09-PM4] PM4_XE_SWAP bad signature: 0x{:08X}", magic);
      }
      const u64 s = swaps_.fetch_add(1, std::memory_order_relaxed) + 1u;
      {
        std::lock_guard<std::mutex> lock(telemetry_mutex_);
        ++swap_res_counts_[(width << 16) | (height & 0xFFFFu)];
        last_front_ptr_ = front_ptr;
      }
      if (on_swap_) {
        on_swap_(front_ptr, width, height);
      }
      if (s == 1 || s % 300 == 0) {
        LogSummary(s == 1 ? "first_swap" : "periodic");
      }
      break;
    }

    case PM4_INDIRECT_BUFFER:
    case PM4_INDIRECT_BUFFER_PFD: {
      const u32 list_ptr = ReadRingDwordSwap(ring_base, cap, read_off) & kPhysicalMask;
      const u32 list_len = ReadRingDwordSwap(ring_base, cap, read_off) & 0xFFFFFu;
      ExecuteIndirectBuffer(list_ptr, list_len, stop);
      break;
    }

    case PM4_WAIT_REG_MEM: {
      const u32 wait_info = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 poll_addr = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 ref = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 mask = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 wait = ReadRingDwordSwap(ring_base, cap, read_off);
      WaitForRegMem((wait_info & 0x10u) != 0, poll_addr, wait_info & 0x7u, ref, mask, wait,
                    is_primary, read_off / 4u, stop);
      break;
    }

    case PM4_REG_RMW: {
      const u32 rmw_info = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 and_mask = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 or_mask = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 reg_idx = rmw_info & 0x1FFFu;
      u32 val = regs_.values[reg_idx];
      val &= ((rmw_info >> 31) & 1u) ? regs_.values[and_mask & 0x1FFFu] : and_mask;
      val |= ((rmw_info >> 30) & 1u) ? regs_.values[or_mask & 0x1FFFu] : or_mask;
      WriteRegisterInternal(reg_idx, val);
      break;
    }

    case PM4_REG_TO_MEM: {
      const u32 reg_addr = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 mem_addr = ReadRingDwordSwap(ring_base, cap, read_off);
      StorePacketDword(mem_addr, ReadRegister(reg_addr));
      break;
    }

    case PM4_MEM_WRITE: {
      u32 write_addr = ReadRingDwordSwap(ring_base, cap, read_off);
      for (u32 i = 1; i < count; ++i) {
        const u32 val = ReadRingDwordSwap(ring_base, cap, read_off);
        StorePacketDword(write_addr, val);
        write_addr += 4u;
      }
      break;
    }

    case PM4_COND_WRITE: {
      const u32 wait_info = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 poll_addr = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 ref = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 mask = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 dst_addr = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 dst_data = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 val = (wait_info & 0x10u) ? LoadPacketDword(poll_addr) : ReadRegister(poll_addr);
      bool ok = true;
      switch (wait_info & 0x7u) {
        case 0: ok = false; break;
        case 1: ok = (val & mask) < ref; break;
        case 2: ok = (val & mask) <= ref; break;
        case 3: ok = (val & mask) == ref; break;
        case 4: ok = (val & mask) != ref; break;
        case 5: ok = (val & mask) >= ref; break;
        case 6: ok = (val & mask) > ref; break;
        default: ok = true; break;
      }
      if (ok) {
        if (wait_info & 0x100u) {
          StorePacketDword(dst_addr, dst_data);
        } else {
          WriteRegisterInternal(dst_addr, dst_data);
        }
      }
      break;
    }

    case PM4_EVENT_WRITE: {
      const u32 initiator = ReadRingDwordSwap(ring_base, cap, read_off);
      WriteRegisterInternal(std::to_underlying(Register::VGT_EVENT_INITIATOR), initiator & 0x3Fu);
      if (count > 1u) AdvanceRingBytes(cap, read_off, (count - 1u) * 4u);
      break;
    }

    case PM4_EVENT_WRITE_SHD: {
      const u32 initiator = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 address = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 value = ReadRingDwordSwap(ring_base, cap, read_off);
      WriteRegisterInternal(std::to_underlying(Register::VGT_EVENT_INITIATOR), initiator & 0x3Fu);
      const u32 out_val = ((initiator >> 31) & 1u)
                              ? static_cast<u32>(rex::Clock::QueryGuestTickCount() *
                                                 kGpuClocksPerGuestTick)
                              : value;
      StorePacketDword(address, out_val);
      break;
    }

    case PM4_EVENT_WRITE_EXT: {
      const u32 initiator = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 address = ReadRingDwordSwap(ring_base, cap, read_off);
      WriteRegisterInternal(std::to_underlying(Register::VGT_EVENT_INITIATOR), initiator & 0x3Fu);
      // Legacy screen extent report: 4 u16 words {0, 0, 1280, 720} packed two per dword.
      const u32 base_addr = address & ~3u;
      const u32 endian = address & 3u;
      StorePacketDword((base_addr + 0u) | endian, 0u);
      StorePacketDword((base_addr + 4u) | endian, (720u << 16) | 1280u);
      break;
    }

    case PM4_EVENT_WRITE_ZPD: {
      const u32 initiator = ReadRingDwordSwap(ring_base, cap, read_off);
      WriteRegisterInternal(std::to_underlying(Register::VGT_EVENT_INITIATOR), initiator & 0x3Fu);
      if (memory_) {
        const u32 sc_addr = regs_.values[std::to_underlying(Register::RB_SAMPLE_COUNT_ADDR)] &
                            kPhysicalMask;
        auto span = memory_->GetWritablePhysicalSpan({sc_addr, sizeof(DepthSampleCounts)});
        if (span) {
          auto* sc = reinterpret_cast<DepthSampleCounts*>(span->data());
          const bool is_end = sc->ZPass_A == kQueryFinished || sc->ZPass_B == kQueryFinished ||
                              sc->ZFail_A == kQueryFinished || sc->ZFail_B == kQueryFinished;
          const u32 samples = is_end ? kFakeOcclusionSamples : 0u;
          sc->Total_A = samples;
          sc->Total_B = 0;
          sc->StencilFail_A = 0;
          sc->StencilFail_B = 0;
          sc->ZFail_B.Store(0, std::memory_order_release);
          sc->ZFail_A.Store(0, std::memory_order_release);
          sc->ZPass_B.Store(0, std::memory_order_release);
          sc->ZPass_A.Store(samples, std::memory_order_release);
        }
      }
      break;
    }

    case PM4_VIZ_QUERY: {
      const u32 d0 = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 id = d0 & 0x3Fu;
      const bool end = (d0 & 0x100u) != 0;
      WriteRegisterInternal(std::to_underlying(Register::VGT_EVENT_INITIATOR),
                            end ? VIZQUERY_END : VIZQUERY_START);
      if (end) {
        const u32 reg = (id < 32u) ? std::to_underlying(Register::PA_SC_VIZ_QUERY_STATUS_0)
                                   : std::to_underlying(Register::PA_SC_VIZ_QUERY_STATUS_1);
        WriteRegisterInternal(reg, regs_.values[reg] | (1u << (id & 31u)));
      }
      break;
    }

    case PM4_SET_CONSTANT: {
      const u32 offset_type = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 idx = offset_type & 0x7FFu;
      const u32 type = (offset_type >> 16) & 0xFFu;
      const u32 num = count - 1u;
      u32 base_reg = 0;
      bool valid = true;
      switch (type) {
        case 0: base_reg = 0x4000u + idx; break;
        case 1: base_reg = 0x4800u + idx; break;
        case 2: base_reg = 0x4900u + idx; break;
        case 3: base_reg = 0x4908u + idx; break;
        case 4: base_reg = 0x2000u + idx; break;
        default: valid = false; break;
      }
      for (u32 i = 0; i < num; ++i) {
        const u32 val = ReadRingDwordSwap(ring_base, cap, read_off);
        if (valid) WriteRegisterInternal(base_reg + i, val);
      }
      break;
    }

    case PM4_SET_CONSTANT2:
    case PM4_SET_SHADER_CONSTANTS: {
      const u32 offset_type = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 idx = offset_type & 0xFFFFu;
      const u32 num = count - 1u;
      for (u32 i = 0; i < num; ++i) {
        const u32 val = ReadRingDwordSwap(ring_base, cap, read_off);
        WriteRegisterInternal(idx + i, val);
      }
      break;
    }

    case PM4_LOAD_ALU_CONSTANT: {
      const u32 addr = ReadRingDwordSwap(ring_base, cap, read_off) & 0x3FFFFFFFu;
      const u32 offset_type = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 size_dwords = ReadRingDwordSwap(ring_base, cap, read_off) & 0xFFFu;
      load_constants_from_mem(addr, offset_type, size_dwords);
      break;
    }

    case PM4_IM_LOAD: {
      const u32 addr_type = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 start_size = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 shader_type = addr_type & 0x3u;
      const u32 addr = addr_type & ~3u;
      const u32 size_dwords = start_size & 0xFFFFu;
      if (memory_ && size_dwords > 0) {
        auto span = memory_->GetReadOnlyPhysicalSpan({addr & kPhysicalMask, size_dwords * 4u});
        if (span) {
          RecordShaderTelemetry(shader_type, reinterpret_cast<const u8*>(span->data()),
                                size_dwords);
        }
      }
      break;
    }

    case PM4_IM_LOAD_IMMEDIATE: {
      const u32 shader_type = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 start_size = ReadRingDwordSwap(ring_base, cap, read_off);
      const u32 size_dwords = start_size & 0xFFFFu;
      if (size_dwords > 0 && read_off + size_dwords * 4u <= cap) {
        RecordShaderTelemetry(shader_type, ring_base + read_off, size_dwords);
      } else if (size_dwords > 0) {
        std::vector<u8> tmp(static_cast<size_t>(size_dwords) * 4u);
        const u32 first = std::min(size_dwords * 4u, cap - read_off);
        std::memcpy(tmp.data(), ring_base + read_off, first);
        if (first < size_dwords * 4u) {
          std::memcpy(tmp.data() + first, ring_base, size_dwords * 4u - first);
        }
        RecordShaderTelemetry(shader_type, tmp.data(), size_dwords);
      }
      AdvanceRingBytes(cap, read_off, size_dwords * 4u);
      break;
    }

    case PM4_SET_BIN_MASK_LO: {
      const u32 v = ReadRingDwordSwap(ring_base, cap, read_off);
      bin_mask_ = (bin_mask_ & 0xFFFFFFFF00000000ULL) | v;
      break;
    }
    case PM4_SET_BIN_MASK_HI: {
      const u32 v = ReadRingDwordSwap(ring_base, cap, read_off);
      bin_mask_ = (bin_mask_ & 0x00000000FFFFFFFFULL) | (static_cast<u64>(v) << 32);
      break;
    }
    case PM4_SET_BIN_SELECT_LO: {
      const u32 v = ReadRingDwordSwap(ring_base, cap, read_off);
      bin_select_ = (bin_select_ & 0xFFFFFFFF00000000ULL) | v;
      break;
    }
    case PM4_SET_BIN_SELECT_HI: {
      const u32 v = ReadRingDwordSwap(ring_base, cap, read_off);
      bin_select_ = (bin_select_ & 0x00000000FFFFFFFFULL) | (static_cast<u64>(v) << 32);
      break;
    }
    case PM4_SET_BIN_MASK: {
      const u64 hi = ReadRingDwordSwap(ring_base, cap, read_off);
      const u64 lo = ReadRingDwordSwap(ring_base, cap, read_off);
      bin_mask_ = (hi << 32) | lo;
      break;
    }
    case PM4_SET_BIN_SELECT: {
      const u64 hi = ReadRingDwordSwap(ring_base, cap, read_off);
      const u64 lo = ReadRingDwordSwap(ring_base, cap, read_off);
      bin_select_ = (hi << 32) | lo;
      break;
    }

    case PM4_DRAW_INDX:
    case PM4_DRAW_INDX_2: {
      u32 rem = count;
      if (opcode == PM4_DRAW_INDX && rem > 0) {
        (void)ReadRingDwordSwap(ring_base, cap, read_off);  // viz query token
        --rem;
      }
      if (rem > 0) {
        reg::VGT_DRAW_INITIATOR init{};
        init.value = ReadRingDwordSwap(ring_base, cap, read_off);
        --rem;
        WriteRegisterInternal(std::to_underlying(Register::VGT_DRAW_INITIATOR), init.value);
        bool is_indexed = false;
        if (init.source_select == SourceSelect::kDMA && rem >= 2u) {
          is_indexed = true;
          WriteRegisterInternal(std::to_underlying(Register::VGT_DMA_BASE),
                                ReadRingDwordSwap(ring_base, cap, read_off));
          WriteRegisterInternal(std::to_underlying(Register::VGT_DMA_SIZE),
                                ReadRingDwordSwap(ring_base, cap, read_off));
          rem -= 2u;
        } else if (init.source_select == SourceSelect::kImmediate) {
          is_indexed = true;
        }
        if (rem > 0) AdvanceRingBytes(cap, read_off, rem * 4u);
        RecordDrawOrResolveTelemetry(static_cast<u32>(init.prim_type), init.num_indices,
                                     is_indexed);
      }
      break;
    }

    default: {
      unknown_opcodes_.fetch_add(1, std::memory_order_relaxed);
      bool first_seen = false;
      {
        std::lock_guard<std::mutex> lock(telemetry_mutex_);
        first_seen = seen_unknown_opcodes_.insert(opcode).second;
      }
      if (first_seen) {
        REXLOG_WARN("[N09-PM4] Unknown Type3 opcode 0x{:02X} (count={})", opcode, count);
      }
      AdvanceRingBytes(cap, read_off, count * 4u);
      break;
    }
  }

  read_off = next_off;
  return true;
}

Pm4TelemetrySnapshot N09Pm4Processor::GetSnapshot() const {
  Pm4TelemetrySnapshot s;
  s.packets = packets_.load(std::memory_order_relaxed);
  s.swaps = swaps_.load(std::memory_order_relaxed);
  s.draws = draws_.load(std::memory_order_relaxed);
  s.resolves = resolves_.load(std::memory_order_relaxed);
  s.predicated_skipped = predicated_skipped_.load(std::memory_order_relaxed);
  s.interrupts = interrupts_raised_.load(std::memory_order_relaxed);
  s.unknown_opcodes = unknown_opcodes_.load(std::memory_order_relaxed);
  std::lock_guard<std::mutex> lock(telemetry_mutex_);
  s.unique_vs = unique_vs_hashes_.size();
  s.unique_ps = unique_ps_hashes_.size();
  return s;
}

void N09Pm4Processor::LogSummary(const char* tag) const {
  std::string prims, rts, res, wins, sres;
  size_t uvs = 0, ups = 0;
  u32 last_fp = 0;
  {
    std::lock_guard<std::mutex> lock(telemetry_mutex_);
    uvs = unique_vs_hashes_.size();
    ups = unique_ps_hashes_.size();
    last_fp = last_front_ptr_;
    for (const auto& [pt, c] : prim_type_counts_) {
      if (!prims.empty()) prims += ' ';
      prims += std::format("{}={}", PrimTypeName(pt), c);
    }
    int n = 0;
    for (const auto& [k, c] : rt_config_counts_) {
      if (n++ >= 8) break;
      const u32 fmt = static_cast<u32>((k >> 32) & 0xFu);
      const u32 msaa = static_cast<u32>((k >> 28) & 0x3u);
      const u32 dfmt = static_cast<u32>((k >> 24) & 0x1u);
      const u32 pitch = static_cast<u32>(k & 0x3FFFu);
      if (!rts.empty()) rts += ' ';
      rts += std::format("(fmt={} msaa={} d={} p={}):{}", fmt, 1u << msaa, dfmt, pitch, c);
    }
    n = 0;
    for (const auto& [k, c] : resolve_config_counts_) {
      if (n++ >= 8) break;
      const u32 fmt = static_cast<u32>((k >> 48) & 0x3Fu);
      const i32 bias = static_cast<i32>((k >> 40) & 0x3Fu);
      const i32 signed_bias = (bias & 0x20) ? (bias - 64) : bias;
      const u32 src = static_cast<u32>((k >> 36) & 0x7u);
      if (!res.empty()) res += ' ';
      res += std::format("(fmt={} bias={} src={}):{}", fmt, signed_bias, src, c);
    }
    n = 0;
    for (const auto& [w, c] : window_offset_counts_) {
      if (n++ >= 6) break;
      const i32 ox = static_cast<i16>(w & 0x7FFFu);
      const i32 oy = static_cast<i16>((w >> 16) & 0x7FFFu);
      if (!wins.empty()) wins += ' ';
      wins += std::format("({},{}):{}", ox, oy, c);
    }
    for (const auto& [sr, c] : swap_res_counts_) {
      if (!sres.empty()) sres += ' ';
      sres += std::format("{}x{}:{}", sr >> 16, sr & 0xFFFFu, c);
    }
  }

  REXLOG_INFO(
      "[N09-PM4][{}] pkts={} swaps={} draws={} resolves={} pred_skip={} irqs={} unknown={} "
      "unique_vs={} unique_ps={} last_front=0x{:08X}",
      tag, packets_.load(std::memory_order_relaxed), swaps_.load(std::memory_order_relaxed),
      draws_.load(std::memory_order_relaxed), resolves_.load(std::memory_order_relaxed),
      predicated_skipped_.load(std::memory_order_relaxed),
      interrupts_raised_.load(std::memory_order_relaxed),
      unknown_opcodes_.load(std::memory_order_relaxed), uvs, ups, last_fp);
  if (!prims.empty()) REXLOG_INFO("[N09-PM4][{}] prims: {}", tag, prims);
  if (!rts.empty()) REXLOG_INFO("[N09-PM4][{}] rts: {}", tag, rts);
  if (!res.empty()) REXLOG_INFO("[N09-PM4][{}] resolves: {}", tag, res);
  if (!wins.empty()) REXLOG_INFO("[N09-PM4][{}] win_offsets: {}", tag, wins);
  if (!sres.empty()) REXLOG_INFO("[N09-PM4][{}] swap_res: {}", tag, sres);
}

}  // namespace n09::native_gpu
