// nascar09 - Phase 1: Passive Xenos PM4 Ring-Buffer Processor & Telemetry Collector

#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <queue>
#include <stop_token>
#include <unordered_set>
#include <utility>
#include <vector>

#include <rex/guest.h>
#include <rex/title.h>
#include <rex/types.h>
#include <rex/utility.h>
#include <rex/xenos/register.h>

namespace n09::native_gpu {

struct Pm4TelemetrySnapshot {
  u64 packets = 0;
  u64 swaps = 0;
  u64 draws = 0;
  u64 resolves = 0;
  u64 predicated_skipped = 0;
  u64 interrupts = 0;
  u64 unknown_opcodes = 0;
  size_t unique_vs = 0;
  size_t unique_ps = 0;
};

class N09Pm4Processor {
 public:
  using SwapCallback = std::function<void(u32 frontbuffer_ptr, u32 width, u32 height)>;

  N09Pm4Processor();
  ~N09Pm4Processor();

  N09Pm4Processor(const N09Pm4Processor&) = delete;
  N09Pm4Processor& operator=(const N09Pm4Processor&) = delete;

  rex::Result<void> Start(const rex::TitleInfo& info, rex::IPhysicalMemory& memory,
                          rex::IPhysicalWriteWatch& watch, rex::IGuestInterrupts& interrupts,
                          SwapCallback on_swap);
  void Stop();

  void InitializeRingBuffer(u32 address, u32 size_log2);
  void EnableReadPointerWriteBack(u32 address, u32 block_size_log2);
  u32 ReadRegister(u32 index);
  void WriteRegister(u32 index, u32 value);

  Pm4TelemetrySnapshot GetSnapshot() const;
  void LogSummary(const char* tag) const;

 private:
  void WorkerMain(std::stop_token stop);
  void CallInThreadNoWait(rex::MoveOnlyFunction<void()> fn);
  bool HasPendingFns() const;
  void RunPendingFns();

  void PublishReadPointer(u32 index);
  void StorePacketDword(u32 operand, u32 value);
  u32 LoadPacketDword(u32 operand) const;
  void SyncCoherency();
  void WriteRegisterInternal(u32 index, u32 value);
  void WriteRegistersFromMem(u32 start_index, const u32* base, u32 num_registers);

  u32 ExecutePrimaryBuffer(u32 read_index, u32 write_index, std::stop_token stop);
  void ExecuteIndirectBuffer(u32 phys_addr, u32 count_dwords, std::stop_token stop);
  bool ExecutePacket(const u8* ring_base, u32 ring_cap_bytes, u32& read_off_bytes,
                     u32 readable_end_bytes, bool is_primary, std::stop_token stop);
  bool ExecuteType0(const u8* ring_base, u32 cap, u32& read_off, u32 packet);
  bool ExecuteType1(const u8* ring_base, u32 cap, u32& read_off, u32 packet);
  bool ExecuteType3(const u8* ring_base, u32 cap, u32& read_off, u32 packet, bool is_primary,
                    std::stop_token stop);

  void WaitForRegMem(bool is_memory, u32 poll_addr, u32 wait_func, u32 ref, u32 mask, u32 wait,
                     bool is_primary, u32 read_off_dwords, std::stop_token stop);
  void RecordDrawOrResolveTelemetry(u32 prim_type, u32 num_indices, bool is_indexed);
  void RecordShaderTelemetry(u32 shader_type, const u8* ucode_ptr, u32 size_dwords);

  rex::TitleInfo title_info_{};
  rex::IPhysicalMemory* memory_ = nullptr;
  rex::IPhysicalWriteWatch* watch_ = nullptr;
  rex::IGuestInterrupts* interrupts_ = nullptr;
  SwapCallback on_swap_;

  std::atomic<bool> running_{false};
  rex::ScopeGuard worker_thread_;
  std::mutex wake_mutex_;
  std::condition_variable wake_cv_;
  std::atomic<bool> wake_signaled_{false};

  mutable std::mutex pending_mutex_;
  std::queue<rex::MoveOnlyFunction<void()>> pending_fns_;

  u32 primary_buffer_ptr_ = 0;
  u32 primary_buffer_size_ = 0;
  u32 read_ptr_index_ = 0;
  u32 read_ptr_published_ = 0;
  u32 read_ptr_writeback_ptr_ = 0;
  u32 read_ptr_update_freq_ = 1;
  u32 primary_packet_start_ = 0;
  std::atomic<u32> write_ptr_index_{0xBAADF00Du};

  u64 bin_mask_ = 0;
  u64 bin_select_ = 0;

  rex::xenos::RegisterFile regs_{};
  std::array<std::atomic<u32>, rex::xenos::RegisterFile::kRegisterCount> guest_reg_mirror_{};

  // Telemetry (mutated on worker thread; snapshotted under telemetry_mutex_).
  mutable std::mutex telemetry_mutex_;
  std::atomic<u64> packets_{0};
  std::atomic<u64> swaps_{0};
  std::atomic<u64> draws_{0};
  std::atomic<u64> resolves_{0};
  std::atomic<u64> predicated_skipped_{0};
  std::atomic<u64> interrupts_raised_{0};
  std::atomic<u64> unknown_opcodes_{0};
  std::unordered_set<u64> unique_vs_hashes_;
  std::unordered_set<u64> unique_ps_hashes_;
  std::unordered_set<u32> seen_unknown_opcodes_;
  std::map<u32, u64> prim_type_counts_;
  std::map<u64, u64> rt_config_counts_;       // packed (fmt, msaa, pitch, depth_fmt)
  std::map<u64, u64> resolve_config_counts_;  // packed (fmt, exp_bias, src_select, base_page)
  std::map<u32, u64> window_offset_counts_;   // PA_SC_WINDOW_OFFSET raw
  std::map<u32, u64> swap_res_counts_;        // (width << 16) | height
  u32 last_front_ptr_ = 0;
};

}  // namespace n09::native_gpu
