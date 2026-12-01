/*
 * FileBounds.h
 *
 * The arithmetic the file readers run before they trust a count, an offset or a size that came
 * out of the file itself. Kept here, free of the engine, so tests/boundstest can check it.
 *
 * A reader that finds a number out of bounds gives the file up as corrupted. Nothing here
 * shortens a table to make it fit: a table that does not lie inside its file is not a table.
 */

#ifndef _FILEBOUNDS_H_
#define _FILEBOUNDS_H_

#include <cstddef>
#include <cstdint>

// True when `count` elements of `elem` bytes, starting at byte `ofs`, lie inside a file (or a
// chunk of one) that is `fileSize` bytes long. Written as a division, so that no product or sum
// can wrap whatever the file claims. A table without elements reads nothing and is in range
// wherever its offset points: the offset of a table a file does not have promises nothing.
inline bool inRange(uint64_t ofs, uint64_t count, uint64_t elem, uint64_t fileSize)
{
  if (count == 0 || elem == 0)
    return true;
  if (ofs > fileSize)
    return false;
  return count <= (fileSize - ofs) / elem;
}

// What Texture::load needs to know about a BLP before it sizes a buffer from the header.
namespace blpbounds
{
  // Magic, type, four attribute bytes, width, height, sixteen level offsets, sixteen level sizes.
  const uint32_t HEADER_BYTES = 148;
  // The 256 colours that follow the header.
  const uint32_t PALETTE_BYTES = 1024;
  const size_t LEVELS = 16;
  // Far above the game's largest textures, and small enough that width * height * 4 still
  // fits 32 bits.
  const uint32_t MAX_SIDE = 16384;

  inline bool sideOk(uint32_t side)
  {
    return side >= 1 && side <= MAX_SIDE;
  }

  // Walks the levels the way the loader does -- up to `maxLevels`, ending at the first one the
  // header leaves empty -- and returns false when one of them is not inside the file. `largest`
  // receives the biggest of them: the levels share one buffer, and the first is not always the
  // largest a file claims.
  inline bool levelsInFile(const uint32_t * offsets, const uint32_t * sizes, size_t maxLevels,
                           uint64_t fileSize, uint32_t * largest)
  {
    uint32_t biggest = 0;
    for (size_t i = 0; i < maxLevels && i < LEVELS; i++)
    {
      if (!offsets[i] || !sizes[i])
        break;
      if (!inRange(offsets[i], sizes[i], 1, fileSize))
        return false;
      if (sizes[i] > biggest)
        biggest = sizes[i];
    }
    if (largest)
      *largest = biggest;
    return true;
  }

  // Bytes a DXT level of this size is read as: one block for every 4 x 4 pixels, begun or full.
  inline uint64_t dxtBytes(uint32_t width, uint32_t height, uint32_t blockBytes)
  {
    return (uint64_t(width) + 3) / 4 * ((uint64_t(height) + 3) / 4) * blockBytes;
  }

  // Bytes a palettised level of this size is read as: one index per pixel, then the alpha
  // values, packed 8, 2 or 1 to the byte.
  inline uint64_t palettedBytes(uint32_t width, uint32_t height, int alphaBits)
  {
    const uint64_t pixels = uint64_t(width) * height;
    if (alphaBits == 8)
      return pixels + pixels;
    if (alphaBits == 4)
      return pixels + (pixels + 1) / 2;
    if (alphaBits == 1)
      return pixels + (pixels + 7) / 8;
    return pixels;
  }

  // Whether the first level is there and at least `needed` bytes long. The loader sizes its
  // pixel buffers by the header's width and height alone; held against the first level, the
  // two sides can claim no more than the file has bytes to back up. Without this a file of a
  // kilobyte that names itself 16384 x 16384 was given buffers of more than a gigabyte.
  // `needed` is the least the level can be: dxtBytes() at 8 bytes a block, the smallest of
  // the formats, or palettedBytes() without alpha.
  inline bool firstLevelHolds(const uint32_t * offsets, const uint32_t * sizes, uint64_t needed)
  {
    return offsets[0] != 0 && sizes[0] != 0 && sizes[0] >= needed;
  }
}

#endif /* _FILEBOUNDS_H_ */
