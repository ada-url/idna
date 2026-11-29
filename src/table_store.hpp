// Runtime store for compressed Unicode/IDNA tables.
// Large tables are DEFLATE-compressed (read-only) and expanded once on first
// use into a heap buffer so the working set does not bloat the on-disk binary.
// Hot-path lookups use the same O(1) multi-stage layout as the pre-compression
// code; compression only affects on-disk size and one-time init.
//
// Thread-safe without mutex: atomic CAS + spin-wait. ensure_tables() returns
// false if initialization fails. A corrupt blob stays failed for the process.
// An allocation failure is not latched: a later call tries again. Callers
// must treat a false return as a hard error and not touch table pointers.
#pragma once

#include "raw_inflate.hpp"
#include "table_blob.inc"

#include <atomic>
#include <bit>
#include <cstdint>
#include <cstddef>
#include <new>

namespace ada::idna {

// table_blob.inc is packed little-endian (see scripts/pack_tables.py). After
// inflate the multi-byte sections must be converted to host endianness so
// big-endian platforms (s390x) can load uint16_t/uint32_t/uint64_t natively.
// CRC is checked on the raw little-endian payload before any conversion.
namespace detail {

template <typename T>
inline void bswap_inplace(T* data, size_t count) noexcept {
  if constexpr (std::endian::native == std::endian::little) {
    (void)data;
    (void)count;
    return;
  }
  for (size_t i = 0; i < count; ++i) {
    if constexpr (sizeof(T) == 2) {
#if defined(__GNUC__) || defined(__clang__)
      data[i] =
          static_cast<T>(__builtin_bswap16(static_cast<uint16_t>(data[i])));
#else
      const auto v = static_cast<uint16_t>(data[i]);
      data[i] = static_cast<T>(static_cast<uint16_t>((v >> 8) | (v << 8)));
#endif
    } else if constexpr (sizeof(T) == 4) {
#if defined(__GNUC__) || defined(__clang__)
      data[i] =
          static_cast<T>(__builtin_bswap32(static_cast<uint32_t>(data[i])));
#else
      auto v = static_cast<uint32_t>(data[i]);
      v = ((v & 0x000000FFu) << 24) | ((v & 0x0000FF00u) << 8) |
          ((v & 0x00FF0000u) >> 8) | ((v & 0xFF000000u) >> 24);
      data[i] = static_cast<T>(v);
#endif
    } else if constexpr (sizeof(T) == 8) {
#if defined(__GNUC__) || defined(__clang__)
      data[i] =
          static_cast<T>(__builtin_bswap64(static_cast<uint64_t>(data[i])));
#else
      auto v = static_cast<uint64_t>(data[i]);
      v = ((v & 0x00000000000000FFull) << 56) |
          ((v & 0x000000000000FF00ull) << 40) |
          ((v & 0x0000000000FF0000ull) << 24) |
          ((v & 0x00000000FF000000ull) << 8) |
          ((v & 0x000000FF00000000ull) >> 8) |
          ((v & 0x0000FF0000000000ull) >> 24) |
          ((v & 0x00FF000000000000ull) >> 40) |
          ((v & 0xFF00000000000000ull) >> 56);
      data[i] = static_cast<T>(v);
#endif
    } else {
      static_assert(sizeof(T) == 2 || sizeof(T) == 4 || sizeof(T) == 8);
    }
  }
}

// Convert every multi-byte section of the inflated little-endian blob to host
// order. Single-byte sections are left unchanged. Safe no-op on little-endian.
inline void convert_table_blob_to_host_endian(uint8_t* buffer) noexcept {
  if constexpr (std::endian::native == std::endian::little) {
    (void)buffer;
    return;
  }
  auto u16 = [&](size_t off, size_t count) {
    bswap_inplace(reinterpret_cast<uint16_t*>(buffer + off), count);
  };
  auto u32 = [&](size_t off, size_t count) {
    bswap_inplace(reinterpret_cast<uint32_t*>(buffer + off), count);
  };
  auto u64 = [&](size_t off, size_t count) {
    bswap_inplace(reinterpret_cast<uint64_t*>(buffer + off), count);
  };

  u16(table_blob::off_idna_stage1, table_blob::count_idna_stage1);
  u16(table_blob::off_idna_stage2, table_blob::count_idna_stage2);
  u64(table_blob::off_idna_bool_blocks, table_blob::count_idna_bool_blocks);
  u16(table_blob::off_decomposition_block,
      table_blob::count_decomposition_block);
  u32(table_blob::off_decomposition_data, table_blob::count_decomposition_data);
  u16(table_blob::off_composition_block, table_blob::count_composition_block);
  u32(table_blob::off_composition_data, table_blob::count_composition_data);
  u32(table_blob::off_id_continue_flat, table_blob::count_id_continue_flat);
  u32(table_blob::off_id_start_flat, table_blob::count_id_start_flat);
  u32(table_blob::off_combining_flat, table_blob::count_combining_flat);
  u32(table_blob::off_joining_start, table_blob::count_joining_start);
  u32(table_blob::off_joining_final, table_blob::count_joining_final);
}

}  // namespace detail

// --- Blob layout invariants --------------------------------------------------
static_assert(table_blob::count_decomposition_index == 4352);
static_assert(table_blob::count_ccc_index == 4352);
static_assert(table_blob::count_composition_index == 4352);
static_assert(table_blob::count_decomposition_block ==
              table_blob::decomposition_block_rows *
                  table_blob::decomposition_block_cols);
static_assert(table_blob::count_ccc_block ==
              table_blob::ccc_block_rows * table_blob::ccc_block_cols);
static_assert(table_blob::count_composition_block ==
              table_blob::composition_block_rows *
                  table_blob::composition_block_cols);
static_assert(table_blob::count_nfc_qc_index == 4352);
static_assert(table_blob::count_nfc_qc_block ==
              table_blob::nfc_qc_block_rows * table_blob::nfc_qc_block_cols);
static_assert(table_blob::count_dir_index == 4352);
static_assert(table_blob::count_dir_block ==
              table_blob::dir_block_rows * table_blob::dir_block_cols);
static_assert(
    table_blob::count_joining_start == table_blob::joining_table_count &&
    table_blob::count_joining_final == table_blob::joining_table_count &&
    table_blob::count_joining_value == table_blob::joining_table_count);
static_assert(table_blob::count_id_continue_flat ==
              table_blob::id_continue_count * 2);
static_assert(table_blob::count_id_start_flat ==
              table_blob::id_start_count * 2);
static_assert(table_blob::count_combining_flat ==
              table_blob::combining_range_count * 2);
static_assert(table_blob::off_idna_stage1 % alignof(uint16_t) == 0);
static_assert(table_blob::off_idna_stage2 % alignof(uint16_t) == 0);
static_assert(table_blob::off_idna_bool_blocks % alignof(uint64_t) == 0);
static_assert(table_blob::off_decomposition_block % alignof(uint16_t) == 0);
static_assert(table_blob::off_decomposition_data % alignof(char32_t) == 0);
static_assert(table_blob::off_composition_block % alignof(uint16_t) == 0);
static_assert(table_blob::off_composition_data % alignof(char32_t) == 0);
static_assert(table_blob::off_id_continue_flat % alignof(uint32_t) == 0);
static_assert(table_blob::off_id_start_flat % alignof(uint32_t) == 0);
static_assert(table_blob::off_combining_flat % alignof(uint32_t) == 0);
static_assert(table_blob::off_joining_start % alignof(uint32_t) == 0);
static_assert(table_blob::off_joining_final % alignof(uint32_t) == 0);
static_assert(table_blob::compressed_size == sizeof(table_blob::compressed));

// Every section must lie entirely inside the uncompressed buffer.
#define ADA_IDNA_SECTION_IN_BOUNDS(off, count, width)                       \
  static_assert((off) + (count) * (width) <= table_blob::uncompressed_size, \
                #off " overflows uncompressed buffer")
ADA_IDNA_SECTION_IN_BOUNDS(table_blob::off_idna_stage1,
                           table_blob::count_idna_stage1, 2);
ADA_IDNA_SECTION_IN_BOUNDS(table_blob::off_idna_stage2,
                           table_blob::count_idna_stage2, 2);
ADA_IDNA_SECTION_IN_BOUNDS(table_blob::off_idna_bool_blocks,
                           table_blob::count_idna_bool_blocks, 8);
ADA_IDNA_SECTION_IN_BOUNDS(table_blob::off_idna_utf8_mappings,
                           table_blob::count_idna_utf8_mappings, 1);
ADA_IDNA_SECTION_IN_BOUNDS(table_blob::off_decomposition_index,
                           table_blob::count_decomposition_index, 1);
ADA_IDNA_SECTION_IN_BOUNDS(table_blob::off_decomposition_block,
                           table_blob::count_decomposition_block, 2);
ADA_IDNA_SECTION_IN_BOUNDS(table_blob::off_decomposition_data,
                           table_blob::count_decomposition_data, 4);
ADA_IDNA_SECTION_IN_BOUNDS(table_blob::off_ccc_index,
                           table_blob::count_ccc_index, 1);
ADA_IDNA_SECTION_IN_BOUNDS(table_blob::off_ccc_block,
                           table_blob::count_ccc_block, 1);
ADA_IDNA_SECTION_IN_BOUNDS(table_blob::off_composition_index,
                           table_blob::count_composition_index, 1);
ADA_IDNA_SECTION_IN_BOUNDS(table_blob::off_composition_block,
                           table_blob::count_composition_block, 2);
ADA_IDNA_SECTION_IN_BOUNDS(table_blob::off_composition_data,
                           table_blob::count_composition_data, 4);
ADA_IDNA_SECTION_IN_BOUNDS(table_blob::off_nfc_qc_index,
                           table_blob::count_nfc_qc_index, 1);
ADA_IDNA_SECTION_IN_BOUNDS(table_blob::off_nfc_qc_block,
                           table_blob::count_nfc_qc_block, 1);
ADA_IDNA_SECTION_IN_BOUNDS(table_blob::off_id_continue_flat,
                           table_blob::count_id_continue_flat, 4);
ADA_IDNA_SECTION_IN_BOUNDS(table_blob::off_id_start_flat,
                           table_blob::count_id_start_flat, 4);
ADA_IDNA_SECTION_IN_BOUNDS(table_blob::off_dir_index,
                           table_blob::count_dir_index, 1);
ADA_IDNA_SECTION_IN_BOUNDS(table_blob::off_dir_block,
                           table_blob::count_dir_block, 1);
ADA_IDNA_SECTION_IN_BOUNDS(table_blob::off_combining_flat,
                           table_blob::count_combining_flat, 4);
ADA_IDNA_SECTION_IN_BOUNDS(table_blob::off_joining_start,
                           table_blob::count_joining_start, 4);
ADA_IDNA_SECTION_IN_BOUNDS(table_blob::off_joining_final,
                           table_blob::count_joining_final, 4);
ADA_IDNA_SECTION_IN_BOUNDS(table_blob::off_joining_value,
                           table_blob::count_joining_value, 1);
#undef ADA_IDNA_SECTION_IN_BOUNDS

// --- Mapping -----------------------------------------------------------------
inline const uint16_t* idna_stage1 = nullptr;
inline const uint16_t* idna_stage2 = nullptr;
inline const uint64_t* idna_bool_blocks = nullptr;
inline const uint8_t* idna_utf8_mappings = nullptr;

// --- Normalization (O(1) multi-stage) ----------------------------------------
inline const uint8_t* decomposition_index = nullptr;
inline const uint16_t* decomposition_block_flat = nullptr;
inline const char32_t* decomposition_data = nullptr;
inline const uint8_t* ccc_index = nullptr;
inline const uint8_t* ccc_block_flat = nullptr;
inline const uint8_t* composition_index = nullptr;
inline const uint16_t* composition_block_flat = nullptr;
inline const char32_t* composition_data = nullptr;
inline const uint8_t* nfc_qc_index = nullptr;
inline const uint8_t* nfc_qc_block_flat = nullptr;

// --- Identifier --------------------------------------------------------------
// Pointer-to-array alias. CF17 vs CF22 disagree on spacing inside (*)[2].
// clang-format off
using range_pair_ptr = const uint32_t(*)[2];
// clang-format on
inline range_pair_ptr id_continue = nullptr;
inline range_pair_ptr id_start = nullptr;

// --- Validity ----------------------------------------------------------------
inline const uint8_t* dir_index = nullptr;
inline const uint8_t* dir_block_flat = nullptr;
inline range_pair_ptr combining_ranges = nullptr;
inline const uint32_t* joining_start = nullptr;
inline const uint32_t* joining_final = nullptr;
inline const uint8_t* joining_value = nullptr;

inline constexpr size_t id_continue_count = table_blob::id_continue_count;
inline constexpr size_t id_start_count = table_blob::id_start_count;
inline constexpr size_t joining_table_count = table_blob::joining_table_count;
inline constexpr size_t combining_range_count =
    table_blob::combining_range_count;
inline constexpr size_t idna_utf8_mappings_size =
    table_blob::count_idna_utf8_mappings;
inline constexpr size_t decomposition_data_size =
    table_blob::count_decomposition_data;
inline constexpr size_t composition_data_size =
    table_blob::count_composition_data;

inline constexpr size_t kDecompBlockCols =
    table_blob::decomposition_block_cols;                            // 257
inline constexpr size_t kCccBlockCols = table_blob::ccc_block_cols;  // 256
inline constexpr size_t kCompBlockCols =
    table_blob::composition_block_cols;  // 257
inline constexpr size_t kDecompBlockRows = table_blob::decomposition_block_rows;
inline constexpr size_t kCccBlockRows = table_blob::ccc_block_rows;
inline constexpr size_t kCompBlockRows = table_blob::composition_block_rows;
inline constexpr size_t kNfcQcBlockCols = table_blob::nfc_qc_block_cols;  // 256
inline constexpr size_t kNfcQcBlockRows = table_blob::nfc_qc_block_rows;
inline constexpr size_t kDirBlockCols = table_blob::dir_block_cols;  // 256
inline constexpr size_t kDirBlockRows = table_blob::dir_block_rows;

// Init state: 0=uninit, 1=in progress, 2=ready, 3=failed.
inline constexpr uint8_t kTablesUninit = 0;
inline constexpr uint8_t kTablesInProgress = 1;
inline constexpr uint8_t kTablesReady = 2;
inline constexpr uint8_t kTablesFailed = 3;

inline std::atomic<uint8_t> tables_init_state{kTablesUninit};
// Process-lifetime allocation published only by the winning init thread.
// Never freed: shared read-only data for the process. Do not dlclose a DSO
// that owns this buffer while other code may still call into ada::idna.
inline uint8_t* tables_buffer = nullptr;

// Cap spin-wait so a stuck peer cannot hang the process forever.
inline constexpr uint64_t kTablesSpinLimit = 1'000'000'000ull;

// ISO HDLC / zlib CRC-32 of the uncompressed table payload.
[[nodiscard]] inline uint32_t crc32_ieee(const uint8_t* data,
                                         size_t len) noexcept {
  uint32_t c = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; ++i) {
    c ^= data[i];
    for (int k = 0; k < 8; ++k) {
      const uint32_t mask = 0u - (c & 1u);
      c = (c >> 1) ^ (0xEDB88320u & mask);
    }
  }
  return ~c;
}

[[nodiscard]] inline bool tables_are_ready() noexcept {
  return tables_init_state.load(std::memory_order_acquire) == kTablesReady;
}

// Returns true only when all table pointers are safe to use.
[[nodiscard]] inline bool ensure_tables() noexcept {
  uint8_t state = tables_init_state.load(std::memory_order_acquire);
  if (state == kTablesReady) {
    return true;
  }
  if (state == kTablesFailed) {
    return false;
  }

  uint8_t expected = kTablesUninit;
  if (tables_init_state.compare_exchange_strong(expected, kTablesInProgress,
                                                std::memory_order_acq_rel,
                                                std::memory_order_acquire)) {
    uint8_t* buffer = new (std::nothrow) uint8_t[table_blob::uncompressed_size];
    if (buffer == nullptr) {
      // Leave the state uninitialized so a later call can retry. A corrupt
      // blob (below) is permanent; running out of memory may not be.
      // LCOV_EXCL_START
      tables_init_state.store(kTablesUninit, std::memory_order_release);
      return false;
      // LCOV_EXCL_STOP
    }

    const size_t n = deflate::inflate_raw(table_blob::compressed,
                                          table_blob::compressed_size, buffer,
                                          table_blob::uncompressed_size);
    if (n != table_blob::uncompressed_size ||
        crc32_ieee(buffer, n) != table_blob::uncompressed_crc32) {
      delete[] buffer;
      tables_init_state.store(kTablesFailed, std::memory_order_release);
      return false;
    }

    // LE payload verified; convert multi-byte fields for big-endian hosts.
    detail::convert_table_blob_to_host_endian(buffer);

    auto at = [&](size_t off) noexcept -> const uint8_t* {
      return buffer + off;
    };

    // Publish all non-atomic pointers before READY. Waiters synchronize via
    // acquire on tables_init_state and then observe these writes.
    idna_stage1 =
        reinterpret_cast<const uint16_t*>(at(table_blob::off_idna_stage1));
    idna_stage2 =
        reinterpret_cast<const uint16_t*>(at(table_blob::off_idna_stage2));
    idna_bool_blocks =
        reinterpret_cast<const uint64_t*>(at(table_blob::off_idna_bool_blocks));
    idna_utf8_mappings = at(table_blob::off_idna_utf8_mappings);

    decomposition_index = at(table_blob::off_decomposition_index);
    decomposition_block_flat = reinterpret_cast<const uint16_t*>(
        at(table_blob::off_decomposition_block));
    decomposition_data = reinterpret_cast<const char32_t*>(
        at(table_blob::off_decomposition_data));
    ccc_index = at(table_blob::off_ccc_index);
    ccc_block_flat = at(table_blob::off_ccc_block);
    composition_index = at(table_blob::off_composition_index);
    composition_block_flat = reinterpret_cast<const uint16_t*>(
        at(table_blob::off_composition_block));
    composition_data =
        reinterpret_cast<const char32_t*>(at(table_blob::off_composition_data));
    nfc_qc_index = at(table_blob::off_nfc_qc_index);
    nfc_qc_block_flat = at(table_blob::off_nfc_qc_block);

    id_continue =
        reinterpret_cast<range_pair_ptr>(at(table_blob::off_id_continue_flat));
    id_start =
        reinterpret_cast<range_pair_ptr>(at(table_blob::off_id_start_flat));

    dir_index = at(table_blob::off_dir_index);
    dir_block_flat = at(table_blob::off_dir_block);
    combining_ranges =
        reinterpret_cast<range_pair_ptr>(at(table_blob::off_combining_flat));
    joining_start =
        reinterpret_cast<const uint32_t*>(at(table_blob::off_joining_start));
    joining_final =
        reinterpret_cast<const uint32_t*>(at(table_blob::off_joining_final));
    joining_value = at(table_blob::off_joining_value);

    tables_buffer = buffer;
    tables_init_state.store(kTablesReady, std::memory_order_release);
    return true;
  }

  // Another thread owns init (or finished between our loads).
  for (uint64_t spins = 0; spins < kTablesSpinLimit; ++spins) {
    state = tables_init_state.load(std::memory_order_acquire);
    if (state == kTablesReady) {
      return true;
    }
    // Failed is permanent. Uninit means the peer gave up after a failed
    // allocation: do not spin, the next call can take the init slot. One
    // comparison, same shape as the old Failed check, so this wait loop does
    // not grow the unity translation unit.
    // LCOV_EXCL_START
    if (state != kTablesInProgress) {
      return false;
    }
    // LCOV_EXCL_STOP
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || \
    defined(_M_IX86)
#if defined(__GNUC__) || defined(__clang__)
    __builtin_ia32_pause();
#endif
#elif defined(__aarch64__) || defined(_M_ARM64)
#if defined(__GNUC__) || defined(__clang__)
    asm volatile("yield" ::: "memory");
#endif
#endif
  }
  // Timed out waiting for a peer - treat as failure rather than hang.
  return false;
}

// O(1) multi-stage accessors. Block indices from the tables are uint8_t and
// theoretically can be out of range if the blob is corrupt; clamp to a valid
// empty/default row (index 0) instead of reading OOB.
inline const uint16_t* decomposition_block_row(uint8_t bi) noexcept {
  if (bi >= kDecompBlockRows) {
    bi = 0;
  }
  return decomposition_block_flat + static_cast<size_t>(bi) * kDecompBlockCols;
}

inline const uint8_t* ccc_block_row(uint8_t bi) noexcept {
  if (bi >= kCccBlockRows) {
    bi = 0;
  }
  return ccc_block_flat + static_cast<size_t>(bi) * kCccBlockCols;
}

inline const uint16_t* composition_block_row(uint8_t bi) noexcept {
  if (bi >= kCompBlockRows) {
    bi = 0;
  }
  return composition_block_flat + static_cast<size_t>(bi) * kCompBlockCols;
}

inline const uint8_t* nfc_qc_block_row(uint8_t bi) noexcept {
  if (bi >= kNfcQcBlockRows) {
    bi = 0;
  }
  return nfc_qc_block_flat + static_cast<size_t>(bi) * kNfcQcBlockCols;
}

inline const uint8_t* dir_block_row(uint8_t bi) noexcept {
  if (bi >= kDirBlockRows) {
    bi = 0;
  }
  return dir_block_flat + static_cast<size_t>(bi) * kDirBlockCols;
}

}  // namespace ada::idna
