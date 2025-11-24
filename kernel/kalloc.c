// Physical memory allocator, for user processes,
// kernel stacks, page-table pages,
// and pipe buffers. Allocates whole 4096-byte pages.

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "riscv.h"
#include "defs.h"
#include "kalloc.h"

void freerange(void *pa_start, void *pa_end);

extern char end[]; // first address after kernel.
                   // defined by kernel.ld.

struct run {
  struct run *next;
};

struct {
  struct spinlock lock;

  // 各 order ごとの free list
  //
  // freelist[0] : 4KB ブロックのリスト
  // freelist[1] : 8KB ブロックのリスト
  // ...
  // freelist[9] : 2MB ブロックのリスト
  // freelistの各要素は、各ブロックのリストへの先頭アドレス
  struct run *freelist[MAX_ORDER + 1];

  // 管理対象メモリの先頭物理アドレス
  uint64 base;     // 例えば PGROUNDUP(end)

  // 管理している最小単位(4KB)の総ページ数
  uint64 npages;

  // 各pageがどのサイズのページとして割り当てられているのかを記録する。
  // 0~9までの値をとる。0が4KiB, 9が2MiB
  uint64 page_order[MAX_PAGES];
} kmem;

void
kinit()
{
  initlock(&kmem.lock, "kmem");
  freerange(end, (void*)PHYSTOP);
}

void
freerange(void *pa_start, void *pa_end)
{
  char *p;
  p = (char*)PGROUNDUP((uint64)pa_start);
  for(; p + PGSIZE <= (char*)pa_end; p += PGSIZE)
    kfree(p);
}

// Free the page of physical memory pointed at by pa,
// which normally should have been returned by a
// call to kalloc().  (The exception is when
// initializing the allocator; see kinit above.)
void
kfree(void *pa)
{
  struct run *r;

  if(((uint64)pa % PGSIZE) != 0 || (char*)pa < end || (uint64)pa >= PHYSTOP)
    panic("kfree");

  // Fill with junk to catch dangling refs.
  memset(pa, 1, PGSIZE);

  r = (struct run*)pa;

  acquire(&kmem.lock);
  r->next = kmem.freelist;
  kmem.freelist = r;
  release(&kmem.lock);
}

// Returns a pointer that the kernel can use.
// Returns 0 if the memory cannot be allocated.
void *
kalloc(int order)
{
  if (order < MIN_ORDER || order > MAX_ORDER){
     panic("invalid order for page allocation");
  }

  struct run *r = 0;
  int page_number;
  int order_requested = order;

  // 要求されたorder以上のサイズのpageを確保する。
  // 確保できる場合と確保できない場合の２パターンがありうる。
  // まずはそういうページをそもそも確保することのみを試みる。
  acquire(&kmem.lock);
  while(order<=MAX_ORDER){
    r = kmem.freelist[order];
    if(r){
      kmem.freelist[order] = r->next;
      break;
    }
    else{
      order++;
    }
}

  // pageの確保ができなかった場合には、ロックを解放してからrを返す。
  if(!r){
    release(&kmem.lock);
    return r;
  }

  // pageが確保できた場合
  else{

    // 要求よりも大きい（orderが上）のページしかなかったとき
    while(order > order_requested){
      // buddyを計算し、それをfreelist[order-1]に追加
      uint64 buddy = buddy_addr((uint64)r, order-1);
      struct run* tmp = (struct run*) buddy;
      tmp->next = kmem.freelist[order-1];
      kmem.freelist[order-1] = tmp;
      order--;
    }
    page_number = (((uint64)r-kmem.base)>>PGSHIFT);
    kmem.page_order[page_number] = order_requested;
    release(&kmem.lock);
    memset((char*)r, 0, PGSIZE<<order); // fill with junk
    return (void*)r;    
  }
}

// order サイズのブロックの buddy のアドレスを計算する
// addr はブロック先頭物理アドレス
static inline uint64
buddy_addr(uint64 addr, int order)
{
  uint64 block_size = PGSIZE << order;
  return addr ^ block_size;
}