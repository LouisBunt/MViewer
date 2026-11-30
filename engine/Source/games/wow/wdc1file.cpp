#include "wdc1file.h"
#include "wdcfield.h"

#include "logger/Logger.h"

#include "Game.h" // GAMEDIRECTORY Singleton

#include <sstream>

#include <bitset>
#include <cstdint>
#include <cstring> // memcpy

#include "WoWDatabase.h"

#define WDC1_READ_DEBUG 0
#define WDC1_READ_DEBUG_FIRST_RECORDS 0

WDC1File::WDC1File(const QString & file):
WDB5File(file)
{
}

void WDC1File::readWDBC1Header()
{
  read(&m_header, sizeof(WDC1File::header)); // File Header

#if WDC1_READ_DEBUG > 2
  LOG_INFO << "magic" << m_header.magic[0] << m_header.magic[1] << m_header.magic[2] << m_header.magic[3];
  LOG_INFO << "record count" << m_header.record_count;
  LOG_INFO << "field count" << m_header.field_count;
  LOG_INFO << "record size" << m_header.record_size;
  LOG_INFO << "string table size" << m_header.string_table_size;
  LOG_INFO << "layout hash" << m_header.layout_hash;
  LOG_INFO << "min id" << m_header.min_id;
  LOG_INFO << "max id" << m_header.max_id;
  LOG_INFO << "locale" << m_header.locale;
  LOG_INFO << "copy table size" << m_header.copy_table_size;
  LOG_INFO << "flags" << m_header.flags;
  LOG_INFO << "id index" << m_header.id_index;
  LOG_INFO << "total_field_count" << m_header.total_field_count;
  LOG_INFO << "bitpacked_data_offset" << m_header.bitpacked_data_offset;
  LOG_INFO << "lookup_column_count" << m_header.lookup_column_count;
  LOG_INFO << "offset_map_offset" << m_header.offset_map_offset;
  LOG_INFO << "id_list_size" << m_header.id_list_size;
  LOG_INFO << "field_storage_info_size" << m_header.field_storage_info_size;
  LOG_INFO << "common_data_size" << m_header.common_data_size;
  LOG_INFO << "pallet_data_size" << m_header.pallet_data_size;
  LOG_INFO << "relationship_data_size" << m_header.relationship_data_size;
#endif
}

