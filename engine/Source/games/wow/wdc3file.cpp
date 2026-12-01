#include "wdc3file.h"
#include "wdcfield.h"

#include "logger/Logger.h"

#include "Game.h" // GAMEDIRECTORY Singleton

#include <sstream>
#include <bitset>
#include <cstdint>
#include <cstring>

#include "WoWDatabase.h"

#define WDC3_READ_DEBUG 0
#define WDC3_READ_DEBUG_FIRST_RECORDS 0

WDC3File::WDC3File(const QString & file):
WDB5File(file), m_sectionHeader(0), m_sectionData(0), m_sectionDataSize(0), m_firstExtraRecord(0),
m_palletData(0)
{
}

void WDC3File::readWDC3Header()
{
  // Read the 4-char magic first. WDC5 (WoW 11.0+) inserts a preamble after the
  // magic -- a uint32 schema version followed by a 128-byte build string --
  // ahead of the otherwise WDC3-identical header. WDC2/3/4 have no preamble.
  // The section data itself is reached via the absolute section_header.file_offset,
  // so the WDC4/5 inter-section chunk array needs no explicit skipping here.
  read(m_header.magic, sizeof(m_header.magic));

  if (strncmp(m_header.magic, "WDC5", 4) == 0)
    seek(sizeof(m_header.magic) + 4 + 128); // past magic + version + build string

  // read the remainder of the header (everything after 'magic') contiguously
  read(reinterpret_cast<char *>(&m_header) + sizeof(m_header.magic),
       sizeof(WDC3File::header) - sizeof(m_header.magic));

#if WDC3_READ_DEBUG > 1
  LOG_INFO << "magic" << m_header.magic[0] << m_header.magic[1] << m_header.magic[2] << m_header.magic[3];
  LOG_INFO << "record count" << m_header.record_count;
  LOG_INFO << "field count" << m_header.field_count;
  LOG_INFO << "record size" << m_header.record_size;
  LOG_INFO << "string table size" << m_header.string_table_size;
  LOG_INFO << "layout hash" << m_header.layout_hash;
  LOG_INFO << "min id" << m_header.min_id;
  LOG_INFO << "max id" << m_header.max_id;
  LOG_INFO << "locale" << m_header.locale;
  LOG_INFO << "flags" << m_header.flags;
  LOG_INFO << "id index" << m_header.id_index;
  LOG_INFO << "total_field_count" << m_header.total_field_count;
  LOG_INFO << "bitpacked_data_offset" << m_header.bitpacked_data_offset;
  LOG_INFO << "lookup_column_count" << m_header.lookup_column_count;
  LOG_INFO << "field_storage_info_size" << m_header.field_storage_info_size;
  LOG_INFO << "common_data_size" << m_header.common_data_size;
  LOG_INFO << "pallet_data_size" << m_header.pallet_data_size;
  LOG_INFO << "section_count" << m_header.section_count;
#endif
}

