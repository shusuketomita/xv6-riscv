// include for the definition of PGSIZE
#include "riscv.h"

// 最小単位は 4KB ページ（PGSIZE）
#define MIN_ORDER   0                     // 4KB
#define MAX_ORDER   9                     // 4KB << 9 = 2MB まで扱う例
#define BLOCK_SIZE(order)   (PGSIZE << (order))

struct run {
  struct run *next;
};