bool WDC1File::open()
{
  if (!CASCFile::open())
  {
    LOG_ERROR << "An error occured while trying to read the DBCFile" << fullname();
    return false;
  }

  readWDBC1Header();

  recordSize = m_header.record_size;
  recordCount = m_header.record_count;
  fieldCount = m_header.field_count;

  std::vector<field_structure> fieldStructure(fieldCount);
  read(fieldStructure.data(), fieldCount * sizeof(field_structure));
#if WDC1_READ_DEBUG > 2
  LOG_INFO << "--------------------------";
#endif
  for (uint i = 0; i < fieldCount; i++)
  {
#if WDC1_READ_DEBUG > 2
    LOG_INFO << "pos" << fieldStructure[i].position << "size :" << fieldStructure[i].size << "->" << (32 - fieldStructure[i].size) / 8 << "bytes";
#endif
    m_fieldSizes[fieldStructure[i].position] = fieldStructure[i].size;
  }
#if WDC1_READ_DEBUG > 2
  LOG_INFO << "--------------------------";
#endif

  stringSize = m_header.string_table_size;

  data = getPointer();
 
  // compute various offset needed to read data in the file 
  uint32 stringTableOffset = sizeof(header) + sizeof(field_structure) * fieldCount + recordSize * recordCount;

  // embedded strings in fields instead of stringTable
  if ((m_header.flags & 0x01) != 0)
  {
    stringSize = 0;
    stringTableOffset = m_header.offset_map_offset + 6 * (m_header.max_id - m_header.min_id + 1);
  }
  
  seek(stringTableOffset);
  stringTable = getPointer();

  uint32 IdBlockOffset = stringTableOffset + stringSize;

  uint32 copyBlockOffset = IdBlockOffset;

  if ((m_header.flags & 0x04) != 0)
    copyBlockOffset += (recordCount * 4);

  uint32 fieldStorageInfoOffset = copyBlockOffset + m_header.copy_table_size;
  uint32 palletBlockOffset = fieldStorageInfoOffset + m_header.field_storage_info_size;
  uint32 commonBlockOffset = palletBlockOffset + m_header.pallet_data_size;
  uint32 relationshipDataOffset = commonBlockOffset + m_header.common_data_size;
 
#if WDC1_READ_DEBUG > 2
  LOG_INFO << "m_header.flags & 0x01" << (m_header.flags & 0x01);
  LOG_INFO << "m_header.flags & 0x04" << (m_header.flags & 0x04);
  LOG_INFO << "stringTableOffset" << stringTableOffset;
  LOG_INFO << "IdBlockOffset" << IdBlockOffset;
  LOG_INFO << "copyBlockOffset" << copyBlockOffset;
  LOG_INFO << "fieldStorageInfoOffset" << fieldStorageInfoOffset;
  LOG_INFO << "palletBlockOffset" << palletBlockOffset;
  LOG_INFO << "commonBlockOffset" << commonBlockOffset;
  LOG_INFO << "relationshipDataOffset" << relationshipDataOffset;
#endif

  // read storage info
  if (m_header.field_storage_info_size > 0)
  {
    seek(fieldStorageInfoOffset);

    for (uint i = 0; i < (m_header.field_storage_info_size / sizeof(field_storage_info)); i++)
    {
      field_storage_info info;
      read(&info, sizeof(info));
      m_fieldStorageInfo.push_back(info);
    }
#if WDC1_READ_DEBUG > 0
    LOG_INFO << fullname() << "----- BEGIN -------";
    uint fieldId = 0;
    for (auto it : m_fieldStorageInfo)
    {
      LOG_INFO << "--" << fieldId++ << "--";
      LOG_INFO << "storage type :" << it.storage_type;
      LOG_INFO << "field offset bits :" << it.field_offset_bits;
      LOG_INFO << "field size bits :" << it.field_size_bits;
      LOG_INFO << "additional data size :" << it.additional_data_size;
      LOG_INFO << "val1 :" << it.val1;
      LOG_INFO << "val2 :" << it.val2;
      LOG_INFO << "val3 :" << it.val3;
    }
    LOG_INFO << fullname() << "----- END -------";
#endif
  }

  // sparse Table
  if ((m_header.flags & 0x01) != 0)
  {
    m_isSparseTable = true;
    seek(m_header.offset_map_offset);

    recordCount = 0;

    for (uint i = 0; i < (m_header.max_id - m_header.min_id + 1); i++)
    {
      uint32 offset;
      uint16 length;

      read(&offset, sizeof(offset));
      read(&length, sizeof(length));

      if ((offset == 0) || (length == 0))
        continue;

      m_IDs.push_back(m_header.min_id + i);
      m_recordOffsets.push_back(buffer + offset);
      recordCount++;
    }
  }
  else
  {
    m_IDs.reserve(recordCount);
    m_recordOffsets.reserve(recordCount);

    // read IDs
    if ((m_header.flags & 0x04) != 0)
    {
      seek(IdBlockOffset);
#if WDC1_READ_DEBUG > 2
      LOG_INFO << "(header.flags & 0x04) != 0 -- BEGIN";
#endif
      uint32 * vals = new uint32[recordCount];
      read(vals, recordCount * sizeof(uint32));
      m_IDs.assign(vals, vals + recordCount);
      delete[] vals;
#if WDC1_READ_DEBUG > 2
      LOG_INFO << "(header.flags & 0x04) != 0 -- END";
#endif
    }
    else
    {
      field_storage_info info = m_fieldStorageInfo[m_header.id_index];

#if WDC1_READ_DEBUG > 2     
      LOG_INFO << "info.storage_type" << info.storage_type;
      LOG_INFO << "info.field_size_bits" << info.field_size_bits;
      LOG_INFO << "info.field_offset_bits" << info.field_offset_bits;

      if (info.storage_type)
      {
        LOG_INFO << "size" << (info.field_size_bits + (info.field_offset_bits & 7) + 7) / 8;
        LOG_INFO << "offset" << info.field_offset_bits / 8;
      }
#endif
      // read ids from data
      for (uint i = 0; i < recordCount; i++)
      {
        unsigned char * recordOffset = data + (i*recordSize);

        // The header may count more records than the file holds, or place the id outside
        // it: such a file is not read any further.
        const size_t left = wdc::bytesFrom(getBuffer(), static_cast<size_t>(size), recordOffset);
        const bool idFits = (info.storage_type == FIELD_COMPRESSION::NONE)
                              ? wdc::plainFieldFits(0, info.field_size_bits, 0, 1, left)
                              : wdc::bitpackedFieldFits(info.field_offset_bits, info.field_size_bits, left);
        if (!idFits)
        {
          LOG_ERROR << "The id of record" << i << "lies outside the file" << fullname();
          return false;
        }

        switch (info.storage_type)
        {
          case FIELD_COMPRESSION::NONE:
          {
            // As many bytes as the id has. It used to be copied into a block of exactly that
            // size and read from there as four bytes, so an id shorter than four carried
            // whatever followed that block on the heap.
            m_IDs.push_back(wdc::readLow32(recordOffset, info.field_size_bits / 8));
            break;
          }
          case FIELD_COMPRESSION::BITPACKED:
          {
            m_IDs.push_back(readBitpackedValue(info, recordOffset));
            break;
          }
          case FIELD_COMPRESSION::COMMON_DATA:
            LOG_ERROR << "Reading ID from Common Data is not implemented";
            return false;
          case FIELD_COMPRESSION::BITPACKED_INDEXED:
            LOG_ERROR << "Reading ID from Bitpacked Indexed is not implemented";
            return false;
          case FIELD_COMPRESSION::BITPACKED_INDEXED_ARRAY:
            LOG_ERROR << "Reading ID from Bitpacked Indexed Array is not implemented";
            return false;
          default:
            LOG_ERROR << "Reading ID from type" << info.storage_type << "is not implemented";
            return false;
        }
      }
    }

    // store offsets
    for (uint i = 0; i < recordCount; i++)
      m_recordOffsets.push_back(data + (i*recordSize));
  }

  // copy table
  if (m_header.copy_table_size > 0)
  {
    seek(copyBlockOffset);
    uint nbEntries = m_header.copy_table_size / sizeof(copy_table_entry);

    m_IDs.reserve(recordCount + nbEntries);
    m_recordOffsets.reserve(recordCount + nbEntries);

    copy_table_entry * copyTable = new copy_table_entry[nbEntries];
    read(copyTable, m_header.copy_table_size);

    // create a id->offset map
    std::map<uint32, unsigned char*> IDToOffsetMap;

    for (uint i = 0; i < recordCount; i++)
    {
      IDToOffsetMap[m_IDs[i]] = m_recordOffsets[i];
    }

    for (uint i = 0; i < nbEntries; i++)
    {
      copy_table_entry entry = copyTable[i];
      m_IDs.push_back(entry.newRowId);
      m_recordOffsets.push_back(IDToOffsetMap[entry.copiedRowId]);
    }

    delete[] copyTable;

    recordCount += nbEntries;
  }

  if (m_header.common_data_size > 0)
  {
    uint fieldId = 0;
    for (auto it : m_fieldStorageInfo)
    {
      if ((it.storage_type == FIELD_COMPRESSION::COMMON_DATA) && (it.additional_data_size != 0))
      {
        seek(commonBlockOffset);

        std::map<uint32, uint32> commonVals;
#if WDC1_READ_DEBUG > 0
        LOG_INFO << "Field" << fieldId;
#endif
        for (uint i = 0; i < it.additional_data_size / 8; i++)
        {
          uint32 id;
          uint32 val;
          read(&id, 4);
          read(&val, 4);
#if WDC1_READ_DEBUG > 0
          LOG_INFO << id << "=>" << val;
#endif
          commonVals[id] = val;
        }
        m_commonData[fieldId] = commonVals;
        commonBlockOffset += it.additional_data_size; 

      }
      fieldId++;
    }
  }

  if (m_header.pallet_data_size > 0)
  {
#if WDC1_READ_DEBUG > 0
    LOG_INFO << "PALLET DATA";
    for (uint offset = 0; offset < m_header.pallet_data_size; offset+=4)
    {
      seek(palletBlockOffset + offset);
      uint32 val = 0;
      read(&val, 4);
      LOG_INFO << palletBlockOffset + offset << val;
    }
    LOG_INFO << "PALLET DATA";
#endif
    uint fieldId = 0;
    for (auto it : m_fieldStorageInfo)
    {
      if ((it.storage_type == FIELD_COMPRESSION::BITPACKED_INDEXED || 
           it.storage_type == FIELD_COMPRESSION::BITPACKED_INDEXED_ARRAY) && 
           (it.additional_data_size != 0))
      {
        m_palletBlockOffsets[fieldId] = palletBlockOffset;
#if WDC1_READ_DEBUG > 0
        LOG_INFO << fieldId << "=>" << palletBlockOffset;
#endif
        palletBlockOffset += it.additional_data_size;
      }
      fieldId++;
    }
  }

  if (m_header.relationship_data_size > 0)
  {
    struct relationship_entry
    {
      uint32 foreign_id;
      uint32 record_index;
    };

    seek(relationshipDataOffset);
    uint32 nbEntries;
    read(&nbEntries, 4);

    seekRelative(8);
    for (uint i = 0; i < nbEntries; i++)
    {
      uint32 foreignKey;
      uint32 recordIndex;
      read(&foreignKey, 4);
      read(&recordIndex, 4);
      std::stringstream ss;
      ss << foreignKey;
      m_relationShipData[recordIndex] = ss.str();
    }

#if WDC1_READ_DEBUG > 0
    LOG_INFO << "---- RELATIONSHIP DATA ----";
    for (auto it : m_relationShipData)
      LOG_INFO << it.first << "->" << it.second.c_str();
    LOG_INFO << "---- RELATIONSHIP DATA ----";
#endif
  }


#if WDC1_READ_DEBUG > 0
  if (stringSize)
  {
    LOG_INFO << "---- STRING TABLE ----";
    for (uint i = 0; i < stringSize; i += 5)
    {
      std::string value(reinterpret_cast<char *>(stringTable + i));
      LOG_INFO << i << value.c_str();
    }
    LOG_INFO << "---- STRING TABLE ----";
  }
#endif


#if WDC1_READ_DEBUG_FIRST_RECORDS > 0
  for (uint id = 0; id < 10; id++)
  {
    uint plop = 0;
    LOG_INFO << "VALUES FOR ID" << m_IDs[id] << "---- BEGIN ----";
    for (auto it : m_fieldStorageInfo)
    {
      unsigned int val = 0;
      if (it.field_size_bits == 96)
      {
        for (uint i = 0; i < 3; i++)
        {
          if (readFieldValue(id, plop, i, 3, val))
          {
            std::string value = "ERROR";
            if (val < stringSize)
              value = reinterpret_cast<char *>(stringTable + val);
            LOG_INFO << plop << "-" << i << "(" << it.storage_type << ")" << val << value.c_str();
          }
        }
        plop++;
        continue;
      }
      if ((it.storage_type == FIELD_COMPRESSION::BITPACKED_INDEXED_ARRAY) &&
          (it.val3 != 1))
      {
        for (uint i = 0; i < it.val3; i++)
        {
          if (readFieldValue(id, plop, i, 3, val))
          {
            std::string value = "ERROR";
            if (val < stringSize)
              value = reinterpret_cast<char *>(stringTable + val);
            LOG_INFO << plop << "-" << i << "(" << it.storage_type << ")" << val << value.c_str();
          }
        }
        plop++;
        continue;
      }
      if (readFieldValue(id, plop, 0, 1, val))
      {
        std::string value = "ERROR";
        if (val < stringSize)
          value = reinterpret_cast<char *>(stringTable + val);
        LOG_INFO << plop << "(" << it.storage_type << ")" << val << value.c_str();
      }

      plop++;
    }
    LOG_INFO << "VALUES FOR ID" << m_IDs[id] << "---- END ----";
  }
#endif
  return true;
}


