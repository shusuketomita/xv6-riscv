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

// order サイズのブロックの buddy のアドレスを計算する
// addr はブロック先頭物理アドレス
static inline uint64
buddy_addr(uint64 addr, int order)
{
  uint64 block_size = PGSIZE << order;
  return addr ^ block_size;
}

void
kinit()
{
  initlock(&kmem.lock, "kmem");
  acquire(&kmem.lock);
  kmem.base = PGROUNDUP((uint64) end);
  kmem.npages = ((uint64)PHYSTOP-(uint64)kmem.base) / PGSIZE;
  // kmem.freelistのMAX_ORDERよりも小さいものを0で初期化
  for (int i = 0; i<=MAX_ORDER; i++){
    kmem.freelist[i] = 0;
  }
  release(&kmem.lock);
  freerange((void*)kmem.base, (void*)PHYSTOP);
}

void
freerange(void *pa_start, void *pa_end)
{
  // kmem.page_orderの初期化
  acquire(&kmem.lock);
  for (int i=0; i < kmem.npages; i++){
    kmem.page_order[i] = -1;
  }

  // kmem.freelist[MAX_ORDER]を初期化していく
  char *p;
  p = (char*)PGROUNDUP((uint64)pa_start);
  uint64 block_size = BLOCK_SIZE(MAX_ORDER);
  for(; p + block_size <= (char*)pa_end; p += block_size){
    struct run* r = (struct run*) p;
    r->next = kmem.freelist[MAX_ORDER];
    kmem.freelist[MAX_ORDER] = r;
  }

  release(&kmem.lock);
}

// Free the page of physical memory pointed at by pa,
// which normally should have been returned by a
// call to kalloc().  (The exception is when
// initializing the allocator; see kinit above.)
void
kfree(void *pa)
{
  // paがおかしな値ではないかを確認する
  uint64 pa64 = (uint64) pa;
  if((pa64 % PGSIZE) != 0 || (char*)pa < end || (uint64)pa >= PHYSTOP)
    panic("kfree");

  acquire(&kmem.lock);
  
  // 最小のページサイズ4KiBでカウントした際のページ番号を計算する
  int page_number = (((uint64)pa-kmem.base)>>PGSHIFT);
  // ページ番号から、そのページをどのorderで前回kallocしたかを求める
  int order = kmem.page_order[page_number];
  // 求めたorderが変な値ではないか確認する
  if(order==-1 || order < MIN_ORDER || order > MAX_ORDER){
    panic("kfree");
  }
  // page_numberは今kfreeされて返却されてきたのでpage_orderは初期化しておく
  kmem.page_order[page_number] = -1; 
  // 返却されたメモリを初期化しておく
  memset(pa, 1, PGSIZE<<order);

  // 常にページの先頭アドレスを示す変数を作る。pa64で初期化。
  uint64 addr = pa64;

  while(order < MAX_ORDER){

    // buddyのアドレスを算出し、kmem が管理していない範囲の buddy ならマージ終了
    uint64 buddy = buddy_addr(addr, order);
    if (buddy < kmem.base ||
        buddy >= kmem.base + ((uint64)kmem.npages << PGSHIFT)) {
      break;
    }

    struct run** pp = &kmem.freelist[order];
    struct run* p = *pp;

    // orderのkmem.freelist[order]を探索しにいく。
    // pが今buudyを指していない場合には、ループの中に入って更新する
    while(p!=0){
      // pがbuddyでない場合には、while loopの次に進む。
      if((uint64)p != buddy){
        pp = &p->next;
        p = p->next;
      }
      // pがbuddyの場合には、while loopから抜ける。
      break;
    }

    // pが0の場合にはbuddyがいないので、orderをこれ以上大きくしてbuddyを探す必要はない。
    if(p==0){
      break;
    }

    // pが0でないので、buddyがいるということなので、次のloopに進む。
    // addrは常にページの先頭アドレス。addrとbuddyを合体させて１つのページにするので、addrとbuddyでアドレスを比較して値が小さい方をaddrとする。
    if(addr > buddy){
      addr = buddy;
    }
    order++;
  }  
  
  // while loopが最後まで回った場合でも、途中でbreakした場合でも各変数の状態は次のとおり。
  // orderは追加すべきページのorder, addrは追加すべきページのアドレス
  struct run* r = (struct run*) addr;
  r->next = kmem.freelist[order];
  kmem.freelist[order] = r;

  
  // kmemを解放して終了
  release(&kmem.lock);
}

// Returns a pointer that the kernel can use.
// Returns 0 if the memory cannot be allocated.
void *
kalloc_order(int order)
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

void *
kalloc(void)
{
  return kalloc_order(MIN_ORDER); // = 4KiB
}

