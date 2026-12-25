#include "native_inflate.h"

#include <algorithm>
#include <cstring>

namespace nascar09::io {
namespace {

constexpr uint32_t kLinkFlag = 0x80000000u;

// RFC 1951 code-length alphabet permutation order.
constexpr uint8_t kClOrder[19] = {
    16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15,
};

// Length base values and extra bits for symbols 257..285.
constexpr uint16_t kLenBase[29] = {
    3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
    31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258,
};
constexpr uint8_t kLenExtra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
    2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0,
};

// Distance base values and extra bits for symbols 0..29.
constexpr uint16_t kDistBase[30] = {
    1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
    33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
    1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577,
};
constexpr uint8_t kDistExtra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
    6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13,
};

inline uint32_t ReverseBits(uint32_t code, uint32_t len) noexcept {
  uint32_t rev = 0;
  for (uint32_t i = 0; i < len; ++i) {
    rev = (rev << 1) | (code & 1u);
    code >>= 1;
  }
  return rev;
}

// Builds a two-level canonical Huffman lookup table.
// Entry format:
//   direct: (sym << 8) | bits      (bits == 0 => invalid code)
//   link:   kLinkFlag | (sub_offset << 8) | sub_bits
// allow_empty: permits 0-symbol or 1-symbol trees (valid for distance codes in RFC 1951).
bool BuildHuffTable(const uint8_t* lengths,
                    uint32_t num_syms,
                    uint32_t root_bits,
                    uint32_t* table,
                    uint32_t table_cap,
                    bool allow_empty) noexcept {
  constexpr uint32_t kMaxBits = 15;
  const uint32_t root_size = 1u << root_bits;
  if (root_size > table_cap) return false;

  uint16_t count[kMaxBits + 1]{};
  uint32_t max_len = 0;
  uint32_t used_syms = 0;
  for (uint32_t i = 0; i < num_syms; ++i) {
    const uint32_t len = lengths[i];
    if (len > kMaxBits) return false;
    if (len > 0) {
      ++count[len];
      if (len > max_len) max_len = len;
      ++used_syms;
    }
  }

  std::memset(table, 0, root_size * sizeof(uint32_t));

  if (used_syms == 0) {
    return allow_empty;
  }

  // Validate canonical Kraft inequality: left == 0 for complete tree.
  int32_t left = 1;
  for (uint32_t len = 1; len <= kMaxBits; ++len) {
    left <<= 1;
    left -= static_cast<int32_t>(count[len]);
    if (left < 0) return false;  // Over-subscribed
  }
  // Incomplete trees are allowed only for single-symbol codes (e.g. 1 dist code).
  if (left > 0 && !(allow_empty && used_syms == 1 && max_len == 1)) {
    return false;
  }

  // Canonical starting codes per bit length.
  uint32_t next_code[kMaxBits + 1]{};
  uint32_t code = 0;
  for (uint32_t len = 1; len <= max_len; ++len) {
    code = (code + count[len - 1]) << 1;
    next_code[len] = code;
  }

  // Track required subtable depth for each root prefix.
  uint8_t sub_max[1u << NativeInflater::kLitRootBits]{};
  const uint32_t root_mask = root_size - 1u;

  // Store reversed codes so we don't recompute them in pass 2.
  uint16_t rev_codes[320];
  for (uint32_t sym = 0; sym < num_syms; ++sym) {
    const uint32_t len = lengths[sym];
    if (len == 0) continue;
    const uint32_t c = next_code[len]++;
    const uint32_t rev = ReverseBits(c, len);
    rev_codes[sym] = static_cast<uint16_t>(rev);
    if (len <= root_bits) {
      const uint32_t entry = (sym << 8) | len;
      const uint32_t step = 1u << len;
      for (uint32_t idx = rev; idx < root_size; idx += step) {
        table[idx] = entry;
      }
    } else {
      const uint32_t ridx = rev & root_mask;
      const uint8_t need = static_cast<uint8_t>(len - root_bits);
      if (need > sub_max[ridx]) sub_max[ridx] = need;
    }
  }

  // Allocate subtables for any root prefix with codes > root_bits.
  uint32_t next_free = root_size;
  if (max_len > root_bits) {
    for (uint32_t ridx = 0; ridx < root_size; ++ridx) {
      const uint32_t sb = sub_max[ridx];
      if (sb == 0) continue;
      const uint32_t sub_size = 1u << sb;
      if (next_free + sub_size > table_cap) return false;
      std::memset(table + next_free, 0, sub_size * sizeof(uint32_t));
      table[ridx] = kLinkFlag | (next_free << 8) | sb;
      next_free += sub_size;
    }

    // Populate subtable entries.
    for (uint32_t sym = 0; sym < num_syms; ++sym) {
      const uint32_t len = lengths[sym];
      if (len <= root_bits) continue;
      const uint32_t rev = rev_codes[sym];
      const uint32_t link = table[rev & root_mask];
      const uint32_t sub_base = (link >> 8) & 0xFFFFu;
      const uint32_t sub_bits = link & 0xFFu;
      const uint32_t sub_size = 1u << sub_bits;
      const uint32_t sub_len = len - root_bits;
      const uint32_t entry = (sym << 8) | sub_len;
      const uint32_t step = 1u << sub_len;
      for (uint32_t idx = (rev >> root_bits); idx < sub_size; idx += step) {
        table[sub_base + idx] = entry;
      }
    }
  }

  return true;
}