bool WDC1File::close()
{
  return WDB5File::close();
}

std::vector<std::string> WDC1File::get(unsigned int recordIndex, const core::TableStructure * structure) const
{
  std::vector<std::string> result;
  unsigned char * recordOffset = m_recordOffsets[recordIndex];

  for (auto it : structure->fields)
  {
    wow::FieldStructure * field = dynamic_cast<wow::FieldStructure *>(it);

    if (field->isKey)
    {
      std::stringstream ss;
      ss << m_IDs[recordIndex];
      result.push_back(ss.str());
      continue;
    }

    if (field->isRelationshipData)
    {
      std::stringstream ss;
      auto It = m_relationShipData.find(recordIndex);
      if (It != m_relationShipData.end())
        result.push_back(It->second);
      else
        result.push_back("");
      continue;
    }

    for (uint i = 0; i < field->arraySize; i++)
    {
      // A 64-bit column is read at its full width, into val64. Every other column goes through
      // val in 32 bits, as it always has.
      const bool wide = (field->type == "int64" || field->type == "uint64");
      unsigned int val = 0;
      std::uint64_t val64 = 0;
      if (!(wide ? readFieldValue64(recordIndex, field->pos, i, field->arraySize, val64)
                 : readFieldValue(recordIndex, field->pos, i, field->arraySize, val)))
      {
        // A field the file does not hold (wdcfield.h). The row still gets one value for
        // each column, as in the WDC3 reader.
        result.push_back(field->type == "text" ? "" : "0");
        continue;
      }

      if (field->type == "text")
      {
        char * stringPtr;
        if (m_isSparseTable)
          stringPtr = reinterpret_cast<char *>(recordOffset + m_fieldStorageInfo[field->pos].field_offset_bits / 8);
        else
          stringPtr = reinterpret_cast<char *>(stringTable + val);

        // A text ends with the file at the latest, and one the file places outside itself
        // is empty.
        std::string value;
        const size_t left = wdc::bytesFrom(getBuffer(), static_cast<size_t>(size), reinterpret_cast<unsigned char *>(stringPtr));
        if (left != 0)
          value.assign(stringPtr, strnlen(stringPtr, left));
        std::replace(value.begin(), value.end(), '"', '\'');
        result.push_back(value);
      }
      else if (field->type == "float")
      {
          std::stringstream ss;
          float floatValue;
          std::memcpy(&floatValue, &val, sizeof(float));
          ss << floatValue;
          result.push_back(ss.str());
      }
      else if (field->type == "int8")
      {
          std::stringstream ss;
          std::int8_t intValue;
          std::memcpy(&intValue, &val, sizeof(std::int8_t));
          ss << static_cast<int>(intValue);
          result.push_back(ss.str());
      }
      else if (field->type == "uint8")
      {
          std::stringstream ss;
          std::uint8_t uintValue;
          std::memcpy(&uintValue, &val, sizeof(std::uint8_t));
          ss << static_cast<unsigned int>(uintValue);
          result.push_back(ss.str());
      }
      else if (field->type == "int16")
      {
          std::stringstream ss;
          std::int16_t intValue;
          std::memcpy(&intValue, &val, sizeof(std::int16_t));
          ss << static_cast<int>(intValue);
          result.push_back(ss.str());
      }
      else if (field->type == "uint16")
      {
          std::stringstream ss;
          std::uint16_t uintValue;
          std::memcpy(&uintValue, &val, sizeof(std::uint16_t));
          ss << static_cast<unsigned int>(uintValue);
          result.push_back(ss.str());
      }
      else if (field->type == "int32")
      {
          std::stringstream ss;
          std::int32_t intValue;
          std::memcpy(&intValue, &val, sizeof(std::int32_t));
          ss << intValue;
          result.push_back(ss.str());
      }
      else if (field->type == "uint32")
      {
          std::stringstream ss;
          std::uint32_t uintValue;
          std::memcpy(&uintValue, &val, sizeof(std::uint32_t));
          ss << uintValue;
          result.push_back(ss.str());
      }
      else if (field->type == "int64")
      {
          std::stringstream ss;
          std::int64_t intValue;
          std::memcpy(&intValue, &val64, sizeof(std::int64_t));
          ss << intValue;
          result.push_back(ss.str());
      }
      else if (field->type == "uint64")
      {
          std::stringstream ss;
          ss << val64;
          result.push_back(ss.str());
      }
      else if (field->type == "int")
      {
          std::stringstream ss;
          std::int32_t intValue;
          std::memcpy(&intValue, &val, sizeof(std::int32_t));
          ss << intValue;
          result.push_back(ss.str());
      }
      else if (field->type == "byte")
      {
          std::stringstream ss;
          uint16_t value;
          std::memcpy(&value, &val, sizeof(uint16_t));
          uint8_t byte = value & 0xFF;
          ss << static_cast<unsigned int>(byte);
          result.push_back(ss.str());
      }
      else
      {
          std::stringstream ss;
          std::uint32_t uintValue;
          std::memcpy(&uintValue, &val, sizeof(std::uint32_t));
          ss << uintValue;
          result.push_back(ss.str());
      }
    }
  }

  return result;
}

