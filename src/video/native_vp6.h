#pragma once

// Phase 5: Native x86-64 AVX2/SSE2 On2 VP6.1 Video Decoder Backend
//
// Zero-dependency implementation of On2 VP6 6.1.0.5 Simple Profile matching
// NASCAR 09's guest decoder (sub_82605380 / sub_82607BE0 / sub_82609E90):
// - Both Huffman (with DC zero-run and AC EOB-run) and Boolean arithmetic modes
// - All 10 macroblock prediction modes including INTER_FOURMV (mode 7)
// - Exact On2 VP6 DC prediction (including chroma intra init = 128)
// - AVX2/SSE2 8x8 integer IDCT (+ DC-only fast path) and SSE2 bilinear MC
// - Writes directly into NASCAR 09's 48px/24px padded YUV420p framebuffers

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace nascar09::video {

struct Vp6FrameHeader {
  uint8_t frame_type = 0;       // 0 = keyframe (I), 1 = interframe (P)
  uint8_t quant = 0;            // 0..63
  uint8_t separated_coeff = 0;  // 1 in all NASCAR 09 movies
  uint8_t version = 7;          // 7 = VP6.1
  uint8_t profile = 0;          // 0 = Simple Profile
  uint8_t interlaced = 0;       // 0 = progressive
  uint8_t refresh_golden = 0;   // 1 = update GoldenFrame from decoded frame
  uint8_t use_huffman = 0;      // 1 = Huffman coeffs, 0 = Boolean coeffs
  uint16_t coeff_offset = 0;    // byte offset to partition 2
  uint32_t width = 0;           // coded width (MBs * 16)
  uint32_t height = 0;          // coded height (MBs * 16)
};

// Framebuffer descriptor matching guest PB_INSTANCE padded YUV420p layout.
// Borders: 48px on all 4 sides of Y, 24px on all 4 sides of U and V.
struct Vp6YuvPlaneDesc {
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t y_stride = 0;   // width + 96
  uint32_t uv_stride = 0;  // (width + 96) / 2
  uint32_t u_offset = 0;   // (height + 96) * y_stride
  uint32_t v_offset = 0;   // u_offset + ((height + 96) / 2) * uv_stride
};

struct Vp6Mv {
  int16_t x = 0;  // horizontal (quarter-pel luma / eighth-pel chroma)
  int16_t y = 0;  // vertical   (quarter-pel luma / eighth-pel chroma)
};

// Lightweight pre-header probe (does not mutate decoder state) to detect
// keyframe resolution changes before decoding into guest framebuffers.
bool ProbeVp6Header(const uint8_t* data, size_t size, Vp6FrameHeader* out) noexcept;

// Fast native border extension matching guest sub_826069A8
// (48px around Y, 24px around U and V).
void ExtendVp6Borders(uint8_t* frame_buf, const Vp6YuvPlaneDesc& desc) noexcept;

class Vp6Decoder {
 public:
  Vp6Decoder() = default;
  ~Vp6Decoder() = default;

  Vp6Decoder(const Vp6Decoder&) = delete;
  Vp6Decoder& operator=(const Vp6Decoder&) = delete;

  // Decodes one VP6 frame from `src[0..src_size)` into `dst_frame`,
  // referencing `last_frame` and `golden_frame` (all padded per `desc`).
  // Does NOT swap buffers or extend borders on `dst_frame` — caller performs
  // buffer swap and calls `ExtendVp6Borders` on the newly completed frame.
  bool DecodeFrame(const uint8_t* src, size_t src_size,
                   uint8_t* dst_frame,
                   const uint8_t* last_frame,
                   const uint8_t* golden_frame,
                   const Vp6YuvPlaneDesc& desc,
                   Vp6FrameHeader* out_header = nullptr) noexcept;

  uint32_t width() const noexcept { return width_; }
  uint32_t height() const noexcept { return height_; }
  uint64_t frames_decoded() const noexcept { return frames_decoded_; }

 private:
  struct HuffNode {
    int16_t left = -1;
    int16_t right = -1;
    uint8_t is_leaf = 0;
    uint8_t sym = 0;
  };

  struct HuffLutEntry {
    uint8_t sym = 0;
    uint8_t len = 0;  // 0 means > 8 bits: fall back to tree walk
  };

  struct HuffTable {
    std::array<HuffLutEntry, 256> lut{};
    std::array<HuffNode, 24> nodes{};
    int16_t root = 0;

    void Build(const uint32_t* counts, int num_syms) noexcept;
  };

  struct BlockContext {
    uint8_t not_zero_dc = 0;
    uint8_t ref_frame = 4;  // 0=INTRA, 1=LAST, 2=GOLDEN, 4=INVALID
    int16_t dc = 0;
  };

  struct BoolDecoder {
    const uint8_t* buf = nullptr;
    const uint8_t* end = nullptr;
    uint32_t range = 255;
    uint32_t value = 0;
    int count = 8;

    void Init(const uint8_t* data, size_t size) noexcept;
    uint32_t GetBit(uint32_t prob) noexcept;
    uint32_t GetBitEq() noexcept;
    uint32_t GetBits(int n) noexcept;
  };

  struct BitReader {
    const uint8_t* ptr = nullptr;
    const uint8_t* end = nullptr;
    uint64_t cache = 0;
    int bits_left = 0;

    void Init(const uint8_t* data, size_t size) noexcept;
    void Refill() noexcept;
    uint32_t Peek8() noexcept;
    void Skip(int n) noexcept;
    uint32_t GetBit() noexcept;
    uint32_t GetBits(int n) noexcept;
    uint32_t DecodeHuff(const HuffTable& tbl) noexcept;
  };

  void EnsureDimensions(uint32_t w, uint32_t h) noexcept;
  void ResetKeyframeModels(bool interlaced) noexcept;
  void UpdateModeProbs() noexcept;
  int DecodeModeDiff() noexcept;
  void BuildModeTrees() noexcept;
  void UpdateMvProbs() noexcept;
  void UpdateCoeffProbs(uint8_t frame_type) noexcept;
  void ExpandDcModels() noexcept;
  void BuildScanOrder() noexcept;
  void BuildAllHuffTables() noexcept;

  void FindMvRefs(int mb_row, int mb_col, uint8_t target_ref,
                  Vp6Mv& nearest, Vp6Mv& near_mv,
                  int& mv_type, int& nearest_pos) const noexcept;
  uint8_t DecodeMbMode(uint8_t prev_mode, int mv_type) noexcept;
  uint8_t DecodeSubMode() noexcept;
  Vp6Mv DecodeMv(bool is_golden, const Vp6Mv& nearest, int nearest_pos) noexcept;

  uint32_t ReadEobRun() noexcept;
  int DecodeBlockHuffman(int plane, int16_t* coeffs) noexcept;
  int DecodeBlockBool(int plane, BlockContext& above, BlockContext& left,
                      int16_t* coeffs) noexcept;

  void ReconstructBlock(int blk_idx, int plane012, uint8_t mb_mode,
                        const Vp6Mv& mv, int eob, int16_t* coeffs,
                        uint8_t* dst, const uint8_t* ref_last,
                        const uint8_t* ref_golden,
                        int stride, int pixel_offset,
                        int dc_q, int ac_q) noexcept;

  // Frame dimensions & persistent MB buffers (with 3-MB border on all sides)
  uint32_t width_ = 0;
  uint32_t height_ = 0;
  int mb_rows_ = 0;       // active MB rows (H / 16)
  int mb_cols_ = 0;       // active MB cols (W / 16)
  int mb_stride_ = 0;     // mb_cols_ + 6
  int mb_total_rows_ = 0; // mb_rows_ + 6
  uint64_t frames_decoded_ = 0;

  std::vector<uint8_t> mb_modes_;
  std::vector<Vp6Mv> mb_mvs_;

  // Above block contexts: Y has 2 per MB col, U & V have 1 per MB col
  std::vector<BlockContext> above_y_;
  std::vector<BlockContext> above_u_;
  std::vector<BlockContext> above_v_;

  // Persistent probability models across frames in a GOP
  uint8_t mode_diff_probs_[3][10]{};
  uint8_t mode_same_probs_[3][10]{};
  uint8_t mode_same_tree_prob_[3][10]{};
  uint8_t mode_tree_[3][10][9]{};

  uint8_t mv_is_short_[2]{};
  uint8_t mv_sign_[2]{};
  uint8_t mv_short_[2][7]{};
  uint8_t mv_long_[2][8]{};

  uint8_t scan_bands_[64]{};
  uint8_t scan_order_[64]{};
  uint8_t eob_max_pos_[64]{};

  uint8_t dc_probs_[2][11]{};
  uint8_t dc_node_ctx_[2][3][5]{};
  uint8_t runv_probs_[2][14]{};
  uint8_t ac_probs_[2][3][6][11]{};

  // Per-frame Huffman tables
  HuffTable dc_huff_[2]{};
  HuffTable run_huff_[2]{};
  HuffTable ac_huff_[3][2][6]{};

  // Per-frame bitstream decoders & run state
  BoolDecoder bool_hdr_{};
  BoolDecoder bool_coeff_{};
  BitReader huff_reader_{};
  int dc_zero_run_[2]{};
  int ac_eob_run_[2]{};
  int16_t last_dc_[3][3]{};
};

}  // namespace nascar09::video
