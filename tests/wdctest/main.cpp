// Tests for the two headers that read a 64-bit race mask out of the game's tables:
// engine/Source/games/wow/wdcfield.h (a field of a WDC1/WDC2/WDC3 record, in 32 and in 64
// bits, in every way the formats store one, and that nothing outside the record and the
// pallet is read when the file says otherwise) and RaceMask.h (what such a mask says about a
// race). Both are plain C++ without the engine, so a record is built here by hand: no game
// data, no Qt.
//
// The defect behind them: a 64-bit column was read into 32 bits, and its upper half was then
// taken from the stack. ChrCustomizationReq.RaceMasks, which decides the customisation
// choices a character may have, came out differently from one system to the next.
//
//   wdctest
//
// Exit code = number of failing checks, so a plain shell/CI check works.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "RaceMask.h"
#include "wdcfield.h"

namespace {

int failures = 0;

#define CHECK(cond)                                                              \
  do {                                                                           \
    if (!(cond)) {                                                               \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                \
      failures++;                                                                \
    }                                                                            \
  } while (0)

// The members wdc::readField64 looks at, laid out as the readers' field_storage_info is.
struct Info
{
  std::uint16_t field_offset_bits;
  std::uint16_t field_size_bits;
  std::uint32_t additional_data_size;
  std::uint32_t storage_type;
  std::uint32_t val1;
  std::uint32_t val2;
  std::uint32_t val3;
};

Info info(unsigned int offsetBits, unsigned int sizeBits, std::uint32_t storage,
          std::uint32_t extraBytes = 0, std::uint32_t val1 = 0, std::uint32_t val3 = 0)
{
  Info i;
  i.field_offset_bits = static_cast<std::uint16_t>(offsetBits);
  i.field_size_bits = static_cast<std::uint16_t>(sizeBits);
  i.additional_data_size = extraBytes;
  i.storage_type = storage;
  i.val1 = val1;
  i.val2 = 0;
  i.val3 = val3;
  return i;
}

// Writes the low `bits` bits of value into the record, one bit at a time: bit n of the record
// is bit (n & 7) of byte n / 8. That is the format's definition of a bit-packed field and
// shares no code with the reader.
void putBits(std::vector<unsigned char> & record, unsigned int offsetBits, unsigned int bits, std::uint64_t value)
{
  for (unsigned int b = 0; b < bits; b++)
  {
    const unsigned int at = offsetBits + b;
    if ((value >> b) & 1)
      record[at / 8] = static_cast<unsigned char>(record[at / 8] | (1u << (at & 7)));
    else
      record[at / 8] = static_cast<unsigned char>(record[at / 8] & ~(1u << (at & 7)));
  }
}

void putLE32(std::vector<unsigned char> & bytes, std::size_t at, std::uint32_t value)
{
  for (std::size_t b = 0; b < 4; b++)
    bytes[at + b] = static_cast<unsigned char>(value >> (8 * b));
}

const std::uint64_t ALL = 0xFFFFFFFFFFFFFFFFull;

void testLittleEndian()
{
  const unsigned char bytes[9] = { 0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF, 0x55 };
  CHECK(wdc::readLittleEndian(bytes, 1) == 0x01);
  CHECK(wdc::readLittleEndian(bytes, 4) == 0x67452301u);
  CHECK(wdc::readLittleEndian(bytes, 8) == 0xEFCDAB8967452301ull);
  CHECK(wdc::readLittleEndian(bytes, 9) == 0xEFCDAB8967452301ull); // never more than eight
  CHECK(wdc::readLittleEndian(bytes, 0) == 0);
}

// What a column of any type but int64/uint64 is read through: 32 bits, of which a short field
// fills only its own bytes. The readers used to take four bytes from a copy of the field that
// was exactly as long as the field, so a one-byte id (ChrClasses) came back with three bytes of
// whatever lay behind that copy.
void testLow32()
{
  // The field's bytes, and behind them bytes that must not get into the value.
  const unsigned char bytes[8] = { 0x01, 0x23, 0x45, 0x67, 0xEE, 0xEE, 0xEE, 0xEE };
  CHECK(wdc::readLow32(bytes, 0) == 0);
  CHECK(wdc::readLow32(bytes, 1) == 0x01u);
  CHECK(wdc::readLow32(bytes, 2) == 0x2301u);
  CHECK(wdc::readLow32(bytes, 3) == 0x452301u);
  CHECK(wdc::readLow32(bytes, 4) == 0x67452301u);
  CHECK(wdc::readLow32(bytes, 8) == 0x67452301u);   // the low half of a wider field

  CHECK(wdc::lowBits32(0xFFFFFFFFu, 0) == 0);
  CHECK(wdc::lowBits32(0xFFFFFFFFu, 1) == 1u);
  CHECK(wdc::lowBits32(0xFFFFFFFFu, 8) == 0xFFu);
  CHECK(wdc::lowBits32(0xFFFFFFFFu, 31) == 0x7FFFFFFFu);
  CHECK(wdc::lowBits32(0xFFFFFFFFu, 32) == 0xFFFFFFFFu);
  CHECK(wdc::lowBits32(0x89ABCDEFu, 64) == 0x89ABCDEFu);  // no shift by the width of the type
  CHECK(wdc::lowBits32(0x89ABCDEFu, 96) == 0x89ABCDEFu);

  // A bit-packed field as the readers take it, cut to 32 bits. Six bits from bit 3 lie in two
  // bytes; 30 bits from bit 5 reach into a fifth byte, which a four-byte read would lose.
  std::vector<unsigned char> record(8, 0xFF);
  putBits(record, 3, 6, 0x2A);
  CHECK(static_cast<std::uint32_t>(wdc::readBitpacked(record.data(), 3, 6)) == 0x2Au);
  putBits(record, 13, 30, 0x2ABCDEF1u);
  CHECK(static_cast<std::uint32_t>(wdc::readBitpacked(record.data(), 13, 30)) == 0x2ABCDEF1u);
  CHECK(static_cast<std::uint32_t>(wdc::readBitpacked(record.data(), 3, 6)) == 0x2Au);
}

void testBitpacked()
{
  // Bits set in front of and behind every field, so a field that reads too far shows.
  std::vector<unsigned char> record(24, 0xFF);

  putBits(record, 0, 5, 0x15);                        // inside the first byte
  CHECK(wdc::readBitpacked(record.data(), 0, 5) == 0x15);

  putBits(record, 5, 40, 0xA1B2C3D4E5ull);            // wider than 32 bits, begins inside a byte
  CHECK(wdc::readBitpacked(record.data(), 5, 40) == 0xA1B2C3D4E5ull);
  CHECK(wdc::readBitpacked(record.data(), 0, 5) == 0x15);

  putBits(record, 45, 64, 0x8000000180000001ull);     // 64 bits from bit 5 of a byte: nine bytes
  CHECK(wdc::readBitpacked(record.data(), 45, 64) == 0x8000000180000001ull);

  putBits(record, 112, 64, 0x0123456789ABCDEFull);    // 64 bits on a byte boundary
  CHECK(wdc::readBitpacked(record.data(), 112, 64) == 0x0123456789ABCDEFull);

  CHECK(wdc::readBitpacked(record.data(), 0, 0) == 0);

  // A signed field: its top bit is the sign.
  CHECK(wdc::signExtend(0x1F, 5) == ALL);                                  // -1 in 5 bits
  CHECK(wdc::signExtend(0x0F, 5) == 0x0F);
  CHECK(wdc::signExtend(0xE400, 16) == 0xFFFFFFFFFFFFE400ull);             // -7168 in 16 bits
  CHECK(wdc::signExtend(0x8000000000ull, 40) == 0xFFFFFF8000000000ull);
  CHECK(wdc::signExtend(0x8000000000000000ull, 64) == 0x8000000000000000ull);
}

// One record with a field of every storage type, read as 64-bit columns.
void testField64()
{
  std::vector<unsigned char> record(40, 0);
  std::uint64_t v = 0;

  // In the record, eight bytes. The upper half is what the old code never read.
  putBits(record, 0, 64, 0xAA2AAAAA4E0AB3B2ull);
  const Info plain = info(0, 64, wdc::STORAGE_NONE);
  CHECK(wdc::readField64(plain, record.data(), record.size(), nullptr, 0, nullptr, 0, 1, v));
  CHECK(v == 0xAA2AAAAA4E0AB3B2ull);
  CHECK(static_cast<std::uint32_t>(v >> 32) == 0xAA2AAAAAu);

  // Two 64-bit elements side by side.
  putBits(record, 64, 64, 0x0000000000180008ull);
  putBits(record, 128, 64, 0xFFFFFFFF80000000ull);
  const Info pair = info(64, 128, wdc::STORAGE_NONE);
  CHECK(wdc::readField64(pair, record.data(), record.size(), nullptr, 0, nullptr, 0, 2, v) && v == 0x0000000000180008ull);
  CHECK(wdc::readField64(pair, record.data(), record.size(), nullptr, 0, nullptr, 1, 2, v) && v == 0xFFFFFFFF80000000ull);
  CHECK(!wdc::readField64(pair, record.data(), record.size(), nullptr, 0, nullptr, 2, 2, v) && v == 0);

  // A 64-bit column on a field that is only 32 bits wide in this layout: no more is read
  // than is there.
  const Info narrow = info(64, 32, wdc::STORAGE_NONE);
  CHECK(wdc::readField64(narrow, record.data(), record.size(), nullptr, 0, nullptr, 0, 1, v) && v == 0x00180008u);

  // Bit-packed, unsigned and signed, 37 bits from bit 3 of a byte.
  putBits(record, 195, 37, 0x1ABCDEF123ull);
  CHECK(wdc::readField64(info(195, 37, wdc::STORAGE_BITPACKED), record.data(), record.size(), nullptr, 0, nullptr, 0, 1, v));
  CHECK(v == 0x1ABCDEF123ull);
  CHECK(wdc::readField64(info(195, 37, wdc::STORAGE_BITPACKED_SIGNED), record.data(), record.size(), nullptr, 0, nullptr, 0, 1, v));
  CHECK(v == 0xFFFFFFFABCDEF123ull);                   // bit 36 is set: negative

  // Common data: the field's default, or this record's own entry.
  const Info common = info(0, 0, wdc::STORAGE_COMMON_DATA, 0, 0xFFFFFFFFu);
  CHECK(wdc::readField64(common, record.data(), record.size(), nullptr, 0, nullptr, 0, 1, v) && v == 0xFFFFFFFFull);
  const std::uint32_t own = 0x00000400u;
  CHECK(wdc::readField64(common, record.data(), record.size(), nullptr, 0, &own, 0, 1, v) && v == 0x400);
}

// The case the defect was found on: ChrCustomizationReq.RaceMasks. The record holds a 5-bit
// index, the pallet two 32-bit numbers for each index, low half first. The pairs are four of
// the 23 that build 12.1.5 has.
void testRaceMaskPallet()
{
  const std::uint32_t pairs[4][2] = {
    { 0xFFFFFFFFu, 0xFFFFFFFFu },   // any race
    { 0x00000400u, 0x00000000u },   // Draenei
    { 0x80000000u, 0xFFFFFFFFu },   // Kul Tiran, and every bit of the upper half
    { 0x4E0AB3B2u, 0xAA2AAAAAu },   // the Horde
  };
  std::vector<unsigned char> pallet(4 * 2 * 4, 0);
  for (std::size_t i = 0; i < 4; i++)
  {
    putLE32(pallet, i * 8, pairs[i][0]);
    putLE32(pallet, i * 8 + 4, pairs[i][1]);
  }

  // The index sits at bit 84 of a 12-byte record, as in the real table.
  const Info masks = info(84, 5, wdc::STORAGE_PALLET_ARRAY, static_cast<std::uint32_t>(pallet.size()), 0, 2);
  std::vector<unsigned char> record(12, 0xFF);
  std::uint64_t v = 0;

  const std::uint64_t expected[4] = { ALL, 0x0000000000000400ull, 0xFFFFFFFF80000000ull, 0xAA2AAAAA4E0AB3B2ull };
  for (unsigned int index = 0; index < 4; index++)
  {
    putBits(record, 84, 5, index);
    CHECK(wdc::readField64(masks, record.data(), record.size(), pallet.data(), pallet.size(), nullptr, 0, 1, v));
    CHECK(v == expected[index]);
  }

  // What the old code made of index 2: entry 2 of the pallet taken as a list of single
  // numbers, which is the low half of pair 1. Kul Tiran became Draenei.
  CHECK(wdc::readLittleEndian(pallet.data() + 2 * 4, 4) == 0x400);

  // An index beyond the pallet is refused, not read from whatever follows.
  putBits(record, 84, 5, 4);
  CHECK(!wdc::readField64(masks, record.data(), record.size(), pallet.data(), pallet.size(), nullptr, 0, 1, v) && v == 0);
  CHECK(!wdc::readField64(masks, record.data(), record.size(), nullptr, 0, nullptr, 0, 1, v));

  // The same pallet read as a column of two 32-bit elements gives the halves one by one.
  putBits(record, 84, 5, 3);
  CHECK(wdc::readField64(masks, record.data(), record.size(), pallet.data(), pallet.size(), nullptr, 0, 2, v) && v == 0x4E0AB3B2u);
  CHECK(wdc::readField64(masks, record.data(), record.size(), pallet.data(), pallet.size(), nullptr, 1, 2, v) && v == 0xAA2AAAAAu);

  // A pallet of single numbers: the value is the 32-bit entry.
  putBits(record, 84, 5, 2);
  const Info single = info(84, 5, wdc::STORAGE_PALLET, static_cast<std::uint32_t>(pallet.size()));
  CHECK(wdc::readField64(single, record.data(), record.size(), pallet.data(), pallet.size(), nullptr, 0, 1, v) && v == 0x00000400u);

  CHECK(!wdc::readField64(info(0, 8, 99), record.data(), record.size(), nullptr, 0, nullptr, 0, 1, v)); // unknown storage
}

// A column of any other type, in 32 bits: what the three readers' readFieldValue() returns.
void testField32()
{
  std::vector<unsigned char> record(16, 0);
  std::uint32_t v = 0;

  // In the record: a field of one byte is that byte, whatever follows it.
  record[0] = 0x07; record[1] = 0xEE; record[2] = 0xEE; record[3] = 0xEE;
  CHECK(wdc::readField32(info(0, 8, wdc::STORAGE_NONE), record.data(), record.size(), nullptr, 0, nullptr, 0, 1, v) && v == 0x07u);
  // Four bytes, and of an eight-byte field the low half.
  putBits(record, 32, 64, 0x0123456789ABCDEFull);
  CHECK(wdc::readField32(info(32, 32, wdc::STORAGE_NONE), record.data(), record.size(), nullptr, 0, nullptr, 0, 1, v) && v == 0x89ABCDEFu);
  CHECK(wdc::readField32(info(32, 64, wdc::STORAGE_NONE), record.data(), record.size(), nullptr, 0, nullptr, 0, 1, v) && v == 0x89ABCDEFu);
  // An array of three 16-bit numbers; an element of nothing but 0xFF is 0.
  putBits(record, 96, 16, 0x1234); putBits(record, 112, 16, 0xFFFF);
  const Info three = info(80, 48, wdc::STORAGE_NONE);
  CHECK(wdc::readField32(three, record.data(), record.size(), nullptr, 0, nullptr, 1, 3, v) && v == 0x1234u);
  CHECK(wdc::readField32(three, record.data(), record.size(), nullptr, 0, nullptr, 2, 3, v) && v == 0);
  CHECK(!wdc::readField32(three, record.data(), record.size(), nullptr, 0, nullptr, 3, 3, v) && v == 0);
  CHECK(!wdc::readField32(three, record.data(), record.size(), nullptr, 0, nullptr, 0, 0, v));

  // Bit-packed: 30 bits from bit 5 of a byte reach into a fifth byte. The sign of a signed
  // field is not spread into the bits above it; the readers never did that in 32 bits.
  std::vector<unsigned char> packed(8, 0xFF);
  putBits(packed, 13, 30, 0x2ABCDEF1u);
  CHECK(wdc::readField32(info(13, 30, wdc::STORAGE_BITPACKED), packed.data(), packed.size(), nullptr, 0, nullptr, 0, 1, v) && v == 0x2ABCDEF1u);
  CHECK(wdc::readField32(info(13, 30, wdc::STORAGE_BITPACKED_SIGNED), packed.data(), packed.size(), nullptr, 0, nullptr, 0, 1, v) && v == 0x2ABCDEF1u);

  // Common data.
  const Info common = info(0, 0, wdc::STORAGE_COMMON_DATA, 0, 77);
  const std::uint32_t own = 5;
  CHECK(wdc::readField32(common, record.data(), record.size(), nullptr, 0, nullptr, 0, 1, v) && v == 77u);
  CHECK(wdc::readField32(common, record.data(), record.size(), nullptr, 0, &own, 0, 1, v) && v == 5u);

  // Pallet: entry 2 of four; pallet array: two entries for each index, the second of index 1.
  std::vector<unsigned char> pallet(16, 0);
  for (std::uint32_t i = 0; i < 4; i++)
    putLE32(pallet, i * 4, 100 + i);
  std::vector<unsigned char> indexed(2, 0);
  putBits(indexed, 3, 4, 2);
  CHECK(wdc::readField32(info(3, 4, wdc::STORAGE_PALLET, 16), indexed.data(), indexed.size(), pallet.data(), pallet.size(), nullptr, 0, 1, v) && v == 102u);
  putBits(indexed, 3, 4, 1);
  CHECK(wdc::readField32(info(3, 4, wdc::STORAGE_PALLET_ARRAY, 16, 0, 2), indexed.data(), indexed.size(), pallet.data(), pallet.size(), nullptr, 1, 2, v) && v == 103u);
  // An index the pallet has no entry for, and a field without a pallet.
  putBits(indexed, 3, 4, 4);
  CHECK(!wdc::readField32(info(3, 4, wdc::STORAGE_PALLET, 16), indexed.data(), indexed.size(), pallet.data(), pallet.size(), nullptr, 0, 1, v) && v == 0);
  CHECK(!wdc::readField32(info(3, 4, wdc::STORAGE_PALLET, 16), indexed.data(), indexed.size(), nullptr, 0, nullptr, 0, 1, v));

  CHECK(!wdc::readField32(info(0, 8, 99), record.data(), record.size(), nullptr, 0, nullptr, 0, 1, v)); // unknown storage
}

// Where a field lies and how long it is, is the file's word. A file that places one outside
// the record or the pallet gets no value; nothing out there is read. Every buffer below is a
// vector of exactly the bytes that may be read, so a sanitizer sees a read too far as well.
void testBounds()
{
  // bytesFrom: what is left of a block from a place in it.
  const unsigned char block[8] = { 0 };
  CHECK(wdc::bytesFrom(block, 8, block) == 8);
  CHECK(wdc::bytesFrom(block, 8, block + 7) == 1);
  CHECK(wdc::bytesFrom(block, 8, block + 8) == 0);   // one past the end
  CHECK(wdc::bytesFrom(block + 4, 4, block) == 0);   // in front of the block
  CHECK(wdc::bytesFrom(block, 8, nullptr) == 0);     // a record a copy table found no row for
  CHECK(wdc::bytesFrom(nullptr, 8, block) == 0);

  std::vector<unsigned char> record(8, 0xFF);
  std::uint64_t v64 = 1;
  std::uint32_t v32 = 1;

  // A whole field: eight bytes fit exactly, nine do not, and neither does one that begins
  // behind the record.
  CHECK(wdc::readField64(info(0, 64, wdc::STORAGE_NONE), record.data(), record.size(), nullptr, 0, nullptr, 0, 1, v64) && v64 == ALL);
  CHECK(!wdc::readField64(info(8, 64, wdc::STORAGE_NONE), record.data(), record.size(), nullptr, 0, nullptr, 0, 1, v64) && v64 == 0);
  CHECK(!wdc::readField64(info(0xFFF8, 64, wdc::STORAGE_NONE), record.data(), record.size(), nullptr, 0, nullptr, 0, 1, v64));
  CHECK(wdc::readField32(info(32, 32, wdc::STORAGE_NONE), record.data(), record.size(), nullptr, 0, nullptr, 0, 1, v32) && v32 == 0xFFFFFFFFu);
  CHECK(!wdc::readField32(info(40, 32, wdc::STORAGE_NONE), record.data(), record.size(), nullptr, 0, nullptr, 0, 1, v32) && v32 == 0);
  // The second element of an array whose first still fits.
  CHECK(wdc::readField32(info(32, 64, wdc::STORAGE_NONE), record.data(), record.size(), nullptr, 0, nullptr, 0, 2, v32));
  CHECK(!wdc::readField32(info(32, 64, wdc::STORAGE_NONE), record.data(), record.size(), nullptr, 0, nullptr, 1, 2, v32));

  // Bit-packed: 61 bits from bit 3 end with the record; 62 bits need a ninth byte.
  CHECK(wdc::readField64(info(3, 61, wdc::STORAGE_BITPACKED), record.data(), record.size(), nullptr, 0, nullptr, 0, 1, v64) && v64 == (ALL >> 3));
  CHECK(!wdc::readField64(info(3, 62, wdc::STORAGE_BITPACKED), record.data(), record.size(), nullptr, 0, nullptr, 0, 1, v64) && v64 == 0);
  CHECK(!wdc::readField64(info(60, 8, wdc::STORAGE_BITPACKED_SIGNED), record.data(), record.size(), nullptr, 0, nullptr, 0, 1, v64));
  CHECK(wdc::readField32(info(59, 5, wdc::STORAGE_BITPACKED), record.data(), record.size(), nullptr, 0, nullptr, 0, 1, v32) && v32 == 0x1Fu);
  CHECK(!wdc::readField32(info(60, 5, wdc::STORAGE_BITPACKED), record.data(), record.size(), nullptr, 0, nullptr, 0, 1, v32) && v32 == 0);

  // A record that is not there (0 bytes to read): nothing is read from it. Common data
  // needs no record.
  CHECK(!wdc::readField64(info(0, 8, wdc::STORAGE_NONE), nullptr, 0, nullptr, 0, nullptr, 0, 1, v64));
  CHECK(!wdc::readField64(info(0, 5, wdc::STORAGE_BITPACKED), nullptr, 0, nullptr, 0, nullptr, 0, 1, v64));
  CHECK(!wdc::readField32(info(0, 8, wdc::STORAGE_NONE), nullptr, 0, nullptr, 0, nullptr, 0, 1, v32));
  CHECK(!wdc::readField32(info(0, 5, wdc::STORAGE_BITPACKED), nullptr, 0, nullptr, 0, nullptr, 0, 1, v32));
  CHECK(wdc::readField32(info(0, 0, wdc::STORAGE_COMMON_DATA, 0, 9), nullptr, 0, nullptr, 0, nullptr, 0, 1, v32) && v32 == 9u);

  // The pallet. The file says its block has 1000 bytes; the caller found 16 and passes
  // that. Index 3 is the last entry, a pair needs two.
  std::vector<unsigned char> pallet(16, 0x11);
  std::vector<unsigned char> index(8, 0);
  const Info single = info(0, 62, wdc::STORAGE_PALLET, 1000);
  const Info pairs = info(0, 62, wdc::STORAGE_PALLET_ARRAY, 1000, 0, 2);
  putBits(index, 0, 62, 3);
  CHECK(wdc::readField64(single, index.data(), index.size(), pallet.data(), pallet.size(), nullptr, 0, 1, v64) && v64 == 0x11111111u);
  CHECK(!wdc::readField64(pairs, index.data(), index.size(), pallet.data(), pallet.size(), nullptr, 0, 1, v64) && v64 == 0);
  putBits(index, 0, 62, 1);
  CHECK(wdc::readField64(pairs, index.data(), index.size(), pallet.data(), pallet.size(), nullptr, 0, 1, v64) && v64 == 0x1111111111111111ull);
  putBits(index, 0, 62, 4);
  CHECK(!wdc::readField64(single, index.data(), index.size(), pallet.data(), pallet.size(), nullptr, 0, 1, v64));
  CHECK(!wdc::readField32(single, index.data(), index.size(), pallet.data(), pallet.size(), nullptr, 0, 1, v32));

  // An index of 2^62 - 1: four times that plus four is 0 in 64 bits, which used to pass for
  // "within the block" and read the four bytes in front of it. With pairs, 2^61 - 1 does the
  // same; 2^63 doubles to 0.
  putBits(index, 0, 62, 0x3FFFFFFFFFFFFFFFull);
  CHECK(!wdc::readField64(single, index.data(), index.size(), pallet.data(), pallet.size(), nullptr, 0, 1, v64) && v64 == 0);
  putBits(index, 0, 62, 0x1FFFFFFFFFFFFFFFull);
  CHECK(!wdc::readField64(pairs, index.data(), index.size(), pallet.data(), pallet.size(), nullptr, 0, 1, v64) && v64 == 0);
  const Info wide = info(0, 64, wdc::STORAGE_PALLET_ARRAY, 1000, 0, 2);
  putBits(index, 0, 64, 0x8000000000000000ull);
  CHECK(!wdc::readField64(wide, index.data(), index.size(), pallet.data(), pallet.size(), nullptr, 0, 1, v64) && v64 == 0);
  // In 32 bits the index is its low 32 bits, as it always was: 0 here, the first entry.
  CHECK(wdc::readField32(wide, index.data(), index.size(), pallet.data(), pallet.size(), nullptr, 0, 1, v32) && v32 == 0x11111111u);
  // 2^30 entries of four bytes would be 0 bytes in 32 bits.
  putBits(index, 0, 64, 0x40000000ull);
  CHECK(!wdc::readField32(wide, index.data(), index.size(), pallet.data(), pallet.size(), nullptr, 0, 1, v32) && v32 == 0);

  // A pallet too small for one entry, and the index bits themselves outside the record.
  CHECK(!wdc::readField64(single, index.data(), index.size(), pallet.data(), 3, nullptr, 0, 1, v64));
  CHECK(!wdc::readField64(info(8, 62, wdc::STORAGE_PALLET, 16), index.data(), index.size(), pallet.data(), pallet.size(), nullptr, 0, 1, v64));
}

void testRaceMask()
{
  const std::uint64_t horde = 0xAA2AAAAA4E0AB3B2ull;
  const std::uint64_t alliance = 0x55155555B1354C4Dull;

  // Any race: the full mask and the empty one, also for a race without a bit.
  CHECK(wow::raceMaskAllows(ALL, 0));
  CHECK(wow::raceMaskAllows(ALL, wow::RACE_BIT_NONE));
  CHECK(wow::raceMaskAllows(0, 9));
  CHECK(wow::raceMaskAllows(0, wow::RACE_BIT_NONE));

  // The bit is ChrRaces.PlayableRaceBit, not the race id. Orc: id 2, bit 1.
  CHECK(wow::raceMaskAllows(horde, 1) && !wow::raceMaskAllows(alliance, 1));
  // Dracthyr of the Horde: id 70, bit 15. Of the Alliance: id 52, bit 16. Neither id is a
  // bit of its own mask -- 69 does not exist, 51 belongs to the other side.
  CHECK(wow::raceMaskAllows(horde, 15) && !wow::raceMaskAllows(alliance, 15));
  CHECK(wow::raceMaskAllows(alliance, 16) && !wow::raceMaskAllows(horde, 16));
  CHECK(!wow::raceMaskAllows(alliance, 51));

  // Night elf and Haranir (bits 3, 19, 20), a mask of the druid's shapes.
  const std::uint64_t nightElfHaranir = 0x00180008ull;
  CHECK(wow::raceMaskAllows(nightElfHaranir, 3));
  CHECK(wow::raceMaskAllows(nightElfHaranir, 19) && wow::raceMaskAllows(nightElfHaranir, 20));
  CHECK(!wow::raceMaskAllows(nightElfHaranir, 5));

  // The upper half counts. Kul Tiran (bit 31) plus all of it:
  const std::uint64_t kulTiranAndUpper = 0xFFFFFFFF80000000ull;
  CHECK(wow::raceMaskAllows(kulTiranAndUpper, 31));
  CHECK(wow::raceMaskAllows(kulTiranAndUpper, 32) && wow::raceMaskAllows(kulTiranAndUpper, 63));
  CHECK(!wow::raceMaskAllows(kulTiranAndUpper, 0));
  CHECK(!wow::raceMaskAllows(kulTiranAndUpper, 16));

  // A mask that lists races cannot mean a race that has no bit, nor a bit there is no room for.
  CHECK(!wow::raceMaskAllows(nightElfHaranir, wow::RACE_BIT_NONE));
  CHECK(!wow::raceMaskAllows(kulTiranAndUpper, 64));
}

} // namespace

int main()
{
  testLittleEndian();
  testLow32();
  testBitpacked();
  testField64();
  testRaceMaskPallet();
  testField32();
  testBounds();
  testRaceMask();

  if (failures == 0)
    std::printf("wdctest: all checks passed\n");
  else
    std::printf("wdctest: %d check(s) FAILED\n", failures);
  return failures;
}
