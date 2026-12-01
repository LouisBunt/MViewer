#ifndef WDCFIELD_H
#define WDCFIELD_H

// Reading one field of a WDC1/WDC2/WDC3 record: in 32 bits, which is all a column of most
// types needs (readField32), and at its full width for the columns database.xml declares as
// int64 or uint64 (readField64). A 64-bit column used to be read in 32 bits as well, and the
// half that did not fit was then taken from whatever lay behind the 32-bit variable.
//
// Where a field lies and how long it is comes from the file. Both functions are therefore
// told how many bytes there are to read at the record and in the field's pallet block, and
// read nothing beyond: a field that does not fit is not read, and the caller gets false.
//
// Nothing here knows of the engine or of Qt, so that tests/wdctest can run it on a few
// hand-made bytes without game data.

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

  // How many bytes can be read from p on, p being a place in the block of `size` bytes at
  // `begin`. 0 if p is null or not in the block: a record the file placed outside its data,
  // or one a copy table names without there being a row to copy.
  inline std::size_t bytesFrom(const unsigned char * begin, std::size_t size, const unsigned char * p)
  {
    if (!begin || !p)
      return 0;
    const std::uintptr_t first = reinterpret_cast<std::uintptr_t>(begin);
    const std::uintptr_t at = reinterpret_cast<std::uintptr_t>(p);
    if (at < first || at - first >= size)
      return 0;
    return size - static_cast<std::size_t>(at - first);
  }

  // Whether element arrayIndex of a field kept in the record as whole bytes (STORAGE_NONE)
  // lies within the recordBytes bytes there are at the record.
  inline bool plainFieldFits(unsigned int offsetBits, unsigned int sizeBits,
                             unsigned int arrayIndex, unsigned int arraySize, std::size_t recordBytes)
  {
    if (arraySize == 0 || arrayIndex >= arraySize)
      return false;
    const std::size_t elementBytes = sizeBits / 8 / arraySize;
    return offsetBits / 8 + elementBytes * (static_cast<std::size_t>(arrayIndex) + 1) <= recordBytes;
  }

  // The same for the bytes readBitpacked() reads.
  inline bool bitpackedFieldFits(unsigned int offsetBits, unsigned int sizeBits, std::size_t recordBytes)
  {
    if (sizeBits == 0)
      return true;                 // nothing is read
    if (sizeBits > 64)
      sizeBits = 64;
    return offsetBits / 8 + (sizeBits + (offsetBits & 7) + 7) / 8 <= recordBytes;
  }

  // Entry number `entry` of a pallet block of palletBytes bytes, a 32-bit number. False if
  // there is no block or it has no such entry.
  inline bool readPalletEntry(const unsigned char * pallet, std::size_t palletBytes, std::uint64_t entry, std::uint32_t & result)
  {
    result = 0;
    if (!pallet || entry >= palletBytes / 4)
      return false;
    result = static_cast<std::uint32_t>(readLittleEndian(pallet + static_cast<std::size_t>(entry) * 4, 4));
    return true;
  }

  // Element arrayIndex of a field, for a column of any type but int64/uint64: its value in 32
  // bits, as the three readers have always taken it. The parameters are those of readField64
  // below.
  //
  //   NONE              the element's first four bytes, or as many as it has. An array element
  //                     whose bytes are all 0xFF is 0.
  //   BITPACKED,        the low 32 bits of the field; the sign of a signed one is not carried
  //   BITPACKED_SIGNED  into the bits above the field.
  //   COMMON_DATA       this record's entry, or the field's default.
  //   PALLET            the entry the record's index names.
  //   PALLET_ARRAY      arraySize entries for each index; the value is entry arrayIndex of them.
  //
  // False, and result 0, if the storage type is unknown or the field does not lie within
  // recordBytes or palletBytes.
  template <class StorageInfo>
  bool readField32(const StorageInfo & info, const unsigned char * record, std::size_t recordBytes,
                   const unsigned char * pallet, std::size_t palletBytes,
                   const std::uint32_t * common,
                   unsigned int arrayIndex, unsigned int arraySize, std::uint32_t & result)
  {
    result = 0;
    if (arraySize == 0)
      return false;

    switch (info.storage_type)
    {
      case STORAGE_NONE:
      {
        if (!plainFieldFits(info.field_offset_bits, info.field_size_bits, arrayIndex, arraySize, recordBytes))
          return false;

        const std::size_t elementBytes = info.field_size_bits / 8 / arraySize;
        const unsigned char * element = record + info.field_offset_bits / 8 + elementBytes * arrayIndex;
        result = readLow32(element, elementBytes);

        // handle special case => when value is supposed to be 0, values read are all 0xFF
        // Don't understand why, so I use this ugly stuff...
        if (arraySize != 1)
        {
          std::size_t nbFF = 0;
          for (std::size_t i = 0; i < elementBytes; i++)
          {
            if (element[i] == 0xFF)
              nbFF++;
          }

          if (nbFF == elementBytes)
            result = 0;
        }
        result = lowBits32(result, info.field_size_bits / arraySize);
        return true;
      }
      case STORAGE_BITPACKED:
      case STORAGE_BITPACKED_SIGNED:
        if (!bitpackedFieldFits(info.field_offset_bits, info.field_size_bits, recordBytes))
          return false;
        result = static_cast<std::uint32_t>(readBitpacked(record, info.field_offset_bits, info.field_size_bits));
        return true;
      case STORAGE_COMMON_DATA:
        result = common ? *common : info.val1;
        return true;
      case STORAGE_PALLET:
      case STORAGE_PALLET_ARRAY:
      {
        if (!bitpackedFieldFits(info.field_offset_bits, info.field_size_bits, recordBytes))
          return false;

        // The index in 32 bits, as it has always been taken here.
        const std::uint64_t index = static_cast<std::uint32_t>(readBitpacked(record, info.field_offset_bits, info.field_size_bits));
        if (info.storage_type == STORAGE_PALLET)
          return readPalletEntry(pallet, palletBytes, index, result);
        return readPalletEntry(pallet, palletBytes, index * arraySize + arrayIndex, result);
      }
      default:
        return false;
    }
  }

  // Element arrayIndex of a field, for a column declared with arraySize elements of 64 bits.
  //
  //   info         the field's field_storage_info (any of the three readers' structs)
  //   record       start of the record
  //   recordBytes  how many bytes can be read from there on (bytesFrom)
  //   pallet       start of this field's block in the pallet data, or null if it has none
  //   palletBytes  how many bytes of that block there are: its size by the file, but no more
  //                than the pallet data really has from there on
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
  // False, and result 0, if the storage type is unknown or the field does not lie within
  // recordBytes or palletBytes.
  template <class StorageInfo>
  bool readField64(const StorageInfo & info, const unsigned char * record, std::size_t recordBytes,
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
        if (!plainFieldFits(info.field_offset_bits, info.field_size_bits, arrayIndex, arraySize, recordBytes))
          return false;
        const std::size_t elementBytes = info.field_size_bits / 8 / arraySize;
        result = readLittleEndian(record + info.field_offset_bits / 8 + elementBytes * arrayIndex, elementBytes);
        return true;
      }
      case STORAGE_BITPACKED:
      case STORAGE_BITPACKED_SIGNED:
        if (!bitpackedFieldFits(info.field_offset_bits, info.field_size_bits, recordBytes))
          return false;
        result = readBitpacked(record, info.field_offset_bits, info.field_size_bits);
        if (info.storage_type == STORAGE_BITPACKED_SIGNED)
          result = signExtend(result, info.field_size_bits);
        return true;
      case STORAGE_COMMON_DATA:
        result = common ? *common : info.val1;
        return true;
      case STORAGE_PALLET:
      case STORAGE_PALLET_ARRAY:
      {
        if (!pallet || !bitpackedFieldFits(info.field_offset_bits, info.field_size_bits, recordBytes))
          return false;

        const std::uint64_t index = readBitpacked(record, info.field_offset_bits, info.field_size_bits);
        std::uint64_t perIndex = 1;              // 32-bit entries the pallet holds for one index
        if (info.storage_type == STORAGE_PALLET_ARRAY)
          perIndex = info.val3 ? info.val3 : arraySize;
        const std::uint64_t perElement = perIndex / arraySize >= 2 ? 2 : 1;

        // The index has up to 64 bits and comes from the file. It is compared with the last
        // entry a value can begin at before anything is multiplied by it, so that no product
        // can wrap around and pass for a small number.
        const std::uint64_t entries = palletBytes / 4;
        if (perElement > entries)
          return false;
        const std::uint64_t lastFirst = entries - perElement;
        if (index > lastFirst / perIndex)
          return false;
        const std::uint64_t first = index * perIndex + static_cast<std::uint64_t>(arrayIndex) * perElement;
        if (first > lastFirst)
          return false;

        result = readLittleEndian(pallet + static_cast<std::size_t>(first) * 4, static_cast<std::size_t>(perElement) * 4);
        return true;
      }
      default:
        return false;
    }
  }
}

#endif
