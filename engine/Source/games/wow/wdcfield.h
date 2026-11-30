#ifndef WDCFIELD_H
#define WDCFIELD_H

// Reading one field of a WDC1/WDC2/WDC3 record at its full width, for the columns
// database.xml declares as int64 or uint64.
//
// The readers' own readFieldValue() hands a value back in 32 bits, which is all a field of
// any other type needs. A 64-bit column used to go through it as well, and the half that did
// not fit was then taken from whatever lay behind the 32-bit variable. The functions here
// read all of it instead. They know nothing of the engine or of Qt, so that
// tests/wdctest can run them on a few hand-made bytes without game data.

#include <cstddef>
#include <cstdint>

namespace wdc
{
  // field_storage_info.storage_type, the same numbers in all three formats.
  enum Storage : std::uint32_t
  {
    STORAGE_NONE = 0,              // in the record, a whole number of bytes
    STORAGE_BITPACKED = 1,         // in the record, any number of bits
    STORAGE_COMMON_DATA = 2,       // a default, and a list of the records that differ
    STORAGE_PALLET = 3,            // an index in the record, the value in the pallet
    STORAGE_PALLET_ARRAY = 4,      // the same, several pallet entries for each index
    STORAGE_BITPACKED_SIGNED = 5   // as BITPACKED, the top bit being the sign
  };

  // The unsigned little-endian number in the `bytes` bytes at p. No more than 8 are used.
  inline std::uint64_t readLittleEndian(const unsigned char * p, std::size_t bytes)
  {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < bytes && i < 8; i++)
      value |= static_cast<std::uint64_t>(p[i]) << (8 * i);
    return value;
  }

  // What the readers take out of a field for a column of any other type: its first four bytes
  // as a number. A field of one, two or three bytes is just those bytes -- nothing behind the
  // field is looked at, so a neighbouring field or the end of the buffer cannot get into the
  // value.
  inline std::uint32_t readLow32(const unsigned char * p, std::size_t bytes)
  {
    return static_cast<std::uint32_t>(readLittleEndian(p, bytes < 4 ? bytes : 4));
  }

  // The low `bits` bits of a 32-bit value; from 32 bits on that is all of it.
  inline std::uint32_t lowBits32(std::uint32_t value, unsigned int bits)
  {
    if (bits >= 32)
      return value;
    return value & ((static_cast<std::uint32_t>(1) << bits) - 1);
  }

  // A bit-packed field: sizeBits bits, 64 at most, that begin offsetBits bits into the
  // record. It may begin inside a byte, so 64 bits can reach into a ninth one.
  inline std::uint64_t readBitpacked(const unsigned char * record, unsigned int offsetBits, unsigned int sizeBits)
  {
    if (sizeBits == 0)
      return 0;
    if (sizeBits > 64)
      sizeBits = 64;

    const unsigned char * p = record + offsetBits / 8;
    const unsigned int shift = offsetBits & 7;
    const std::size_t bytes = (sizeBits + shift + 7) / 8;

    std::uint64_t value = readLittleEndian(p, bytes) >> shift;
    if (bytes > 8)                 // only with shift > 0, so the shift below is 57..63
      value |= static_cast<std::uint64_t>(p[8]) << (64 - shift);
    if (sizeBits < 64)
      value &= (static_cast<std::uint64_t>(1) << sizeBits) - 1;
    return value;
  }

  // A value of sizeBits bits whose top bit is its sign, widened to 64 bits.
  inline std::uint64_t signExtend(std::uint64_t value, unsigned int sizeBits)
  {
    if (sizeBits == 0 || sizeBits >= 64)
      return value;
    const std::uint64_t sign = static_cast<std::uint64_t>(1) << (sizeBits - 1);
    return (value ^ sign) - sign;
  }

  // Element arrayIndex of a field, for a column declared with arraySize elements of 64 bits.
  //
  //   info         the field's field_storage_info (any of the three readers' structs)
  //   record       start of the record
  //   pallet       start of this field's block in the pallet data, or null if it has none
  //   palletBytes  size of that block
  //   common       this record's entry in the field's common data, or null if it has none
  //
  // How each storage type holds such a value:
  //   NONE              eight bytes in the record. A field the layout describes as two 32-bit
  //                     numbers is the same eight bytes, low half first, so a column may
  //                     span both (ItemSparse.AllowableRaces, once AllowableRace).
  //   BITPACKED         up to 64 bits; BITPACKED_SIGNED carries a sign.
  //   COMMON_DATA,      32-bit entries, there is no room for more. The value is the entry,
  //   PALLET            not sign-extended.
  //   PALLET_ARRAY      val3 entries of 32 bits for each index. A column element that two of
  //                     them fall to is those two, low half first -- this is how the game
  //                     stores ChrCustomizationReq.RaceMasks. With one entry per element the
  //                     value is that entry.
  //
  // False if the storage type is unknown or the pallet does not reach that far; result is
  // then 0.
  template <class StorageInfo>
  bool readField64(const StorageInfo & info, const unsigned char * record,
                   const unsigned char * pallet, std::size_t palletBytes,
                   const std::uint32_t * common,
                   unsigned int arrayIndex, unsigned int arraySize, std::uint64_t & result)
  {
    result = 0;
    if (arraySize == 0 || arrayIndex >= arraySize)
      return false;

    switch (info.storage_type)
    {
      case STORAGE_NONE:
      {
        const std::size_t elementBytes = info.field_size_bits / 8 / arraySize;
        result = readLittleEndian(record + info.field_offset_bits / 8 + elementBytes * arrayIndex, elementBytes);
        return true;
      }
      case STORAGE_BITPACKED:
        result = readBitpacked(record, info.field_offset_bits, info.field_size_bits);
        return true;
      case STORAGE_BITPACKED_SIGNED:
        result = signExtend(readBitpacked(record, info.field_offset_bits, info.field_size_bits), info.field_size_bits);
        return true;
      case STORAGE_COMMON_DATA:
        result = common ? *common : info.val1;
        return true;
      case STORAGE_PALLET:
      case STORAGE_PALLET_ARRAY:
      {
        if (!pallet)
          return false;

        const std::size_t index = static_cast<std::size_t>(readBitpacked(record, info.field_offset_bits, info.field_size_bits));
        std::size_t perIndex = 1;                // 32-bit entries the pallet holds for one index
        if (info.storage_type == STORAGE_PALLET_ARRAY)
          perIndex = info.val3 ? info.val3 : arraySize;
        const std::size_t perElement = perIndex / arraySize >= 2 ? 2 : 1;
        const std::size_t first = index * perIndex + arrayIndex * perElement;

        if ((first + perElement) * 4 > palletBytes)
          return false;
        result = readLittleEndian(pallet + first * 4, perElement * 4);
        return true;
      }
      default:
        return false;
    }
  }
}

#endif