// Precomputed fixed Huffman tables (RFC 1951 Section 3.2.6).
struct FixedTables {
  uint32_t lit[NativeInflater::kLitTableCap]{};
  uint32_t dist[NativeInflater::kDistTableCap]{};

  FixedTables() noexcept {
    uint8_t lit_lens[288];
    for (int i = 0; i <= 143; ++i) lit_lens[i] = 8;
    for (int i = 144; i <= 255; ++i) lit_lens[i] = 9;
    for (int i = 256; i <= 279; ++i) lit_lens[i] = 7;
    for (int i = 280; i <= 287; ++i) lit_lens[i] = 8;
    BuildHuffTable(lit_lens, 288, NativeInflater::kLitRootBits, lit,
                   NativeInflater::kLitTableCap, false);

    uint8_t dist_lens[32];
    for (int i = 0; i < 32; ++i) dist_lens[i] = 5;
    BuildHuffTable(dist_lens, 32, NativeInflater::kDistRootBits, dist,
                   NativeInflater::kDistTableCap, true);
  }
};

const FixedTables& GetFixedTables() noexcept {
  static const FixedTables kTables;
  return kTables;
}

// Helper: decode a single symbol from a two-level table without consuming bits
// until enough bits are guaranteed available.
// Returns: 1 = decoded, 0 = need more input, -1 = invalid code (Z_DATA_ERROR).
inline int TryDecodeSym(uint64_t bitbuf,
                        uint32_t bitcnt,
                        const uint32_t* table,
                        uint32_t root_bits,
                        uint32_t& out_sym,
                        uint32_t& out_bits) noexcept {
  const uint32_t root_mask = (1u << root_bits) - 1u;
  const uint32_t entry = table[bitbuf & root_mask];
  if ((entry & kLinkFlag) == 0) {
    const uint32_t bits = entry & 0xFFu;
    if (bits == 0) {
      // Only a genuine error if we actually have enough bits to rule out a valid code.
      return (bitcnt >= root_bits) ? -1 : 0;
    }
    if (bitcnt < bits) return 0;
    out_sym = (entry >> 8) & 0xFFFFu;
    out_bits = bits;
    return 1;
  }
  if (bitcnt <= root_bits) return 0;
  const uint32_t sub_base = (entry >> 8) & 0xFFFFu;
  const uint32_t sub_bits = entry & 0xFFu;
  const uint32_t sub_mask = (1u << sub_bits) - 1u;
  const uint32_t sub_entry = table[sub_base + ((bitbuf >> root_bits) & sub_mask)];
  const uint32_t sub_len = sub_entry & 0xFFu;
  if (sub_len == 0) {
    return (bitcnt >= root_bits + sub_bits) ? -1 : 0;
  }
  const uint32_t total = root_bits + sub_len;
  if (bitcnt < total) return 0;
  out_sym = (sub_entry >> 8) & 0xFFFFu;
  out_bits = total;
  return 1;
}

}  // namespace

uint32_t FastAdler32(uint32_t adler, const uint8_t* data, size_t len) noexcept {
  constexpr uint32_t kBase = 65521u;
  constexpr size_t kNMax = 5552u;
  if (!data) return 1u;

  uint32_t s1 = adler & 0xFFFFu;
  uint32_t s2 = (adler >> 16) & 0xFFFFu;

  while (len > 0) {
    size_t chunk = (len < kNMax) ? len : kNMax;
    len -= chunk;

    while (chunk >= 16) {
      s1 += data[0];  s2 += s1;
      s1 += data[1];  s2 += s1;
      s1 += data[2];  s2 += s1;
      s1 += data[3];  s2 += s1;
      s1 += data[4];  s2 += s1;
      s1 += data[5];  s2 += s1;
      s1 += data[6];  s2 += s1;
      s1 += data[7];  s2 += s1;
      s1 += data[8];  s2 += s1;
      s1 += data[9];  s2 += s1;
      s1 += data[10]; s2 += s1;
      s1 += data[11]; s2 += s1;
      s1 += data[12]; s2 += s1;
      s1 += data[13]; s2 += s1;
      s1 += data[14]; s2 += s1;
      s1 += data[15]; s2 += s1;
      data += 16;
      chunk -= 16;
    }
    while (chunk--) {
      s1 += *data++;
      s2 += s1;
    }
    s1 %= kBase;
    s2 %= kBase;
  }

  return (s2 << 16) | s1;
}

int NativeInflater::Init(int window_bits) noexcept {
  bool wrap = true;
  int wb = window_bits;
  if (wb < 0) {
    wrap = false;
    wb = -wb;
  }
  if (wb < 8 || wb > 15) {
    state_ = State::kError;
    return kZStreamError;
  }
  window_bits_ = wb;
  wrap_ = wrap;
  return Reset();
}