WDC1File::~WDC1File()
{
  close();
}

size_t WDC1File::recordBytes(unsigned int recordIndex) const
{
  if (recordIndex >= m_recordOffsets.size())
    return 0;
  return wdc::bytesFrom(getBuffer(), static_cast<size_t>(size), m_recordOffsets[recordIndex]);
}

const unsigned char * WDC1File::palletBlock(unsigned int fieldIndex, size_t & bytes) const
{
  bytes = 0;
  const auto it = m_palletBlockOffsets.find(fieldIndex);
  if (!getBuffer() || it == m_palletBlockOffsets.end() || it->second >= size)
    return nullptr;

  // The block's size is the file's word. No more of it is read than the file has.
  bytes = static_cast<size_t>(size - it->second);
  if (bytes > m_fieldStorageInfo[fieldIndex].additional_data_size)
    bytes = m_fieldStorageInfo[fieldIndex].additional_data_size;
  return getBuffer() + it->second;
}

bool WDC1File::commonValue(unsigned int recordIndex, unsigned int fieldIndex, std::uint32_t & value) const
{
  const auto fieldIt = m_commonData.find(fieldIndex);
  if (fieldIt == m_commonData.end() || recordIndex >= m_IDs.size())
    return false;

  const auto valueIt = fieldIt->second.find(m_IDs[recordIndex]);
  if (valueIt == fieldIt->second.end())
    return false;

  value = valueIt->second;
  return true;
}

