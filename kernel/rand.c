#include "types.h"

// trap.c にある ticks を参照
extern uint ticks;

// [0, max) の範囲で 4KiB アラインされた値を返す。
// max < 4096 の場合は 0。
uint64
krand4k_lt(uint64 max)
{
  if (max < 4096)
    return 0;

  uint64 pages = max >> 12;   // max / 4096
  if (pages == 0)
    return 0;

  uint64 x = ticks;           // lockなしで読む

  return (x % pages) << 12;   // 4KiBアライン
}