int NativeInflater::Reset() noexcept {
  state_ = wrap_ ? State::kHeadCmf : State::kBlockHeader;
  bfinal_ = false;
  cmf_ = 0;
  bitbuf_ = 0;
  bitcnt_ = 0;
  total_in_ = 0;
  total_out_ = 0;
  adler_ = 1;
  tmp_have_ = 0;
  stored_rem_ = 0;
  hlit_ = 0;
  hdist_ = 0;
  hclen_ = 0;
  len_idx_ = 0;
  cur_lit_ = nullptr;
  cur_dist_ = nullptr;
  match_len_ = 0;
  match_dist_ = 0;
  win_pos_ = 0;
  win_have_ = 0;
  return kZOk;
}

void NativeInflater::AppendWindow(const uint8_t* src, size_t len) noexcept {
  if (len == 0) return;
  if (len >= kWindowSize) {
    std::memcpy(window_, src + (len - kWindowSize), kWindowSize);
    win_pos_ = 0;
    win_have_ = kWindowSize;
    return;
  }
  const size_t first = std::min(len, static_cast<size_t>(kWindowSize - win_pos_));
  std::memcpy(window_ + win_pos_, src, first);
  if (len > first) {
    std::memcpy(window_, src + first, len - first);
  }
  win_pos_ = static_cast<uint32_t>((win_pos_ + len) & kWindowMask);
  win_have_ = static_cast<uint32_t>(
      std::min<size_t>(kWindowSize, static_cast<size_t>(win_have_) + len));
}