// The value of a column of any type but int64/uint64, in 32 bits. See wdcfield.h for how the
// formats store one and for what is not read.
bool WDC1File::readFieldValue(unsigned int recordIndex, unsigned int fieldIndex, uint arrayIndex, uint arraySize, unsigned int & result) const
{
  result = 0;
  if (recordIndex >= m_recordOffsets.size() || fieldIndex >= m_fieldStorageInfo.size())
    return false;

  const field_storage_info & info = m_fieldStorageInfo[fieldIndex];
  if (info.storage_type > wdc::STORAGE_PALLET_ARRAY)
  {
    LOG_ERROR << "Reading data from type" << info.storage_type << "is not implemented";
    return false;
  }

  size_t palletBytes = 0;
  const unsigned char * pallet = nullptr;
  if (info.storage_type == FIELD_COMPRESSION::BITPACKED_INDEXED || info.storage_type == FIELD_COMPRESSION::BITPACKED_INDEXED_ARRAY)
    pallet = palletBlock(fieldIndex, palletBytes);

  std::uint32_t common = 0;
  const bool hasCommon = (info.storage_type == FIELD_COMPRESSION::COMMON_DATA) && commonValue(recordIndex, fieldIndex, common);

  std::uint32_t value = 0;
  const bool ok = wdc::readField32(info, m_recordOffsets[recordIndex], recordBytes(recordIndex), pallet, palletBytes,
                                   hasCommon ? &common : nullptr, arrayIndex, arraySize, value);
  result = value;
  return ok;
}

