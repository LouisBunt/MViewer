/*
 * CASCFile.cpp
 *
 *  Created on: 23 oct. 2014
 *      Author: Jerome
 */

#include "CASCFile.h"

#ifndef __CASCLIB_SELF__
  #define __CASCLIB_SELF__
#endif
#include "CascLib.h"

#include "CASCChunks.h"
#include "FileBounds.h"
#include "Game.h"
#include "logger/Logger.h"

#include <QByteArray>
// #define DEBUG_READ

std::vector<std::string> KNOWN_CHUNKS =
{
  "PFID",
  "SFID",
  "AFID",
  "BFID",
  "MD21",
  "TXAC",
  "EXPT",
  "EXP2",
  "PABC",
  "PADC",
  "PSBC",
  "PEDC",
  "SKID",
  "TXID",
  "LDV1",
  "AFM2",
  "AFSA",
  "AFSB",
  "SKL1",
  "SKA1",
  "SKB1",
  "SKS1",
  "SKPD"
  /*
  "MOHD",
  "MOTX",
  "MOMT",
  "MOUV",
  "MOGN",
  "MOGI",
  "MOSB",
  "MOPV",
  "MOPT",
  "MOPR",
  "MOVV",
  "MOVB",
  "MOLT",
  "MODS",
  "MODN",
  "MODD",
  "MFOG",
  "MCVP",
  "GFID",
  "MOGP",
  "MOPY",
  "MOVI",
  "MOVT",
  "MONR",
  "MOTV",
  "MOBA",
  "MOLR",
  "MODR",
  "MOBN",
  "MOBR",
  "MOCV",
  "MLIQ",
  "MORI",
  "MORB",
  "MOTA",
  "MOBS",
  "MDAL",
  "MOPL",
  "MOPB",
  "MOLS",
  "MOLP"
  */
};

CASCFile::CASCFile(QString path, int id)
  : GameFile(path, id), m_handle(0)
{
}

CASCFile::~CASCFile()
{
  close();
}

size_t CASCFile::read(void* dest, size_t bytes)
{
  if (m_useMemoryBuffer)
  {
    return GameFile::read(dest, bytes);
  }
  else
  {
    unsigned long result = 0;
    if (!CascReadFile(m_handle, dest, bytes, &result))
      LOG_ERROR << "Reading" << filepath << "failed." << "Error" << GetLastError();

    return result;
  }
}

void CASCFile::seek(size_t offset)
{
  if (m_useMemoryBuffer)
  {
    GameFile::seek(offset);
  }
  else
  {
    if (CascSetFilePointer(m_handle, offset, 0, FILE_BEGIN) == CASC_INVALID_POS)
      LOG_ERROR << "Seek in file" << filepath << "to position" << offset << "failed. Error" << GetLastError();
  }
}

bool  CASCFile::openFile()
{
  if ((m_fileDataId > 0 && GAMEDIRECTORY.openFile(m_fileDataId, &m_handle))
      || GAMEDIRECTORY.openFile(filepath.toStdString(), &m_handle))
  {
    return true;
  }
  LOG_ERROR << "Opening" << filepath << "(ID:" << m_fileDataId << ")" << "failed." << "Error" << GetLastError();
  return false;
}

bool CASCFile::isAlreadyOpened()
{
  if (m_handle)
    return true;
  else
    return false;
}

bool CASCFile::getFileSize(unsigned long long & s)
{
  bool result = false;
  
  if (m_handle)
  {
    s = CascGetFileSize(m_handle, 0);
  
    if (s == CASC_INVALID_SIZE)
      LOG_ERROR << "Opening" << filepath << "failed." << "Error" << GetLastError();
    else
      result = true;
  }

  return result;
}

unsigned long CASCFile::readFile()
{
  unsigned long result = 0;
  
  if (!CascReadFile(m_handle, buffer, size, &result))
    LOG_ERROR << "Reading" << filepath << "failed." << "Error" << GetLastError();
  
  return result;
}