int NativeInflater::Inflate(const uint8_t* in_buf,
                            uint32_t avail_in,
                            uint8_t* out_buf,
                            uint32_t avail_out,
                            int flush,
                            uint32_t* out_consumed,
                            uint32_t* out_produced) noexcept {
  const uint8_t* const in_start = in_buf;
  const uint8_t* in = in_buf;
  const uint8_t* const in_end = in_buf + avail_in;

  uint8_t* const out_start = out_buf;
  uint8_t* out = out_buf;
  uint8_t* const out_end = out_buf + avail_out;

  uint64_t bitbuf = bitbuf_;
  uint32_t bitcnt = bitcnt_;

  auto refill = [&]() noexcept {
    while (bitcnt <= 56 && in < in_end) {
      bitbuf |= static_cast<uint64_t>(*in++) << bitcnt;
      bitcnt += 8;
    }
  };

  // Read one whole aligned byte (draining bitbuf first before touching `in`).
  auto read_byte = [&](uint8_t& b) noexcept -> bool {
    if (bitcnt >= 8) {
      b = static_cast<uint8_t>(bitbuf & 0xFFu);
      bitbuf >>= 8;
      bitcnt -= 8;
      return true;
    }
    if (in < in_end) {
      b = *in++;
      return true;
    }
    return false;
  };

  auto copy_match = [&]() noexcept -> bool {
    // Returns true if full match finished, false if output buffer filled up.
    uint32_t rem = match_len_;
    const uint32_t dist = match_dist_;
    const size_t avail = static_cast<size_t>(out_end - out);
    if (avail == 0) return false;

    const size_t out_written = static_cast<size_t>(out - out_start);
    if (dist == 0 || dist > out_written + win_have_) {
      state_ = State::kError;
      return false;
    }

    uint32_t todo = static_cast<uint32_t>(std::min<size_t>(rem, avail));
    rem -= todo;

    // Step 1: If match begins inside the prior circular sliding window, copy that prefix.
    if (dist > out_written) {
      uint32_t back = static_cast<uint32_t>(dist - out_written);
      uint32_t from_win = std::min(todo, back);
      uint32_t src_pos = (win_pos_ - back) & kWindowMask;
      todo -= from_win;
      while (from_win > 0) {
        const uint32_t chunk = std::min(from_win, kWindowSize - src_pos);
        std::memcpy(out, window_ + src_pos, chunk);
        out += chunk;
        src_pos = (src_pos + chunk) & kWindowMask;
        from_win -= chunk;
      }
    }

    // Step 2: Copy remaining bytes from the current output buffer (handling overlap).
    if (todo > 0) {
      const uint8_t* src = out - dist;
      if (dist == 1) {
        std::memset(out, src[0], todo);
        out += todo;
      } else if (dist >= 8) {
        while (todo >= 8) {
          std::memcpy(out, src, 8);
          out += 8;
          src += 8;
          todo -= 8;
        }
        while (todo--) {
          *out++ = *src++;
        }
      } else {
        while (todo--) {
          *out++ = *src++;
        }
      }
    }

    match_len_ = rem;
    return rem == 0;
  };

  int status = kZOk;
  bool loop = true;

  while (loop) {
    switch (state_) {
      case State::kHeadCmf: {
        uint8_t b = 0;
        if (!read_byte(b)) {
          loop = false;
          break;
        }
        if ((b & 0x0Fu) != 8u || ((b >> 4) + 8u) > static_cast<uint32_t>(window_bits_)) {
          state_ = State::kError;
          status = kZDataError;
          loop = false;
          break;
        }
        cmf_ = b;
        state_ = State::kHeadFlg;
        break;
      }

      case State::kHeadFlg: {
        uint8_t flg = 0;
        if (!read_byte(flg)) {
          loop = false;
          break;
        }
        if ((((static_cast<uint32_t>(cmf_) << 8) + flg) % 31u) != 0u) {
          state_ = State::kError;
          status = kZDataError;
          loop = false;
          break;
        }
        if (flg & 0x20u) {
          // Preset dictionary (FDICT) — return Z_NEED_DICT.
          state_ = State::kError;
          status = kZNeedDict;
          loop = false;
          break;
        }
        state_ = State::kBlockHeader;
        break;
      }

      case State::kBlockHeader: {
        refill();
        if (bitcnt < 3) {
          loop = false;
          break;
        }
        bfinal_ = (bitbuf & 1u) != 0;
        const uint32_t btype = static_cast<uint32_t>((bitbuf >> 1) & 3u);
        bitbuf >>= 3;
        bitcnt -= 3;

        if (btype == 0) {
          // Drop remaining bits in current byte.
          const uint32_t drop = bitcnt & 7u;
          bitbuf >>= drop;
          bitcnt -= drop;
          tmp_have_ = 0;
          state_ = State::kStoredLen;
        } else if (btype == 1) {
          const auto& ft = GetFixedTables();
          cur_lit_ = ft.lit;
          cur_dist_ = ft.dist;
          state_ = State::kDecodeCodes;
        } else if (btype == 2) {
          state_ = State::kDynCounts;
        } else {
          state_ = State::kError;
          status = kZDataError;
          loop = false;
        }
        break;
      }

      case State::kStoredLen: {
        while (tmp_have_ < 4) {
          uint8_t b = 0;
          if (!read_byte(b)) {
            loop = false;
            break;
          }
          tmp_bytes_[tmp_have_++] = b;
        }
        if (!loop) break;

        const uint16_t len = static_cast<uint16_t>(
            tmp_bytes_[0] | (static_cast<uint16_t>(tmp_bytes_[1]) << 8));
        const uint16_t nlen = static_cast<uint16_t>(
            tmp_bytes_[2] | (static_cast<uint16_t>(tmp_bytes_[3]) << 8));
        if (static_cast<uint16_t>(len ^ nlen) != 0xFFFFu) {
          state_ = State::kError;
          status = kZDataError;
          loop = false;
          break;
        }
        stored_rem_ = len;
        if (stored_rem_ == 0) {
          tmp_have_ = 0;
          state_ = bfinal_ ? State::kCheckTrailer : State::kBlockHeader;
        } else {
          state_ = State::kStoredData;
        }
        break;
      }

      case State::kStoredData: {
        // First drain any whole bytes sitting in bitbuf (at most 7 bytes).
        while (stored_rem_ > 0 && bitcnt >= 8 && out < out_end) {
          *out++ = static_cast<uint8_t>(bitbuf & 0xFFu);
          bitbuf >>= 8;
          bitcnt -= 8;
          --stored_rem_;
        }
        // Bulk copy directly from `in` -> `out`.
        if (stored_rem_ > 0 && in < in_end && out < out_end) {
          const size_t n = std::min<size_t>(
              stored_rem_,
              std::min<size_t>(static_cast<size_t>(in_end - in),
                               static_cast<size_t>(out_end - out)));
          std::memcpy(out, in, n);
          in += n;
          out += n;
          stored_rem_ -= static_cast<uint32_t>(n);
        }
        if (stored_rem_ == 0) {
          tmp_have_ = 0;
          state_ = bfinal_ ? State::kCheckTrailer : State::kBlockHeader;
        } else {
          loop = false;
        }
        break;
      }

      case State::kDynCounts: {
        refill();
        if (bitcnt < 14) {
          loop = false;
          break;
        }
        hlit_ = static_cast<uint32_t>(bitbuf & 0x1Fu) + 257u;
        hdist_ = static_cast<uint32_t>((bitbuf >> 5) & 0x1Fu) + 1u;
        hclen_ = static_cast<uint32_t>((bitbuf >> 10) & 0x0Fu) + 4u;
        bitbuf >>= 14;
        bitcnt -= 14;
        if (hlit_ > 286u || hdist_ > 30u) {
          state_ = State::kError;
          status = kZDataError;
          loop = false;
          break;
        }
        std::memset(cl_lens_, 0, sizeof(cl_lens_));
        len_idx_ = 0;
        state_ = State::kDynCodeLens;
        break;
      }

      case State::kDynCodeLens: {
        while (len_idx_ < hclen_) {
          refill();
          if (bitcnt < 3) {
            loop = false;
            break;
          }
          cl_lens_[kClOrder[len_idx_++]] = static_cast<uint8_t>(bitbuf & 7u);
          bitbuf >>= 3;
          bitcnt -= 3;
        }
        if (!loop) break;

        if (!BuildHuffTable(cl_lens_, 19, 7, cl_table_, kClTableCap, false)) {
          state_ = State::kError;
          status = kZDataError;
          loop = false;
          break;
        }
        len_idx_ = 0;
        state_ = State::kDynLengths;
        break;
      }

      case State::kDynLengths: {
        const uint32_t total_lens = hlit_ + hdist_;
        while (len_idx_ < total_lens) {
          refill();
          uint32_t sym = 0;
          uint32_t bits = 0;
          const int rc = TryDecodeSym(bitbuf, bitcnt, cl_table_, 7, sym, bits);
          if (rc < 0) {
            state_ = State::kError;
            status = kZDataError;
            loop = false;
            break;
          }
          if (rc == 0) {
            loop = false;
            break;
          }
          if (sym < 16u) {
            bitbuf >>= bits;
            bitcnt -= bits;
            code_lens_[len_idx_++] = static_cast<uint8_t>(sym);
          } else {
            uint32_t extra_bits = 0;
            uint32_t repeat_base = 0;
            uint8_t fill_val = 0;
            if (sym == 16u) {
              if (len_idx_ == 0) {
                state_ = State::kError;
                status = kZDataError;
                loop = false;
                break;
              }
              extra_bits = 2;
              repeat_base = 3;
              fill_val = code_lens_[len_idx_ - 1];
            } else if (sym == 17u) {
              extra_bits = 3;
              repeat_base = 3;
              fill_val = 0;
            } else {
              extra_bits = 7;
              repeat_base = 11;
              fill_val = 0;
            }
            if (bitcnt < bits + extra_bits) {
              loop = false;
              break;
            }
            bitbuf >>= bits;
            bitcnt -= bits;
            const uint32_t rep =
                repeat_base +
                static_cast<uint32_t>(bitbuf & ((1u << extra_bits) - 1u));
            bitbuf >>= extra_bits;
            bitcnt -= extra_bits;
            if (len_idx_ + rep > total_lens) {
              state_ = State::kError;
              status = kZDataError;
              loop = false;
              break;
            }
            std::memset(code_lens_ + len_idx_, fill_val, rep);
            len_idx_ += rep;
          }
        }
        if (!loop) break;

        // End-of-block symbol (256) must have non-zero length.
        if (code_lens_[256] == 0) {
          state_ = State::kError;
          status = kZDataError;
          loop = false;
          break;
        }
        if (!BuildHuffTable(code_lens_, hlit_, kLitRootBits, lit_table_,
                            kLitTableCap, false) ||
            !BuildHuffTable(code_lens_ + hlit_, hdist_, kDistRootBits,
                            dist_table_, kDistTableCap, true)) {
          state_ = State::kError;
          status = kZDataError;
          loop = false;
          break;
        }
        cur_lit_ = lit_table_;
        cur_dist_ = dist_table_;
        state_ = State::kDecodeCodes;
        break;
      }

      case State::kDecodeCodes: {
        const uint32_t* const lit_tbl = cur_lit_;
        const uint32_t* const dist_tbl = cur_dist_;
        constexpr uint32_t kLitMask = (1u << kLitRootBits) - 1u;
        constexpr uint32_t kDistMask = (1u << kDistRootBits) - 1u;

        // Fast inner loop while plenty of input (>= 8B) and output (>= 266B) remain:
        // At most 15 (lit) + 5 (len extra) + 15 (dist) + 13 (dist extra) = 48 bits/sym!
        // A single 64-bit load refills bitbuf to 56..63 bits in 2 instructions.
        while (in_end - in >= 8 && out_end - out >= 266) {
          if (bitcnt < 48) {
            uint64_t next8 = 0;
            std::memcpy(&next8, in, 8);
            bitbuf |= next8 << bitcnt;
            const uint32_t adv = (63u - bitcnt) >> 3;
            in += adv;
            bitcnt += adv << 3;
            bitbuf &= (1ULL << bitcnt) - 1ULL;
          }

          uint32_t entry = lit_tbl[bitbuf & kLitMask];
          uint32_t sym = 0;
          if ((entry & kLinkFlag) == 0) [[likely]] {
            const uint32_t bits = entry & 0xFFu;
            if (bits == 0) [[unlikely]] {
              state_ = State::kError;
              status = kZDataError;
              loop = false;
              break;
            }
            bitbuf >>= bits;
            bitcnt -= bits;
            sym = (entry >> 8) & 0xFFFFu;
          } else {
            const uint32_t sub_base = (entry >> 8) & 0xFFFFu;
            const uint32_t sub_bits = entry & 0xFFu;
            const uint32_t sub =
                lit_tbl[sub_base + ((bitbuf >> kLitRootBits) & ((1u << sub_bits) - 1u))];
            const uint32_t sub_len = sub & 0xFFu;
            if (sub_len == 0) [[unlikely]] {
              state_ = State::kError;
              status = kZDataError;
              loop = false;
              break;
            }
            const uint32_t tot = kLitRootBits + sub_len;
            bitbuf >>= tot;
            bitcnt -= tot;
            sym = (sub >> 8) & 0xFFFFu;
          }

          if (sym < 256u) {
            *out++ = static_cast<uint8_t>(sym);
            continue;
          }
          if (sym == 256u) {
            tmp_have_ = 0;
            state_ = bfinal_ ? State::kCheckTrailer : State::kBlockHeader;
            break;
          }
          if (sym > 285u) [[unlikely]] {
            state_ = State::kError;
            status = kZDataError;
            loop = false;
            break;
          }

          const uint32_t lidx = sym - 257u;
          const uint32_t lextra = kLenExtra[lidx];
          uint32_t mlen =
              kLenBase[lidx] + static_cast<uint32_t>(bitbuf & ((1u << lextra) - 1u));
          bitbuf >>= lextra;
          bitcnt -= lextra;

          uint32_t dentry = dist_tbl[bitbuf & kDistMask];
          uint32_t dsym = 0;
          if ((dentry & kLinkFlag) == 0) [[likely]] {
            const uint32_t bits = dentry & 0xFFu;
            if (bits == 0) [[unlikely]] {
              state_ = State::kError;
              status = kZDataError;
              loop = false;
              break;
            }
            bitbuf >>= bits;
            bitcnt -= bits;
            dsym = (dentry >> 8) & 0xFFFFu;
          } else {
            const uint32_t sub_base = (dentry >> 8) & 0xFFFFu;
            const uint32_t sub_bits = dentry & 0xFFu;
            const uint32_t sub =
                dist_tbl[sub_base + ((bitbuf >> kDistRootBits) & ((1u << sub_bits) - 1u))];
            const uint32_t sub_len = sub & 0xFFu;
            if (sub_len == 0) [[unlikely]] {
              state_ = State::kError;
              status = kZDataError;
              loop = false;
              break;
            }
            const uint32_t tot = kDistRootBits + sub_len;
            bitbuf >>= tot;
            bitcnt -= tot;
            dsym = (sub >> 8) & 0xFFFFu;
          }

          if (dsym >= 30u) [[unlikely]] {
            state_ = State::kError;
            status = kZDataError;
            loop = false;
            break;
          }

          const uint32_t dextra = kDistExtra[dsym];
          const uint32_t mdist =
              kDistBase[dsym] + static_cast<uint32_t>(bitbuf & ((1u << dextra) - 1u));
          bitbuf >>= dextra;
          bitcnt -= dextra;

          // Ultra-fast in-buffer LZ77 match copy (out_end - out >= 266 >= mlen + 8).
          const size_t out_written = static_cast<size_t>(out - out_start);
          if (mdist <= out_written) [[likely]] {
            const uint8_t* src = out - mdist;
            if (mdist >= 8) {
              uint8_t* dst = out;
              uint8_t* const stop = out + mlen;
              do {
                std::memcpy(dst, src, 8);
                dst += 8;
                src += 8;
              } while (dst < stop);
              out = stop;
            } else if (mdist == 1) {
              std::memset(out, src[0], mlen);
              out += mlen;
            } else {
              for (uint32_t k = 0; k < mlen; ++k) {
                out[k] = src[k];
              }
              out += mlen;
            }
          } else {
            match_len_ = mlen;
            match_dist_ = mdist;
            if (!copy_match()) {
              if (state_ == State::kError) {
                status = kZDataError;
              } else {
                state_ = State::kCopyMatch;
              }
              loop = false;
              break;
            }
          }
        }

        if (state_ != State::kDecodeCodes || !loop) break;

        // Safe boundary / resumable loop when near input or output buffer end.
        // Note: must still consume EOB (sym == 256) and trailer even when out == out_end
        // so exact-sized output buffers reach Z_STREAM_END in a single call!
        while (state_ == State::kDecodeCodes) {
          refill();

          uint32_t sym = 0;
          uint32_t lbits = 0;
          const int lrc =
              TryDecodeSym(bitbuf, bitcnt, lit_tbl, kLitRootBits, sym, lbits);
          if (lrc < 0) {
            state_ = State::kError;
            status = kZDataError;
            loop = false;
            break;
          }
          if (lrc == 0) {
            loop = false;
            break;
          }

          if (sym == 256u) {
            bitbuf >>= lbits;
            bitcnt -= lbits;
            tmp_have_ = 0;
            state_ = bfinal_ ? State::kCheckTrailer : State::kBlockHeader;
            break;
          }
          if (out == out_end) {
            loop = false;
            break;
          }
          if (sym < 256u) {
            bitbuf >>= lbits;
            bitcnt -= lbits;
            *out++ = static_cast<uint8_t>(sym);
            continue;
          }
          if (sym > 285u) {
            state_ = State::kError;
            status = kZDataError;
            loop = false;
            break;
          }

          // Peek length extra + distance symbol + distance extra before committing bits,
          // so if input ends mid-pair we resume cleanly on the next chunk!
          const uint32_t lidx = sym - 257u;
          const uint32_t lextra = kLenExtra[lidx];
          if (bitcnt < lbits + lextra) {
            loop = false;
            break;
          }
          const uint64_t after_len = bitbuf >> (lbits + lextra);
          const uint32_t bits_after_len = bitcnt - (lbits + lextra);

          uint32_t dsym = 0;
          uint32_t dbits = 0;
          const int drc = TryDecodeSym(after_len, bits_after_len, dist_tbl,
                                       kDistRootBits, dsym, dbits);
          if (drc < 0) {
            state_ = State::kError;
            status = kZDataError;
            loop = false;
            break;
          }
          if (drc == 0) {
            loop = false;
            break;
          }
          if (dsym >= 30u) {
            state_ = State::kError;
            status = kZDataError;
            loop = false;
            break;
          }
          const uint32_t dextra = kDistExtra[dsym];
          if (bits_after_len < dbits + dextra) {
            loop = false;
            break;
          }

          // Commit all bits for the (length, distance) pair now.
          const uint32_t mlen =
              kLenBase[lidx] +
              static_cast<uint32_t>((bitbuf >> lbits) & ((1u << lextra) - 1u));
          const uint32_t mdist =
              kDistBase[dsym] +
              static_cast<uint32_t>((after_len >> dbits) & ((1u << dextra) - 1u));
          const uint32_t consume = lbits + lextra + dbits + dextra;
          bitbuf >>= consume;
          bitcnt -= consume;

          match_len_ = mlen;
          match_dist_ = mdist;
          if (!copy_match()) {
            if (state_ == State::kError) {
              status = kZDataError;
            } else {
              state_ = State::kCopyMatch;
            }
            loop = false;
            break;
          }
        }
        break;
      }

      case State::kCopyMatch: {
        if (!copy_match()) {
          if (state_ == State::kError) {
            status = kZDataError;
          }
          loop = false;
        } else {
          state_ = State::kDecodeCodes;
        }
        break;
      }

      case State::kCheckTrailer: {
        if (!wrap_) {
          // Raw deflate: return unconsumed whole bytes from bitbuf to `in` if possible.
          const uint32_t drop = bitcnt & 7u;
          bitbuf >>= drop;
          bitcnt -= drop;
          const uint32_t extra = bitcnt >> 3;
          if (extra > 0 && extra <= static_cast<uint32_t>(in - in_start)) {
            in -= extra;
            bitbuf = 0;
            bitcnt = 0;
          }
          state_ = State::kDone;
          status = kZStreamEnd;
          loop = false;
          break;
        }

        if (tmp_have_ == 0) {
          const uint32_t drop = bitcnt & 7u;
          bitbuf >>= drop;
          bitcnt -= drop;
        }
        while (tmp_have_ < 4) {
          uint8_t b = 0;
          if (!read_byte(b)) {
            loop = false;
            break;
          }
          tmp_bytes_[tmp_have_++] = b;
        }
        if (!loop) break;

        // Flush Adler-32 on output produced so far before verifying trailer.
        const size_t produced_now = static_cast<size_t>(out - out_start);
        if (produced_now > 0) {
          adler_ = FastAdler32(adler_, out_start, produced_now);
        }

        const uint32_t expected =
            (static_cast<uint32_t>(tmp_bytes_[0]) << 24) |
            (static_cast<uint32_t>(tmp_bytes_[1]) << 16) |
            (static_cast<uint32_t>(tmp_bytes_[2]) << 8) |
            static_cast<uint32_t>(tmp_bytes_[3]);

        // Put back any pre-fetched trailing whole bytes to `in` so avail_in matches zlib.
        const uint32_t extra = bitcnt >> 3;
        if (extra > 0 && extra <= static_cast<uint32_t>(in - in_start)) {
          in -= extra;
          bitbuf = 0;
          bitcnt = 0;
        }

        if (expected != adler_) {
          state_ = State::kError;
          status = kZDataError;
        } else {
          state_ = State::kDone;
          status = kZStreamEnd;
        }
        loop = false;
        break;
      }

      case State::kDone: {
        status = kZStreamEnd;
        loop = false;
        break;
      }

      case State::kError:
      default: {
        status = kZDataError;
        loop = false;
        break;
      }
    }
  }

  // Return any pre-fetched whole bytes from the top of bitbuf whenever we stopped
  // due to stream completion or output buffer full (never when starving for input).
  if (state_ == State::kDone || out == out_end) {
    const uint32_t whole = bitcnt >> 3;
    const uint32_t can_return =
        std::min<uint32_t>(whole, static_cast<uint32_t>(in - in_start));
    if (can_return > 0) {
      in -= can_return;
      bitcnt -= can_return << 3;
      bitbuf &= (bitcnt == 64u) ? ~0ULL : ((1ULL << bitcnt) - 1ULL);
    }
  }

  bitbuf_ = bitbuf;
  bitcnt_ = bitcnt;

  const uint32_t consumed = static_cast<uint32_t>(in - in_start);
  const uint32_t produced = static_cast<uint32_t>(out - out_start);
  total_in_ += consumed;
  total_out_ += produced;

  // Update Adler-32 (unless already updated in kCheckTrailer) and sliding window.
  if (produced > 0) {
    if (wrap_ && status != kZStreamEnd && state_ != State::kError) {
      adler_ = FastAdler32(adler_, out_start, produced);
    }
    if (status != kZStreamEnd) {
      AppendWindow(out_start, produced);
    }
  }

  if (out_consumed) *out_consumed = consumed;
  if (out_produced) *out_produced = produced;

  // Match zlib 1.1.4 Z_BUF_ERROR semantics exactly.
  if (status == kZOk) {
    if (flush == kZFinish) {
      status = kZBufError;
    } else if (consumed == 0 && produced == 0) {
      status = kZBufError;
    }
  }
  return status;
}

