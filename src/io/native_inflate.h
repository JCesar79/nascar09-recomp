#pragma once

#include <cstddef>
#include <cstdint>

namespace nascar09::io {

// Standard zlib status / flush constants (RFC 1950 / zlib 1.1.4 ABI).
constexpr int kZOk = 0;
constexpr int kZStreamEnd = 1;
constexpr int kZNeedDict = 2;
constexpr int kZStreamError = -2;
constexpr int kZDataError = -3;
constexpr int kZMemError = -4;
constexpr int kZBufError = -5;
constexpr int kZVersionError = -6;

constexpr int kZNoFlush = 0;
constexpr int kZPartialFlush = 1;
constexpr int kZSyncFlush = 2;
constexpr int kZFullFlush = 3;
constexpr int kZFinish = 4;

// Fast deferred-modulo Adler-32 (RFC 1950).
uint32_t FastAdler32(uint32_t adler, const uint8_t* data, size_t len) noexcept;

// Self-contained, zero-allocation streaming RFC 1950 (zlib) + RFC 1951 (DEFLATE)
// decompressor with 9-bit/8-bit primary Huffman lookup tables, 64-bit bit buffer,
// and fast x86-64 LZ77 copy paths. Supports arbitrary streaming input/output splits
// (including 1-byte chunks) as well as one-shot decompression.
class NativeInflater {
 public:
  static constexpr uint32_t kWindowSize = 32768;
  static constexpr uint32_t kWindowMask = kWindowSize - 1;
  static constexpr uint32_t kLitRootBits = 9;
  static constexpr uint32_t kDistRootBits = 8;
  static constexpr uint32_t kLitTableCap = 1536;
  static constexpr uint32_t kDistTableCap = 768;
  static constexpr uint32_t kClTableCap = 128;

  NativeInflater() noexcept = default;

  // Initializes/resets stream state.
  // window_bits in [8..15] -> zlib header + Adler-32 trailer.
  // window_bits in [-15..-8] -> raw DEFLATE (no header/trailer).
  // Returns kZOk or kZStreamError.
  int Init(int window_bits) noexcept;

  // Resets stream preserving current window_bits.
  int Reset() noexcept;

  // Streaming inflate step matching zlib 1.1.4 progress & flush semantics.
  // Writes bytes consumed/produced to *out_consumed / *out_produced.
  int Inflate(const uint8_t* in_buf,
              uint32_t avail_in,
              uint8_t* out_buf,
              uint32_t avail_out,
              int flush,
              uint32_t* out_consumed,
              uint32_t* out_produced) noexcept;

  uint32_t total_in() const noexcept { return total_in_; }
  uint32_t total_out() const noexcept { return total_out_; }
  uint32_t adler() const noexcept { return adler_; }
  int window_bits() const noexcept { return window_bits_; }

 private:
  enum class State : uint8_t {
    kHeadCmf,
    kHeadFlg,
    kBlockHeader,
    kStoredLen,
    kStoredData,
    kDynCounts,
    kDynCodeLens,
    kDynLengths,
    kDecodeCodes,
    kCopyMatch,
    kCheckTrailer,
    kDone,
    kError,
  };

  void AppendWindow(const uint8_t* src, size_t len) noexcept;

  State state_ = State::kError;
  int window_bits_ = 15;
  bool wrap_ = true;
  bool bfinal_ = false;
  uint8_t cmf_ = 0;

  uint64_t bitbuf_ = 0;
  uint32_t bitcnt_ = 0;

  uint32_t total_in_ = 0;
  uint32_t total_out_ = 0;
  uint32_t adler_ = 1;

  // Stored block / trailer accumulator state (resumable byte-by-byte)
  uint8_t tmp_bytes_[4]{};
  uint32_t tmp_have_ = 0;
  uint32_t stored_rem_ = 0;

  // Dynamic Huffman header state
  uint32_t hlit_ = 0;
  uint32_t hdist_ = 0;
  uint32_t hclen_ = 0;
  uint32_t len_idx_ = 0;
  uint8_t cl_lens_[19]{};
  uint8_t code_lens_[320]{};

  // Active Huffman tables (bit31=link, else (sym<<8)|bits)
  uint32_t cl_table_[kClTableCap]{};
  uint32_t lit_table_[kLitTableCap]{};
  uint32_t dist_table_[kDistTableCap]{};
  const uint32_t* cur_lit_ = nullptr;
  const uint32_t* cur_dist_ = nullptr;

  // Partial match state when output buffer fills mid-copy
  uint32_t match_len_ = 0;
  uint32_t match_dist_ = 0;

  // 32 KB circular sliding window
  uint32_t win_pos_ = 0;
  uint32_t win_have_ = 0;
  uint8_t window_[kWindowSize]{};
};

// Native x86-64 EA RefPack / QFS one-shot decompressor (exact match to sub_82449D48).
// Returns uncompressed size decoded from header (0 if src == nullptr).
uint32_t NativeRefpackDecompress(uint8_t* dst, const uint8_t* src) noexcept;

}  // namespace nascar09::io