// The value of a 64-bit column, all of it.
bool WDC1File::readFieldValue64(unsigned int recordIndex, unsigned int fieldIndex, uint arrayIndex, uint arraySize, std::uint64_t & result) const
{
  result = 0;
  if (recordIndex >= m_recordOffsets.size() || fieldIndex >= m_fieldStorageInfo.size())
    return false;

  const field_storage_info & info = m_fieldStorageInfo[fieldIndex];

  size_t palletBytes = 0;
  const unsigned char * pallet = palletBlock(fieldIndex, palletBytes);

  std::uint32_t common = 0;
  const bool hasCommon = commonValue(recordIndex, fieldIndex, common);

  return wdc::readField64(info, m_recordOffsets[recordIndex], recordBytes(recordIndex), pallet, palletBytes,
                          hasCommon ? &common : nullptr, arrayIndex, arraySize, result);
}

uint32 WDC1File::readBitpackedValue(field_storage_info info, unsigned char * recordOffset) const
{
  // Read in place, the bytes the field occupies and no others (wdcfield.h). They used to be
  // copied into a block of exactly their number, which was then read as four bytes and never
  // freed; a field that begins inside a byte and reaches into a fifth one lost its top bits
  // on the way.
  return static_cast<uint32>(wdc::readBitpacked(recordOffset, info.field_offset_bits, info.field_size_bits));
}