uint32_t NativeRefpackDecompress(uint8_t* dst, const uint8_t* src) noexcept {
  if (!src) return 0;

  const uint8_t* s = src;
  uint8_t* d = dst;

  // 2-byte big-endian RefPack header flags (matches sub_82449D48 lines 10899-10967).
  const uint32_t type = (static_cast<uint32_t>(s[0]) << 8) | s[1];
  s += 2;

  uint32_t uncomp_size = 0;
  if (type & 0x8000u) {
    // 4-byte uncompressed size (plus optional 4-byte compressed size if bit 8 set).
    if (type & 0x0100u) s += 4;
    uncomp_size = (static_cast<uint32_t>(s[0]) << 24) |
                  (static_cast<uint32_t>(s[1]) << 16) |
                  (static_cast<uint32_t>(s[2]) << 8) |
                  static_cast<uint32_t>(s[3]);
    s += 4;
  } else {
    // 3-byte uncompressed size (plus optional 3-byte compressed size if bit 8 set).
    if (type & 0x0100u) s += 3;
    uncomp_size = (static_cast<uint32_t>(s[0]) << 16) |
                  (static_cast<uint32_t>(s[1]) << 8) |
                  static_cast<uint32_t>(s[2]);
    s += 3;
  }

  for (;;) {
    const uint8_t first = *s++;
    if ((first & 0x80u) == 0) {
      // 2-byte command: lit_len = first & 3, match_len = ((first >> 2) & 7) + 3,
      // dist = (((first & 0x60) << 3) | second) + 1.
      const uint8_t second = *s++;
      const uint32_t lit = first & 3u;
      for (uint32_t i = 0; i < lit; ++i) *d++ = *s++;

      const uint32_t dist = (((static_cast<uint32_t>(first) & 0x60u) << 3) | second) + 1u;
      const uint32_t mlen = ((first >> 2) & 7u) + 3u;
      const uint8_t* ref = d - dist;
      for (uint32_t i = 0; i < mlen; ++i) *d++ = *ref++;
    } else if ((first & 0x40u) == 0) {
      // 3-byte command: lit_len = second >> 6, match_len = (first & 0x3F) + 4,
      // dist = (((second & 0x3F) << 8) | third) + 1.
      const uint8_t second = *s++;
      const uint8_t third = *s++;
      const uint32_t lit = second >> 6;
      for (uint32_t i = 0; i < lit; ++i) *d++ = *s++;

      const uint32_t dist =
          (((static_cast<uint32_t>(second) & 0x3Fu) << 8) | third) + 1u;
      const uint32_t mlen = (first & 0x3Fu) + 4u;
      const uint8_t* ref = d - dist;
      if (dist >= 8 && mlen >= 8) {
        uint32_t rem = mlen;
        while (rem >= 8) {
          std::memcpy(d, ref, 8);
          d += 8;
          ref += 8;
          rem -= 8;
        }
        while (rem--) *d++ = *ref++;
      } else if (dist == 1) {
        std::memset(d, ref[0], mlen);
        d += mlen;
      } else {
        for (uint32_t i = 0; i < mlen; ++i) *d++ = *ref++;
      }
    } else if ((first & 0x20u) == 0) {
      // 4-byte command: lit_len = first & 3,
      // dist = (((first & 0x10) << 12) | (second << 8) | third) + 1,
      // match_len = (((first & 0x0C) << 6) | fourth) + 5.
      const uint8_t second = *s++;
      const uint8_t third = *s++;
      const uint8_t fourth = *s++;
      const uint32_t lit = first & 3u;
      for (uint32_t i = 0; i < lit; ++i) *d++ = *s++;

      const uint32_t dist =
          (((static_cast<uint32_t>(first) & 0x10u) << 12) |
           (static_cast<uint32_t>(second) << 8) | third) +
          1u;
      const uint32_t mlen =
          (((static_cast<uint32_t>(first) & 0x0Cu) << 6) | fourth) + 5u;
      const uint8_t* ref = d - dist;
      if (dist >= 8 && mlen >= 8) {
        uint32_t rem = mlen;
        while (rem >= 8) {
          std::memcpy(d, ref, 8);
          d += 8;
          ref += 8;
          rem -= 8;
        }
        while (rem--) *d++ = *ref++;
      } else if (dist == 1) {
        std::memset(d, ref[0], mlen);
        d += mlen;
      } else {
        for (uint32_t i = 0; i < mlen; ++i) *d++ = *ref++;
      }
    } else {
      // Literal run: ((first & 0x1F) + 1) * 4 bytes if <= 112; else stop code (first & 3).
      const uint32_t run = ((static_cast<uint32_t>(first) & 0x1Fu) + 1u) << 2;
      if (run <= 112u) {
        std::memcpy(d, s, run);
        s += run;
        d += run;
      } else {
        const uint32_t tail = first & 3u;
        for (uint32_t i = 0; i < tail; ++i) *d++ = *s++;
        break;
      }
    }
  }

  return uncomp_size;
}

}  // namespace nascar09::io