bool WDC3File::open()
{
  if (!CASCFile::open(false))
  {
    LOG_ERROR << "An error occured while trying to read the DBCFile" << fullname();
    return false;
  }

  readWDC3Header();

  recordSize = m_header.record_size;
  recordCount = m_header.record_count;
  fieldCount = m_header.field_count;
  stringSize = m_header.string_table_size;

  m_sectionHeader = new section_header[m_header.section_count];
  read(m_sectionHeader, sizeof(section_header) * m_header.section_count);

#if WDC3_READ_DEBUG > 1
  for (uint i = 0; i < m_header.section_count; i++)
  {
    LOG_INFO << "---------------SECTION--------------------";
    LOG_INFO << "tact_key_hash" << m_sectionHeader[i].tact_key_hash;
    LOG_INFO << "file_offset" << m_sectionHeader[i].file_offset;
    LOG_INFO << "record_count" << m_sectionHeader[i].record_count;
    LOG_INFO << "string_table_size" << m_sectionHeader[i].string_table_size;
    LOG_INFO << "offset_records_end" << m_sectionHeader[i].offset_records_end;
    LOG_INFO << "id_list_size" << m_sectionHeader[i].id_list_size;
    LOG_INFO << "relationship_data_size" << m_sectionHeader[i].relationship_data_size;
    LOG_INFO << "offset_map_id_count" << m_sectionHeader[i].offset_map_id_count;
    LOG_INFO << "copy_table_count" << m_sectionHeader[i].copy_table_count;
    LOG_INFO << "------------------------------------------";
  }
#endif

  std::vector<field_structure> fieldStructure(fieldCount);
  read(fieldStructure.data(), fieldCount * sizeof(field_structure));
#if WDC3_READ_DEBUG > 3
  LOG_INFO << "--------------------------";
#endif
  for (uint i = 0; i < fieldCount; i++)
  {
#if WDC3_READ_DEBUG > 3
    LOG_INFO << "pos" << fieldStructure[i].position << "size :" << fieldStructure[i].size << "->" << (32 - fieldStructure[i].size) / 8 << "bytes";
#endif
    m_fieldSizes[fieldStructure[i].position] = fieldStructure[i].size;
  }
#if WDC3_READ_DEBUG > 3
  LOG_INFO << "--------------------------";
#endif


  // read storage info
  if (m_header.field_storage_info_size > 0)
  {
    for (uint i = 0; i < (m_header.field_storage_info_size / sizeof(field_storage_info)); i++)
    {
      field_storage_info info;
      read(&info, sizeof(info));
      m_fieldStorageInfo.push_back(info);
    }
#if WDC3_READ_DEBUG > 3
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

  // read pallet data
  if (m_header.pallet_data_size > 0)
  {
    m_palletData = new unsigned char[m_header.pallet_data_size];
    read(m_palletData, m_header.pallet_data_size);

    uint fieldId = 0;
    uint32 offset = 0;
    for (auto it : m_fieldStorageInfo)
    {
      if ((it.storage_type == FIELD_COMPRESSION::BITPACKED_INDEXED ||
        it.storage_type == FIELD_COMPRESSION::BITPACKED_INDEXED_ARRAY) &&
        (it.additional_data_size != 0))
      {
        m_palletBlockOffsets[fieldId] = offset;
#if WDC3_READ_DEBUG > 4
        LOG_INFO << fieldId << "=>" << offset;
#endif
        offset += it.additional_data_size;
      }
      fieldId++;
    }
  }

  // read common data
  unsigned char * commonData = 0;
  if (m_header.common_data_size > 0)
  {
    commonData = new unsigned char[m_header.common_data_size];
    read(commonData, m_header.common_data_size);

    uint fieldId = 0;
    size_t offset = 0;
    for (auto it : m_fieldStorageInfo)
    {
      if ((it.storage_type == FIELD_COMPRESSION::COMMON_DATA) && (it.additional_data_size != 0))
      {
        unsigned char * ptr = commonData + offset;

        std::map<uint32, uint32> commonVals;
#if WDC3_READ_DEBUG > 4
        LOG_INFO << "Field" << fieldId;
#endif
        for (uint i = 0; i < it.additional_data_size / 8; i++)
        {
          uint32 id;
          uint32 val;                                                                                                                                 
          memcpy(&id, ptr, 4);
          ptr += 4;
          memcpy(&val, ptr, 4);
          ptr += 4;

#if WDC3_READ_DEBUG > 4
          LOG_INFO << id << "=>" << val;
#endif
          commonVals[id] = val;
        }
        m_commonData[fieldId] = commonVals;
        offset += it.additional_data_size;

      }
      fieldId++;
    }
    delete[] commonData;
  }

  // a section = 
  // 1. records
  // 2. string block
  // 3. id list
  // 4. copy table
  // 5. offset map 
  // 6. offset map id list
  // 7. relationship map 

  // this only supports one section. We need to be able to loop and support multiple sections.
  // compute section size is, for now, either :
  // - nb sections is 2, then it's section 2 beginning - section 1 beginning
  // - nb sections is 1, then it's filesize - section 1 beginning
  size_t sectionSize = 0;

  if (m_header.section_count == 1)
    sectionSize = size - m_sectionHeader[0].file_offset;
  else
    sectionSize = m_sectionHeader[1].file_offset - m_sectionHeader[0].file_offset;                                                      

  seek(m_sectionHeader[0].file_offset);
  m_sectionData = new unsigned char[sectionSize];
  m_sectionDataSize = sectionSize;
  read(m_sectionData, sectionSize);

  // maintain curPtr to location of the block along section reading
  unsigned char * curPtr = m_sectionData;

  // 1. records
  // note that we are only storing offset to the different record, actual reading is performed in get method
  if ((m_header.flags & 0x01) == 0) // non sparse table
  { 
    recordCount = m_sectionHeader[0].record_count;
    m_recordOffsets.reserve(recordCount);
    // store offsets
    for (uint i = 0; i < recordCount; i++)
      m_recordOffsets.push_back(m_sectionData + (i*recordSize));

    curPtr += (recordSize * recordCount);
  }
  else
  {
    curPtr += (m_sectionHeader[0].offset_records_end - m_sectionHeader[0].file_offset);
  }

  // 2. string block
  // only update curPtr, actual values are read in get method when accessing record
#if WDC3_READ_DEBUG > 4
  LOG_INFO << "---- STRING TABLE ----";
  for (uint i = 0; i < 100 ; i++)
  {
    std::string value(reinterpret_cast<char *>(curPtr+i));
    LOG_INFO << i << value.c_str();
  }
  LOG_INFO << "---- STRING TABLE ----";
#endif
  curPtr += m_sectionHeader[0].string_table_size;

  // 3. id list
  if (m_sectionHeader[0].id_list_size > 0)
  {
    size_t nbId = m_sectionHeader[0].id_list_size / 4;
    m_IDs.reserve(nbId);

    uint32 * vals = new uint32[nbId];
    memcpy(vals, curPtr, nbId * sizeof(uint32));
    curPtr += m_sectionHeader[0].id_list_size;

    m_IDs.assign(vals, vals + nbId);

    delete[] vals;
  }
  else
  {
    m_IDs.reserve(recordCount);
    
    field_storage_info info = m_fieldStorageInfo[m_header.id_index];

#if WDC3_READ_DEBUG > 2     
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
      unsigned char * recordOffset = m_sectionData + (i*recordSize);

      // The header may count more records than the section holds, or place the id outside
      // its record's bytes: such a file is not read any further.
      const size_t recordStart = static_cast<size_t>(i) * recordSize;
      const size_t left = recordStart < sectionSize ? sectionSize - recordStart : 0;
      const bool idFits = (info.storage_type == FIELD_COMPRESSION::NONE)
                            ? wdc::plainFieldFits(info.field_offset_bits, info.field_size_bits, 0, 1, left)
                            : wdc::bitpackedFieldFits(info.field_offset_bits, info.field_size_bits, left);
      if (!idFits)
      {
        LOG_ERROR << "The id of record" << i << "lies outside the section in" << fullname();
        return false;
      }

      switch (info.storage_type)
      {
        case FIELD_COMPRESSION::NONE:
        {
          // As many bytes as the id has. An id of one byte (ChrClasses) used to be copied
          // into a block of one byte and read from there as four, so its upper three bytes
          // were whatever followed that block on the heap.
          m_IDs.push_back(wdc::readLow32(recordOffset + info.field_offset_bits / 8, info.field_size_bits / 8));
          break;
        }
        case FIELD_COMPRESSION::COMMON_DATA:
          LOG_ERROR << "Reading ID from Common Data is not implemented";
          return false;
        case FIELD_COMPRESSION::BITPACKED:
        case FIELD_COMPRESSION::BITPACKED_INDEXED:
        case FIELD_COMPRESSION::BITPACKED_SIGNED:
        {
          uint id = readBitpackedValue(info, recordOffset);
          m_IDs.push_back(id);
          break;
        }
        case FIELD_COMPRESSION::BITPACKED_INDEXED_ARRAY:
          LOG_ERROR << "Reading ID from Bitpacked Indexed Array is not implemented";
          return false;
        default:
          LOG_ERROR << "Reading ID from type" << info.storage_type << "is not implemented";
          return false;
      }
    }
  }

  // 4. copy table
  std::vector<copy_table_entry> copyTable;
  if (m_sectionHeader[0].copy_table_count > 0)
  {
    copyTable.reserve(m_sectionHeader[0].copy_table_count);
    copy_table_entry * vals = new copy_table_entry[m_sectionHeader[0].copy_table_count];
    memcpy(vals, curPtr, m_sectionHeader[0].copy_table_count * sizeof(copy_table_entry));
    copyTable.assign(vals, vals + m_sectionHeader[0].copy_table_count);
    
    curPtr += (m_sectionHeader[0].copy_table_count * sizeof(copy_table_entry));
    delete[] vals;
  }

  // 5. offset map
#pragma pack(2)
  struct offset_map_entry
  {
    uint32 offset;
    uint16 size;
  };

  std::vector<offset_map_entry> offsetMap;

  if (m_sectionHeader[0].offset_map_id_count > 0)
  {
    offsetMap.reserve(m_sectionHeader[0].offset_map_id_count);
    offset_map_entry * vals = new offset_map_entry[m_sectionHeader[0].offset_map_id_count];
    memcpy(vals, curPtr, m_sectionHeader[0].offset_map_id_count * sizeof(offset_map_entry));
    offsetMap.assign(vals, vals + m_sectionHeader[0].offset_map_id_count);

    curPtr += (m_sectionHeader[0].offset_map_id_count * sizeof(offset_map_entry));
    delete[] vals;
  }

  // 6. relationship map
  if (m_sectionHeader[0].relationship_data_size > 0)
  {
    struct relationship_entry
    {
      uint32 foreign_id;
      uint32 record_index;
    };

    uint32 nbEntries;
    memcpy(&nbEntries, curPtr, 4);
    curPtr += (4 + 8);

    for (uint i = 0; i < nbEntries; i++)
    {
      uint32 foreignKey;
      uint32 recordIndex;
      memcpy(&foreignKey, curPtr, 4);
      curPtr += 4;
      memcpy(&recordIndex, curPtr, 4);
      curPtr += 4;
      std::stringstream ss;
      ss << foreignKey;
      m_relationShipData[recordIndex] = ss.str();
    }

#if WDC3_READ_DEBUG > 4
    LOG_INFO << "---- RELATIONSHIP DATA ----";
    for (auto it : m_relationShipData)
      LOG_INFO << it.first << "->" << it.second.c_str();
    LOG_INFO << "---- RELATIONSHIP DATA ----";
#endif
  }

  // 7. offset map id list
  if (m_sectionHeader[0].offset_map_id_count > 0)
  {
    m_IDs.clear();
    m_IDs.reserve(m_sectionHeader[0].offset_map_id_count);
    uint32 * vals = new uint32[m_sectionHeader[0].offset_map_id_count];
    memcpy(vals, curPtr, m_sectionHeader[0].offset_map_id_count * sizeof(uint32));
    
    m_IDs.assign(vals, vals + m_sectionHeader[0].offset_map_id_count);

    delete[] vals;
  }

  // set up data based on elements read
  if (offsetMap.size() > 0)
  {
    m_recordOffsets.clear();
    m_isSparseTable = true;

    for (auto it : offsetMap)
      m_recordOffsets.push_back(m_sectionData - m_sectionHeader[0].file_offset + it.offset);
  }

  if (copyTable.size() > 0)
  {
    uint nbEntries = copyTable.size();

    m_IDs.reserve(m_recordOffsets.size() + nbEntries);
    m_recordOffsets.reserve(m_recordOffsets.size() + nbEntries);

    // create a id->offset map
    std::map<uint32, unsigned char*> IDToOffsetMap;

    for (uint i = 0; i < m_recordOffsets.size(); i++)
    {
      IDToOffsetMap[m_IDs[i]] = m_recordOffsets[i];
    }

    for (auto it : copyTable)
    {
      m_IDs.push_back(it.newRowId);
      m_recordOffsets.push_back(IDToOffsetMap[it.copiedRowId]);
    }
  }

  // Everything up to here lies in section 0; get() has to tell the records behind it apart.
  m_firstExtraRecord = m_recordOffsets.size();

  // ----- Additional sections (WDC3+ is multi-section) -----
  // The block above only read section 0. New / recently-added records -- notably unreleased
  // content the installed client is entitled to (e.g. PTR raid bosses) -- live in further
  // sections, which WMV historically dropped. Append each readable section's records + ids so
  // they resolve too. Encrypted sections you have no key for come back all-zeroed (CASC zeroes
  // what it cannot decrypt) and are skipped; sections whose key is present decrypt to plain data
  // and read like section 0. Per-section copy tables / sparse offset maps are not merged here
  // (uncommon for this extra content). Their texts are read from each section's own string
  // block (ExtraSection).
  if ((m_header.flags & 0x01) == 0) // non-sparse tables only
  {
    field_storage_info idInfo = m_fieldStorageInfo.empty()
                                  ? field_storage_info()
                                  : m_fieldStorageInfo[m_header.id_index];
    for (uint s = 1; s < m_header.section_count; s++)
    {
      const section_header & sh = m_sectionHeader[s];
      if (sh.record_count == 0 || sh.file_offset >= size)
        continue;

      const size_t secSize = (s + 1 < m_header.section_count)
                               ? (m_sectionHeader[s + 1].file_offset - sh.file_offset)
                               : (size - sh.file_offset);
      const size_t recBytes = static_cast<size_t>(recordSize) * sh.record_count;
      if (secSize == 0 || sh.file_offset + secSize > size || recBytes > secSize)
        continue; // malformed -- don't walk off the buffer

      unsigned char * buf = new unsigned char[secSize];
      // Zero first: when CASC lacks the key for an encrypted section it leaves the buffer
      // unfilled, so without this the read would surface stale heap bytes (looking like random
      // records). Zeroed -> the all-zero check below skips the section cleanly.
      memset(buf, 0, secSize);
      seek(sh.file_offset);
      read(buf, secSize);
      m_extraSectionData.push_back(buf);

      // Sections we have no key for end up all-zeroed -> nothing to recover.
      bool zeroed = true;
      for (size_t i = 0; i < recBytes; i++)
        if (buf[i] != 0) { zeroed = false; break; }
      if (zeroed)
        continue;

      const size_t firstNewRecord = m_recordOffsets.size();
      for (uint i = 0; i < sh.record_count; i++)
        m_recordOffsets.push_back(buf + static_cast<size_t>(i) * recordSize);

      // ids: explicit id list (after records + string block) or inline in the record
      if (sh.id_list_size > 0)
      {
        const size_t idOfs = recBytes + sh.string_table_size;
        if (idOfs + sh.id_list_size > secSize)
        {
          m_recordOffsets.resize(firstNewRecord); // can't locate ids -> drop these records
          continue;
        }
        for (uint i = 0; i < sh.id_list_size / 4; i++)
          m_IDs.push_back(static_cast<uint32>(wdc::readLittleEndian(buf + idOfs + static_cast<size_t>(i) * 4, 4)));
      }
      else
      {
        // inline id stored in the record (mirror the section-0 inline path)
        for (uint i = 0; i < sh.record_count; i++)
        {
          unsigned char * recordOffset = buf + static_cast<size_t>(i) * recordSize;
          const size_t left = secSize - static_cast<size_t>(i) * recordSize; // recBytes <= secSize
          uint32 id = 0;
          switch (idInfo.storage_type)
          {
            case FIELD_COMPRESSION::NONE:
              // an id the file places outside the section stays 0
              if (wdc::plainFieldFits(idInfo.field_offset_bits, idInfo.field_size_bits, 0, 1, left))
                id = wdc::readLow32(recordOffset + idInfo.field_offset_bits / 8, idInfo.field_size_bits / 8);
              break;
            case FIELD_COMPRESSION::BITPACKED:
            case FIELD_COMPRESSION::BITPACKED_INDEXED:
            case FIELD_COMPRESSION::BITPACKED_SIGNED:
              if (wdc::bitpackedFieldFits(idInfo.field_offset_bits, idInfo.field_size_bits, left))
                id = readBitpackedValue(idInfo, recordOffset);
              break;
            default:
              break; // unsupported inline id compression -> leave 0
          }
          m_IDs.push_back(id);
        }
      }

      // Keep m_IDs aligned 1:1 with m_recordOffsets no matter how this section's id list
      // parsed -- get()/fill() index m_IDs[recordIndex], so any desync would read out of bounds.
      if (m_IDs.size() != m_recordOffsets.size())
        m_IDs.resize(m_recordOffsets.size(), 0);

      ExtraSection section;
      section.firstRecord = firstNewRecord;
      section.recordCount = m_recordOffsets.size() - firstNewRecord;
      section.data = buf;
      section.size = secSize;

      // Its texts lie behind its records (recBytes <= secSize), as far as the buffer goes.
      section.stringsBegin = recBytes;
      section.stringsSize = sh.string_table_size;
      if (section.stringsSize > secSize - recBytes)
        section.stringsSize = secSize - recBytes;

      // See ExtraSection::stringShift. The sections in front of this one, with their
      // records and texts as the headers count them, whether they could be read or not.
      std::uint64_t recordsUpToHere = sh.record_count;
      std::uint64_t stringsBefore = 0;
      for (uint before = 0; before < s; before++)
      {
        recordsUpToHere += m_sectionHeader[before].record_count;
        stringsBefore += m_sectionHeader[before].string_table_size;
      }
      const std::uint64_t recordsAfter = m_header.record_count > recordsUpToHere ? m_header.record_count - recordsUpToHere : 0;
      section.stringShift = recordsAfter * m_header.record_size + stringsBefore;

      m_extraSections.push_back(section);
    }
  }

  recordCount = m_recordOffsets.size();

  /*
   // For reverse engineering purpose only
  for (uint r = 69; r < 75; r++)
  {
    unsigned char * offset = m_recordOffsets[r];
    unsigned char * nextoff = m_recordOffsets[r+1];
    for (uint i = 0; i < (nextoff - offset); i++)
    {
      LOG_INFO << i << *(offset + i) << *(reinterpret_cast<char *>(offset + i));

    }
  }
  */




#if WDC3_READ_DEBUG_FIRST_RECORDS > 0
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


bool WDC3File::close()
{
  return WDB5File::close();
}

// How many bytes a declared field occupies inside a sparse record, per element.
static size_t sparseWidthOf(const QString & type)
{
  if (type == "uint64" || type == "int64") return 8;
  if (type == "int8"  || type == "uint8")  return 1;
  if (type == "int16" || type == "uint16") return 2;
  return 4;                                // int32, uint32, float
}

// Where the field declared at `fieldPos` really begins inside a sparse record.
//
// Sparse records store their fields inline and back to back, strings included, so nothing
// after the first string sits at the offset m_fieldStorageInfo reports -- those offsets
// describe fixed-size records. Reading ItemSparse.ExpansionID through them yielded values
// in the +-2e9 range instead of 0..11. The only way to find such a field is to walk
// everything in front of it, which is why every preceding field has to be declared even
// when nobody wants its value (see FieldStructure::store).
//
// The loop runs f <= fieldPos over fields[] on purpose, matching the string walk it
// generalises: fields[] carries the non-inline key at index 0, which shifts every later
// entry by one against the record positions. That holds as long as a table declares its
// key first and the remaining fields in ascending pos order.
unsigned char * WDC3File::sparseFieldPtr(unsigned char * recordOffset,
                                         const core::TableStructure * structure,
                                         int fieldPos) const
{
  const char * bufStart = reinterpret_cast<const char *>(m_sectionData);
  const char * bufEnd = bufStart + m_sectionDataSize;
  unsigned char * ptr = recordOffset;

  // A record the offset map places outside the section, or one a copy table names without
  // there being a row to copy.
  if (wdc::bytesFrom(m_sectionData, m_sectionDataSize, recordOffset) == 0)
    return nullptr;

  for (int f = 0; f <= fieldPos && f < static_cast<int>(structure->fields.size()); f++)
  {
    const core::FieldStructure * fs = structure->fields[f];
    if (fs->isKey)
      continue;                       // non-inline id: not part of the record at all

    if (fs->type == "text")
    {
      for (unsigned int a = 0; a < fs->arraySize; a++)
      {
        const char * s = reinterpret_cast<const char *>(ptr);
        if (s < bufStart || s >= bufEnd)
          return nullptr;
        ptr += strnlen(s, static_cast<size_t>(bufEnd - s)) + 1;
      }
    }
    else
    {
      ptr += sparseWidthOf(fs->type) * fs->arraySize;
    }

    if (reinterpret_cast<const char *>(ptr) > bufEnd)
      return nullptr;
  }

  return ptr;
}

std::vector<std::string> WDC3File::get(unsigned int recordIndex, const core::TableStructure * structure) const
{
  std::vector<std::string> result;
  unsigned char * recordOffset = m_recordOffsets[recordIndex];

  for (auto it : structure->fields)
  {
    wow::FieldStructure * field = dynamic_cast<wow::FieldStructure *>(it);

    // Declared purely so the sparse walk above can step over it. It has no column, so it
    // must contribute no value either -- the INSERT is built from the stored fields only.
    if (!field->store)
      continue;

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
      bool haveValue = false;

      // Sparse records need the inline walk; the storage-info offsets only describe
      // fixed-size records and give nonsense for anything behind a string.
      if (m_isSparseTable && field->type != "text")
      {
        const size_t width = sparseWidthOf(field->type);
        unsigned char * p = sparseFieldPtr(recordOffset, structure, field->pos);
        const char * bufEnd = reinterpret_cast<const char *>(m_sectionData) + m_sectionDataSize;
        if (p && reinterpret_cast<const char *>(p + width * (i + 1)) <= bufEnd)
        {
          if (wide)
            val64 = wdc::readLittleEndian(p + width * i, width);
          else
            std::memcpy(&val, p + width * i, width);
          haveValue = true;
        }
      }
      else
      {
        haveValue = wide ? readFieldValue64(recordIndex, field->pos, i, field->arraySize, val64)
                         : readFieldValue(recordIndex, field->pos, i, field->arraySize, val);
      }

      if (!haveValue)
      {
        // The field position is out of range for this record's actual layout (a build whose DB2
        // layout doesn't match the curated positions). Emit a default so the row still has one
        // value per column -- otherwise the INSERT gets fewer values than columns and the ENTIRE
        // table fails to fill, which then cascades (e.g. an empty CreatureDisplayInfo left a bad
        // model id that crashed RaceInfos::init on startup).
        result.push_back(field->type == "text" ? "" : "0");
        continue;
      }

      if (field->type == "text")
      {
        // All strings live inside the section buffer; keep every read bounded to
        // it so a stale/garbage offset (e.g. a field position that shifted on a
        // newer build) cannot walk off the heap and crash.
        const char * bufStart = reinterpret_cast<const char *>(m_sectionData);
        const char * bufEnd = bufStart + m_sectionDataSize;
        // For non-sparse tables the real strings live in the string block that
        // follows the records (see parse: curPtr += recordSize * recordCount).
        // A computed pointer that lands in the record region instead means a bad
        // offset -- e.g. an unnamed choice whose Name_Lang offset resolves back
        // into record data -- and must read as empty, not as garbage bytes.
        const char * strStart = bufStart;
        if (!m_isSparseTable)
          strStart = bufStart + static_cast<size_t>(recordSize) * m_sectionHeader[0].record_count;
        char * stringPtr = nullptr;

        if (m_isSparseTable)
        {
          unsigned char * ptr = recordOffset;
          // walk inline strings up to this field's position
          for (int f = 0; f <= field->pos && f < static_cast<int>(structure->fields.size()); f++)
          {
            if (structure->fields[f]->isKey)
              continue;

            if (structure->fields[f]->type == "uint64" || structure->fields[f]->type == "int64")
            {
              ptr += 8;
            }
            else
            {
              const char * s = reinterpret_cast<const char *>(ptr);
              if (s < bufStart || s >= bufEnd) { ptr = nullptr; break; }
              size_t len = strnlen(s, static_cast<size_t>(bufEnd - s));
              ptr = ptr + len + 1;
            }
          }
          stringPtr = reinterpret_cast<char *>(ptr);
        }
        else if (recordIndex < m_firstExtraRecord)
        {
          stringPtr = reinterpret_cast<char *>(recordOffset + m_fieldStorageInfo[field->pos].field_offset_bits / 8 + val - ((m_header.record_count - m_sectionHeader[0].record_count) * m_header.record_size));
        }
        else if (const ExtraSection * section = extraSection(recordIndex))
        {
          // A record of a further section: its text is in that section's own buffer, in the
          // string block behind the section's records, and nowhere else. (Section 0's
          // limits used to be applied to such a record as well; whenever the two buffers
          // happened to lie so that the address fell inside, a piece of some other record's
          // text came back -- a different one at every start, seen in Mount.)
          bufStart = reinterpret_cast<const char *>(section->data);
          strStart = bufStart + section->stringsBegin;
          bufEnd = strStart + section->stringsSize;

          // Where the text begins in the buffer, counted in whole numbers first: the field
          // can say anything, and only a place inside the string block is turned into an
          // address.
          const std::uint64_t fromBuffer = static_cast<std::uint64_t>(recordOffset - section->data)
                                           + m_fieldStorageInfo[field->pos].field_offset_bits / 8 + val;
          if (fromBuffer >= section->stringShift)
          {
            const std::uint64_t at = fromBuffer - section->stringShift;
            if (at >= section->stringsBegin && at - section->stringsBegin < section->stringsSize)
              stringPtr = const_cast<char *>(bufStart) + static_cast<size_t>(at);
          }
        }

        const char * sp = reinterpret_cast<const char *>(stringPtr);
        if (!sp || sp < strStart || sp >= bufEnd)
        {
          result.push_back("");
        }
        else
        {
          size_t len = strnlen(sp, static_cast<size_t>(bufEnd - sp));
          std::string value(sp, len);
          std::replace(value.begin(), value.end(), '"', '\'');
          result.push_back(value);
        }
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

WDC3File::~WDC3File()
{
  close();
  delete [] m_sectionHeader;
  delete [] m_sectionData;
  delete [] m_palletData;
  for (unsigned char * buf : m_extraSectionData)
    delete [] buf;
}

const WDC3File::ExtraSection * WDC3File::extraSection(unsigned int recordIndex) const
{
  for (const ExtraSection & section : m_extraSections)
  {
    if (recordIndex >= section.firstRecord && recordIndex - section.firstRecord < section.recordCount)
      return &section;
  }
  return nullptr;
}

size_t WDC3File::recordBytes(unsigned int recordIndex) const
{
  if (recordIndex >= m_recordOffsets.size())
    return 0;

  const unsigned char * record = m_recordOffsets[recordIndex];
  if (recordIndex < m_firstExtraRecord)
    return wdc::bytesFrom(m_sectionData, m_sectionDataSize, record);

  if (const ExtraSection * section = extraSection(recordIndex))
    return wdc::bytesFrom(section->data, section->size, record);
  return 0;
}

const unsigned char * WDC3File::palletBlock(unsigned int fieldIndex, size_t & bytes) const
{
  bytes = 0;
  const auto it = m_palletBlockOffsets.find(fieldIndex);
  if (!m_palletData || it == m_palletBlockOffsets.end() || it->second >= m_header.pallet_data_size)
    return nullptr;

  // The block's size is the file's word. No more of it is read than the pallet data has.
  bytes = m_header.pallet_data_size - it->second;
  if (bytes > m_fieldStorageInfo[fieldIndex].additional_data_size)
    bytes = m_fieldStorageInfo[fieldIndex].additional_data_size;
  return m_palletData + it->second;
}

bool WDC3File::commonValue(unsigned int recordIndex, unsigned int fieldIndex, std::uint32_t & value) const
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
bool WDC3File::readFieldValue(unsigned int recordIndex, unsigned int fieldIndex, uint arrayIndex, uint arraySize, unsigned int & result) const
{
  result = 0;

  // Guard against stale/out-of-range field positions (e.g. a schema field whose
  // position was not refreshed for the current build). Reading past the file's
  // field/record arrays would otherwise corrupt memory / crash.
  if (recordIndex >= m_recordOffsets.size() || fieldIndex >= m_fieldStorageInfo.size())
    return false;

  const field_storage_info & info = m_fieldStorageInfo[fieldIndex];
  if (info.storage_type > wdc::STORAGE_BITPACKED_SIGNED)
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
bool WDC3File::readFieldValue64(unsigned int recordIndex, unsigned int fieldIndex, uint arrayIndex, uint arraySize, std::uint64_t & result) const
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

uint32 WDC3File::readBitpackedValue(field_storage_info info, unsigned char * recordOffset) const
{
  // Read in place, the bytes the field occupies and no others (wdcfield.h). They used to be
  // copied into a block of exactly their number, which was then read as four bytes and never
  // freed; a field that begins inside a byte and reaches into a fifth one lost its top bits
  // on the way.
  return static_cast<uint32>(wdc::readBitpacked(recordOffset, info.field_offset_bits, info.field_size_bits));
}