void CASCFile::doPostOpenOperation()
{
  if (size >= sizeof(chunkHeader))
  {
    chunkHeader chunkHead;
    memcpy(&chunkHead, buffer, sizeof(chunkHeader));
    std::string magic = std::string(chunkHead.magic, 4);
    // A chunk keeps its start and its size in 32 bits, and so does the walk below: a file
    // beyond that is not read as chunks at all.
    // The first chunk's size is not asked about here. It used to be: a first chunk claiming
    // more than the file holds -- what a cut-off file looks like -- then made the file one
    // without chunks, and the model reader took its header from eight bytes too early. The
    // walk below finds that chunk broken like any other, and the file ends up unreadable.
    if (std::find(KNOWN_CHUNKS.begin(), KNOWN_CHUNKS.end(), magic) != KNOWN_CHUNKS.end() 
        && size <= 0xFFFFFFFFull)
    {
      unsigned int offset = 0;

      //LOG_INFO << "Parsing chunks for file" << filepath << "First chunk read :" << magic.c_str();
      while (offset < size)
      {
        // The file ends inside a chunk header, or a chunk claims more bytes than the file has
        // left: the list is broken from here on. The chunks before it lie whole inside the
        // file and are kept; this one is dropped, not cut down to what is left, so whoever
        // needs it finds it missing. A size taken on trust here used to walk the offset past
        // the buffer, or wrap it round to the start and never end.
        if (!inRange(offset, 1, sizeof(chunkHeader), size))
        {
          LOG_ERROR << "File" << filepath << "appears to be corrupted: chunk header at" << offset << "runs past the end at" << size;
          break;
        }

        chunkHeader ChunkHead;
        memcpy(&ChunkHead, buffer + offset, sizeof(chunkHeader));
        offset += sizeof(chunkHeader);

        if (!inRange(offset, ChunkHead.size, 1, size))
        {
          // The name is four bytes of a damaged file: written as hex, they cannot put
          // control characters into the log or end the line early.
          LOG_ERROR << "File" << filepath << "appears to be corrupted: chunk named" << QByteArray(ChunkHead.magic, 4).toHex().constData()
                    << "(hex) at" << offset << "claims" << ChunkHead.size << "bytes, the file ends at" << size;
          break;
        }

        Chunk * chunk = new Chunk();
        chunk->magic = std::string(ChunkHead.magic, 4);
        chunk->start = offset;
        chunk->size = ChunkHead.size;
        chunk->pointer = 0;
        chunks.push_back(*chunk);

        //LOG_INFO << "Chunk :" << chunk->magic.c_str() << chunk->start << chunk->size;

        offset += ChunkHead.size;
      }

      // A file that begins like a chunk list and holds no whole chunk must not be taken for
      // a file without chunks and read from its first byte.
      if (chunks.empty())
        eof = true;

      // if there is only one chunk, set it
      if (chunks.size() == 1)
        setChunk(chunks[0].magic);
    }
  }
}

bool CASCFile::doPostCloseOperation()
{
#ifdef DEBUG_READ
  LOG_INFO << this << __FUNCTION__ << "Closing" << filepath << "handle" << m_handle;
#endif
  if(m_handle)
  {
    HANDLE savedHandle = m_handle;
    m_handle = 0;

#ifdef DEBUG_READ
    bool result = CascCloseFile(savedHandle);
    LOG_INFO << __FUNCTION__ << result;
    return result;
#else
    return CascCloseFile(savedHandle);
#endif
  }

  return true;
}

void CASCFile::dumpStructure()
{
  LOG_INFO << "Structure for file" << filepath;
  for (auto it : chunks)
  {
    if (it.magic == "AFID")
    {
      LOG_INFO << "Chunk :" << it.magic.c_str() << "nb anim file id" << it.size / sizeof(AFID);
      setChunk("AFID");
      while (!isEof())
      {
        AFID afid;
        read(&afid, sizeof(AFID));
        GameFile * f = GAMEDIRECTORY.getFile(afid.fileId);
        if (f)
          LOG_INFO << f->fullname();
      }
    }
    else if (it.magic == "SKS1")
    {
      setChunk("SKS1");
      SKS1 sks1;
      read(&sks1, sizeof(sks1));
      LOG_INFO << "Chunk :" << it.magic.c_str() << "nGlobalSequences" << sks1.nGlobalSequences << "nAnimations" << sks1.nAnimations << "nAnimationLookup" << sks1.nAnimationLookup;
    }
    else if (it.magic == "SKA1")
    {
      setChunk("SKA1");
      SKA1 ska1;
      read(&ska1, sizeof(ska1));
      LOG_INFO << "Chunk :" << it.magic.c_str() << "nAttachments" << ska1.nAttachments << "nAttachLookup" << ska1.nAttachLookup;
    }
    else if (it.magic == "SKB1")
    {
      setChunk("SKB1");
      SKB1 skb1;
      read(&skb1, sizeof(skb1));
      LOG_INFO << "Chunk :" << it.magic.c_str() << "nBones" << skb1.nBones << "nKeyBoneLookup" << skb1.nKeyBoneLookup;
    }
    else if (it.magic == "SKPD")
    {
      setChunk("SKPD");
      SKPD skpd;
      read(&skpd, sizeof(skpd));
      LOG_INFO << "Chunk :" << it.magic.c_str() << "parentFileId" << skpd.parentFileId;
    }
    else if (it.magic == "BFID")
    {
      LOG_INFO << "Chunk :" << it.magic.c_str() << "nb bone files id" << it.size / sizeof(uint32);
      setChunk("BFID");
      while (!isEof())
      {
        uint32 id;
        read(&id, sizeof(uint32));
        GameFile * f = GAMEDIRECTORY.getFile(id);
        if (f)
          LOG_INFO << f->fullname();
      }
    }
    else
    {
      LOG_INFO << "Chunk :" << it.magic.c_str() << it.start << it.size;
    }
  }
}
