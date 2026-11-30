#ifndef RACEMASK_H
#define RACEMASK_H

// The race masks in the game's tables (ChrCustomizationReq.RaceMasks, ItemSparse.AllowableRaces).
//
// A mask has 64 bits. The tables keep it as two 32-bit numbers, the low half first.
//
// The bit of a race is not its id. The game names it in ChrRaces.PlayableRaceBit: id - 1 for
// the races up to the Kul Tiran (32), and after that the bits the creature-only races 12..21
// would have had -- 11 Dark Iron dwarf (id 34), 12 Vulpera (35), 13 Mag'har (36),
// 14 Mechagnome (37), 15 Dracthyr of the Horde (70), 16 Dracthyr of the Alliance (52),
// 17 and 18 Earthen (84, 85), 19 and 20 Haranir (91, 86). The upper half is kept for races to
// come; in build 12.1.5 two placeholder races hold bits 32 and 33. A race that players cannot
// be has -1 there and cannot be named by a mask at all.
//
// No engine types and no Qt in here, so that tests/wdctest can check it.

#include <cstdint>

namespace wow
{
  const int RACE_BIT_NONE = -1;                                  // ChrRaces.PlayableRaceBit of a creature-only race
  const std::uint64_t RACE_MASK_ALL = ~static_cast<std::uint64_t>(0);

  // Whether a mask lets a race through, given that race's ChrRaces.PlayableRaceBit.
  //
  // An empty mask and a full one both mean that the race does not matter: the game writes
  // "any race" either way, and a full mask must also let a race through that has no bit.
  // Any other mask lists the races it is for.
  inline bool raceMaskAllows(std::uint64_t mask, int raceBit)
  {
    if (mask == 0 || mask == RACE_MASK_ALL)
      return true;
    if (raceBit < 0 || raceBit > 63)
      return false;
    return ((mask >> raceBit) & 1) != 0;
  }
}

#endif
