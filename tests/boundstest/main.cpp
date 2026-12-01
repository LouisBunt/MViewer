// Tests for the bounds arithmetic of the file readers (engine/Source/games/wow/FileBounds.h).
//
// A model, a texture or a chunked file names its own tables: so many entries, starting at
// that byte. The readers used to take those numbers on trust, and a wrong one was a copy from
// beyond the buffer, a write past it, or a walk through a chunk list that never ended. Texture,
// CASCFile and WoWModel now put the tables they copy or walk through the functions tested
// here before they touch the bytes, and give the file up as corrupted when one fails.
//
// What is proven: a table that fits is accepted up to the very last byte, one that is a single
// byte too long is not, and no count or offset -- however large -- can wrap the arithmetic
// round into "fits". The readers themselves need the engine and a graphics context; these
// functions are all the arithmetic they do.
//
// No game data: every header below is made up by hand.
//
//   boundstest
//
// Exit code = number of failing checks, so a plain shell/CI check works.
#include <cstddef>
#include <cstdint>
#include <cstdio>

#include "FileBounds.h"

namespace {

int failures = 0;

#define CHECK(cond)                                                              \
  do {                                                                           \
    if (!(cond)) {                                                               \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                \
      failures++;                                                                \
    }                                                                            \
  } while (0)

const uint64_t U32 = 0xFFFFFFFFull;
const uint64_t U64 = 0xFFFFFFFFFFFFFFFFull;

// The plain cases: a table in the middle, at the very end, and one element too many.
void testFits()
{
  // 10 vertices of 48 bytes at byte 312 need a file of 792 bytes.
  CHECK(inRange(312, 10, 48, 1000));
  CHECK(inRange(312, 10, 48, 792));      // ends on the last byte of the file
  CHECK(!inRange(312, 10, 48, 791));     // one byte short
  CHECK(!inRange(312, 11, 48, 792));     // one element too many
  CHECK(!inRange(313, 10, 48, 792));     // the same table one byte later

  // A table that is the whole file, and single bytes at both ends.
  CHECK(inRange(0, 792, 1, 792));
  CHECK(!inRange(0, 793, 1, 792));
  CHECK(inRange(791, 1, 1, 792));
  CHECK(!inRange(792, 1, 1, 792));       // the byte after the last one

  // An element larger than the file, and one larger than what is left of it.
  CHECK(!inRange(0, 1, 793, 792));
  CHECK(inRange(0, 1, 792, 792));
  CHECK(!inRange(700, 1, 100, 792));

  // The offset itself beyond the file, with any count.
  CHECK(!inRange(793, 1, 1, 792));
  CHECK(!inRange(5000, 1, 4, 792));

  // An empty file holds nothing.
  CHECK(!inRange(0, 1, 1, 0));
}

// A table without elements reads nothing, wherever its offset points: the offset of a table
// a model does not have promises nothing, and must not get the model rejected.
void testEmpty()
{
  CHECK(inRange(0, 0, 48, 792));
  CHECK(inRange(792, 0, 48, 792));
  CHECK(inRange(793, 0, 48, 792));
  CHECK(inRange(U32, 0, 48, 792));
  CHECK(inRange(U64, 0, 48, 0));
  // No element size, no bytes either.
  CHECK(inRange(100, 5, 0, 792));
}

// The numbers a broken or hostile file sets: each of these fits if the sum or the product is
// allowed to wrap, in 32 bits or in 64.
void testWrapAround()
{
  // 32 bits: 0xFFFFFFF0 + 0x20 is 0x10 again.
  CHECK(!inRange(0xFFFFFFF0ull, 0x20, 1, 0x100));
  // 32 bits: 0x10000000 entries of 16 bytes come to 0 bytes.
  CHECK(!inRange(64, 0x10000000ull, 16, 1000));
  // 32 bits: 0x55555556 * 48 is 0x1000000020, which a 32-bit product cuts to 0x20.
  CHECK(!inRange(312, 0x55555556ull, 48, 1000));
  // Count and offset both at the top of 32 bits.
  CHECK(!inRange(U32, U32, 48, 1000));
  CHECK(!inRange(U32, U32, U32, U32));

  // 64 bits: the product wraps to zero, to a small number, to exactly what is left.
  CHECK(!inRange(0, 0x8000000000000000ull, 2, 1000));
  CHECK(!inRange(0, 0x4000000000000001ull, 4, 1000));       // wraps to 4
  CHECK(!inRange(100, 0x2000000000000000ull, 8, 1000));     // wraps to 0
  CHECK(!inRange(0, U64, U64, 1000));                       // wraps to 1
  CHECK(!inRange(0, U64, 2, U64));                          // wraps to 2^64 - 2
  // 64 bits: the sum wraps.
  CHECK(!inRange(U64, 1, 1, 1000));
  CHECK(!inRange(U64 - 3, 8, 1, 1000));
  CHECK(!inRange(U64, 2, 1, U64));                          // offset at the end, two bytes on

  // The largest things that do fit.
  CHECK(inRange(0, U64, 1, U64));
  CHECK(inRange(U64 - 1, 1, 1, U64));
  CHECK(inRange(0, 1, U64, U64));
  CHECK(inRange(0, U32, U32, U64));                         // (2^32 - 1)^2 < 2^64
}

// The two questions CASCFile asks while it walks a chunk list: is there room for the next
// eight-byte chunk header, and does the chunk lie inside the file.
void testChunkWalk()
{
  const uint64_t fileSize = 64;
  const uint64_t headerBytes = 8;

  // A header that ends on the last byte, and ones the file ends inside of.
  CHECK(inRange(56, 1, headerBytes, fileSize));
  CHECK(!inRange(57, 1, headerBytes, fileSize));
  CHECK(!inRange(63, 1, headerBytes, fileSize));

  // The chunk after the header at 0: up to 56 bytes are there.
  CHECK(inRange(8, 56, 1, fileSize));
  CHECK(!inRange(8, 57, 1, fileSize));
  // A chunk of no bytes at the very end is a chunk (the walk then stops: offset == size).
  CHECK(inRange(64, 0, 1, fileSize));
  // The size that used to send the 32-bit offset back to where it had started: 8 + 0xFFFFFFF8.
  CHECK(!inRange(8, 0xFFFFFFF8ull, 1, fileSize));
  CHECK(!inRange(8, U32, 1, fileSize));
}

// The 312-byte model header of a chunked M2 is read out of its MD21 chunk, so it has to be
// held against that chunk and not against the file. The case that slipped through: a file of
// SFID (8 + 300 bytes) followed by a last MD21 chunk of 8 bytes. 324 bytes are enough for a
// header, the chunk is not, and the copy ran 304 bytes past the end of the buffer.
void testModelHeaderInChunk()
{
  const uint64_t headerBytes = 312;           // sizeof(ModelHeader)
  const uint64_t fileSize = 8 + 300 + 8 + 8;  // SFID header + data, MD21 header + data
  const uint64_t md21Size = 8;

  CHECK(inRange(0, 1, headerBytes, fileSize));    // what the old whole-file check saw
  CHECK(!inRange(0, 1, headerBytes, md21Size));   // what initCommon now asks of the chunk
  CHECK(!inRange(0, 1, headerBytes, 311));
  CHECK(inRange(0, 1, headerBytes, 312));         // a chunk holding just the header is fine
  CHECK(!inRange(0, 1, headerBytes, 0));          // an empty MD21
}

// A BLP header's sides.
void testTextureSides()
{
  CHECK(!blpbounds::sideOk(0));
  CHECK(blpbounds::sideOk(1));
  CHECK(blpbounds::sideOk(4096));
  CHECK(blpbounds::sideOk(blpbounds::MAX_SIDE));
  CHECK(!blpbounds::sideOk(blpbounds::MAX_SIDE + 1));
  CHECK(!blpbounds::sideOk(0x80000000u));
  CHECK(!blpbounds::sideOk(0xFFFFFFFFu));
  // What the limit is for: four bytes per pixel of the largest texture still fit 32 bits.
  CHECK(uint64_t(blpbounds::MAX_SIDE) * blpbounds::MAX_SIDE * 4 <= U32);
}

// The level table of a BLP: sixteen offsets, sixteen sizes, the list ending at the first
// level left empty.
void testTextureLevels()
{
  const uint64_t fileSize = 2000;

  // A 16 x 16 DXT1 texture with all its levels: 128, 32, 8, 8, 8 bytes after the 1172 bytes
  // of header and palette.
  {
    const uint32_t offsets[16] = { 1172, 1300, 1332, 1340, 1348 };
    const uint32_t sizes[16] = { 128, 32, 8, 8, 8 };
    uint32_t largest = 7;
    CHECK(blpbounds::levelsInFile(offsets, sizes, 16, fileSize, &largest));
    CHECK(largest == 128);
    // The output is optional.
    CHECK(blpbounds::levelsInFile(offsets, sizes, 16, fileSize, nullptr));
    // The file may end with the last level.
    CHECK(blpbounds::levelsInFile(offsets, sizes, 16, 1356, &largest));
    CHECK(!blpbounds::levelsInFile(offsets, sizes, 16, 1355, &largest));
  }

  // The overflow this was written for: the buffer used to be sized by the first level and
  // filled with each of the others. A later level may be the larger one; the caller has to
  // be told so.
  {
    const uint32_t offsets[16] = { 1172, 1180 };
    const uint32_t sizes[16] = { 8, 800 };
    uint32_t largest = 0;
    CHECK(blpbounds::levelsInFile(offsets, sizes, 16, fileSize, &largest));
    CHECK(largest == 800);
    // A texture without mipmaps reads the first level only, and only that one counts.
    CHECK(blpbounds::levelsInFile(offsets, sizes, 1, fileSize, &largest));
    CHECK(largest == 8);
  }

  // A level outside the file: by its size, by its offset, and by the 32-bit sum of both.
  {
    const uint32_t offsets[16] = { 1172, 1300 };
    uint32_t largest = 0;
    const uint32_t tooLong[16] = { 128, 701 };
    CHECK(!blpbounds::levelsInFile(offsets, tooLong, 16, fileSize, &largest));
    const uint32_t exact[16] = { 128, 700 };
    CHECK(blpbounds::levelsInFile(offsets, exact, 16, fileSize, &largest));
    CHECK(largest == 700);

    const uint32_t beyond[16] = { 1172, 2001 };
    const uint32_t oneByte[16] = { 128, 1 };
    CHECK(!blpbounds::levelsInFile(beyond, oneByte, 16, fileSize, &largest));

    const uint32_t high[16] = { 1172, 0xFFFFFF00u };
    const uint32_t wraps[16] = { 128, 0x200 };            // 0xFFFFFF00 + 0x200 = 0x100 in 32 bits
    CHECK(!blpbounds::levelsInFile(high, wraps, 16, fileSize, &largest));

    const uint32_t giant[16] = { 0x7FFFFFFFu };
    CHECK(!blpbounds::levelsInFile(offsets, giant, 16, fileSize, &largest));
    const uint32_t negative[16] = { 0xFFFFFFFFu };        // -1 where the sizes were signed
    CHECK(!blpbounds::levelsInFile(offsets, negative, 16, fileSize, &largest));
  }

  // The list ends at the first empty level; what stands behind it is never read, so it is
  // not held against the file either.
  {
    const uint32_t offsets[16] = { 1172, 0, 0xFFFFFFF0u };
    const uint32_t sizes[16] = { 128, 0, 0xFFFFFFF0u };
    uint32_t largest = 0;
    CHECK(blpbounds::levelsInFile(offsets, sizes, 16, fileSize, &largest));
    CHECK(largest == 128);

    const uint32_t noOffset[16] = { 1172, 0, 1300 };
    const uint32_t sizeOnly[16] = { 128, 0xFFFFFFFFu, 32 };
    CHECK(blpbounds::levelsInFile(noOffset, sizeOnly, 16, fileSize, &largest));
    CHECK(largest == 128);
  }

  // No level at all: nothing to read, nothing wrong.
  {
    const uint32_t none[16] = { 0 };
    uint32_t largest = 9;
    CHECK(blpbounds::levelsInFile(none, none, 16, fileSize, &largest));
    CHECK(largest == 0);
  }

  // All sixteen levels present, and a caller that asks for more than there are.
  {
    uint32_t offsets[16], sizes[16];
    for (uint32_t i = 0; i < 16; i++)
    {
      offsets[i] = 1172 + i * 8;
      sizes[i] = 8;
    }
    uint32_t largest = 0;
    CHECK(blpbounds::levelsInFile(offsets, sizes, 16, fileSize, &largest));
    CHECK(blpbounds::levelsInFile(offsets, sizes, 99, fileSize, &largest));
    CHECK(largest == 8);
    sizes[15] = 2000;
    CHECK(!blpbounds::levelsInFile(offsets, sizes, 16, fileSize, &largest));
    CHECK(!blpbounds::levelsInFile(offsets, sizes, 99, fileSize, &largest));
    CHECK(blpbounds::levelsInFile(offsets, sizes, 15, fileSize, &largest));
  }
}

// How many bytes a level is read as. The level buffer is sized by these, so each has to be at
// least what the loader's loops consume.
void testTextureBytes()
{
  // DXT: 8 or 16 bytes for every 4 x 4 block, begun or full.
  CHECK(blpbounds::dxtBytes(1, 1, 8) == 8);
  CHECK(blpbounds::dxtBytes(4, 4, 8) == 8);
  CHECK(blpbounds::dxtBytes(5, 4, 8) == 16);
  CHECK(blpbounds::dxtBytes(5, 5, 16) == 64);
  CHECK(blpbounds::dxtBytes(16, 16, 8) == 128);
  CHECK(blpbounds::dxtBytes(256, 128, 16) == 32768);
  CHECK(blpbounds::dxtBytes(1024, 512, 8) == 262144);
  // The largest texture let through: 4096 x 4096 blocks of 16 bytes, beyond a 32-bit int's
  // positive half but not wrapped.
  CHECK(blpbounds::dxtBytes(blpbounds::MAX_SIDE, blpbounds::MAX_SIDE, 16) == 268435456ull);
  // The product is taken in 64 bits: in 32, sides like these come to no bytes at all.
  CHECK(blpbounds::dxtBytes(0x10000u, 0x10000u, 16) == 0x100000000ull);
  CHECK(blpbounds::dxtBytes(0xFFFFFFFFu, 0xFFFFFFFFu, 8) == 0x8000000000000000ull);

  // Palettised: one index per pixel, then alpha at 8, 4 or 1 bit per pixel, or none.
  CHECK(blpbounds::palettedBytes(4, 4, 0) == 16);
  CHECK(blpbounds::palettedBytes(4, 4, 8) == 32);
  CHECK(blpbounds::palettedBytes(4, 4, 4) == 24);
  CHECK(blpbounds::palettedBytes(4, 4, 1) == 18);
  // Odd pixel counts: the last, partly used alpha byte is read too.
  CHECK(blpbounds::palettedBytes(3, 3, 4) == 9 + 5);
  CHECK(blpbounds::palettedBytes(3, 3, 1) == 9 + 2);
  CHECK(blpbounds::palettedBytes(1, 1, 1) == 2);
  CHECK(blpbounds::palettedBytes(1, 1, 4) == 2);
  // A depth the loader has no branch for reads no alpha.
  CHECK(blpbounds::palettedBytes(4, 4, 2) == 16);
  CHECK(blpbounds::palettedBytes(4, 4, -1) == 16);
  CHECK(blpbounds::palettedBytes(blpbounds::MAX_SIDE, blpbounds::MAX_SIDE, 8) == 536870912ull);

  // Every smaller level needs no more than the first: the one buffer sized for level 0 holds
  // them all. Halve the way the loader does, a side of 0 counting as 1.
  uint32_t w = 300, h = 20;
  uint64_t dxtBefore = blpbounds::dxtBytes(w, h, 16);
  uint64_t palBefore = blpbounds::palettedBytes(w, h, 1);
  for (int level = 1; level < 16; level++)
  {
    w >>= 1;
    h >>= 1;
    if (w == 0) w = 1;
    if (h == 0) h = 1;
    CHECK(blpbounds::dxtBytes(w, h, 16) <= dxtBefore);
    CHECK(blpbounds::palettedBytes(w, h, 1) <= palBefore);
    dxtBefore = blpbounds::dxtBytes(w, h, 16);
    palBefore = blpbounds::palettedBytes(w, h, 1);
  }
  CHECK(dxtBefore == 16);
  CHECK(palBefore == 2);
}

// The first level against the sides of the header. The loader sizes its buffers by width and
// height alone, so a header may claim no more pixels than its first level has bytes for.
void testTextureFirstLevel()
{
  // The file this was written for: 1176 bytes, palettised, 16384 x 16384, a first level of
  // four bytes. It used to be given more than a gigabyte of buffers.
  {
    const uint32_t offsets[16] = { 1172 };
    const uint32_t sizes[16] = { 4 };
    CHECK(!blpbounds::firstLevelHolds(offsets, sizes, blpbounds::palettedBytes(16384, 16384, 0)));
    CHECK(!blpbounds::firstLevelHolds(offsets, sizes, blpbounds::dxtBytes(16384, 16384, 8)));
    // Four bytes are enough for 2 x 2 indices, and not for 2 x 3.
    CHECK(blpbounds::firstLevelHolds(offsets, sizes, blpbounds::palettedBytes(2, 2, 0)));
    CHECK(!blpbounds::firstLevelHolds(offsets, sizes, blpbounds::palettedBytes(2, 3, 0)));
    // And for no DXT block at all: the smallest is 8 bytes.
    CHECK(!blpbounds::firstLevelHolds(offsets, sizes, blpbounds::dxtBytes(1, 1, 8)));
  }

  // A 16 x 16 DXT texture is 16 blocks: 128 bytes at 8 a block, 256 at 16. The rule asks for
  // the smaller, so that the loader's guess at the block size cannot reject a good file.
  {
    const uint32_t offsets[16] = { 1172 };
    const uint64_t needed = blpbounds::dxtBytes(16, 16, 8);
    CHECK(needed == 128);
    const uint32_t dxt1[16] = { 128 };
    const uint32_t dxt5[16] = { 256 };
    const uint32_t oneShort[16] = { 127 };
    CHECK(blpbounds::firstLevelHolds(offsets, dxt1, needed));
    CHECK(blpbounds::firstLevelHolds(offsets, dxt5, needed));
    CHECK(!blpbounds::firstLevelHolds(offsets, oneShort, needed));
  }

  // Sides that are no multiple of four count their begun blocks: 5 x 5 is 2 x 2 blocks.
  {
    const uint32_t offsets[16] = { 148 };
    const uint32_t exact[16] = { 32 };
    const uint32_t oneShort[16] = { 31 };
    CHECK(blpbounds::firstLevelHolds(offsets, exact, blpbounds::dxtBytes(5, 5, 8)));
    CHECK(!blpbounds::firstLevelHolds(offsets, oneShort, blpbounds::dxtBytes(5, 5, 8)));
  }

  // Palettised with alpha: the level is longer than its indices, which is all that is asked.
  {
    const uint32_t offsets[16] = { 1172 };
    const uint32_t withAlpha[16] = { 32 };       // 4 x 4 indices and 16 alpha bytes
    const uint32_t indicesOnly[16] = { 16 };
    const uint32_t oneShort[16] = { 15 };
    CHECK(blpbounds::firstLevelHolds(offsets, withAlpha, blpbounds::palettedBytes(4, 4, 0)));
    CHECK(blpbounds::firstLevelHolds(offsets, indicesOnly, blpbounds::palettedBytes(4, 4, 0)));
    CHECK(!blpbounds::firstLevelHolds(offsets, oneShort, blpbounds::palettedBytes(4, 4, 0)));
  }

  // A first level that is not there: no offset, or no bytes. The loader would read nothing
  // and still size its buffers.
  {
    const uint32_t noOffset[16] = { 0, 1300 };
    const uint32_t noSize[16] = { 0, 32 };
    const uint32_t offsets[16] = { 1172, 1300 };
    const uint32_t sizes[16] = { 128, 32 };
    CHECK(!blpbounds::firstLevelHolds(noOffset, sizes, 128));
    CHECK(!blpbounds::firstLevelHolds(offsets, noSize, 128));
    CHECK(!blpbounds::firstLevelHolds(offsets, noSize, 0));
    CHECK(blpbounds::firstLevelHolds(offsets, sizes, 128));
  }

  // The comparison is made in 64 bits: sides of 65536 need 2^32 bytes at one a pixel, more
  // than any 32-bit level size, and in 32 bits that need would have come to 0.
  {
    const uint32_t offsets[16] = { 1172 };
    const uint32_t most[16] = { 0xFFFFFFFFu };
    CHECK(!blpbounds::firstLevelHolds(offsets, most, blpbounds::palettedBytes(0x10000u, 0x10000u, 0)));
    CHECK(blpbounds::firstLevelHolds(offsets, most, U32));
  }

  // What the rule buys: the largest side let through needs a first level, and so a file, of
  // 128 MiB (DXT) or 256 MiB (palettised) before a buffer of that order is made.
  CHECK(blpbounds::dxtBytes(blpbounds::MAX_SIDE, blpbounds::MAX_SIDE, 8) == 134217728ull);
  CHECK(blpbounds::palettedBytes(blpbounds::MAX_SIDE, blpbounds::MAX_SIDE, 0) == 268435456ull);
}

// The fixed sizes the texture loader checks first: a header of 148 bytes, then the palette.
void testTextureHeader()
{
  CHECK(blpbounds::HEADER_BYTES == 4 + 4 + 4 + 4 + 4 + 16 * 4 + 16 * 4);
  CHECK(blpbounds::PALETTE_BYTES == 256 * 4);
  CHECK(blpbounds::LEVELS == 16);
  CHECK(!inRange(0, 1, blpbounds::HEADER_BYTES, 147));
  CHECK(inRange(0, 1, blpbounds::HEADER_BYTES, 148));
  CHECK(!inRange(blpbounds::HEADER_BYTES, 1, blpbounds::PALETTE_BYTES, 1171));
  CHECK(inRange(blpbounds::HEADER_BYTES, 1, blpbounds::PALETTE_BYTES, 1172));
}

} // namespace

int main()
{
  testFits();
  testEmpty();
  testWrapAround();
  testChunkWalk();
  testModelHeaderInChunk();
  testTextureSides();
  testTextureLevels();
  testTextureBytes();
  testTextureFirstLevel();
  testTextureHeader();

  if (failures == 0)
    std::printf("boundstest: all checks passed\n");
  else
    std::printf("boundstest: %d check(s) FAILED\n", failures);
  return failures;
}
