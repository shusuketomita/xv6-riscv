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

  acquire(&kmem.lock);
  
  // 返却されてきたpaが、どのサイズのページとしてkallocされたかを調べる.
  // 安全のためページの中身を全て無効な値で埋める.
  int page_number = (((uint64)pa-kmem.base)>>PGSHIFT);
  int order = kmem.page_order[page_number];
  if(order==-1 || order < MIN_ORDER || order > MAX_ORDER){
    panic("memory management system is not working properly.");
  }
  kmem.page_order[page_number] = -1; // 念のため初期値を代入しておく.
  memset(pa, 1, PGSIZE<<order);

  // find the buddy for pa with current order
  uint64 buddy = buddy_addr((uint64)pa, order);
  struct run* tmp = kmem.freelist[order];
  struct run** head = &kmem.freelist[order];

  // paが返った時に行う基本的な処理はpaで行ったが、これ以降はpaは使わない。
  // rにpaを代入し、rを使用する。
  r = (struct run*)pa;
  while(order <= MAX_ORDER){

  // kmem.freelistの一番最後が0であることを前提にしている。
  // このwhileは今のorderでのpaのバディを探すコード。
  // 今のorderでのバディがいるかいないかわからない。
  while(tmp!=0){
    if((uint64)tmp==buddy){
      // buudyが見つかったので、一旦このバディを連結リストから除く。連結リストの繋ぎかえが必要

      // buddyが連結リストの先頭で発見される場合とそれ以外で処理を分ける必要がある
      if((*head)!=kmem.freelist[order]){
        // buddyは連結リストの先頭以外で発見
        (*head)->next = tmp->next; 
        break;
      }else{
        // buddyは連結リストの先頭にいる
        // 先頭からbuddyを除く
        kmem.freelist[order] = tmp->next;
      }
      
      
    }else{
      // tmpを一つ進める（kmem.freelist[order]の次を探す）
      struct run* tmp_next = tmp->next;
      *head = tmp;
      tmp = tmp_next;
    }
  }

  // バディが見つかっていれば、tmpに0以外の値（アドレス）が代入される。
  // 見つかっていないとリストの一番最後まで進みtmp = 0で更新されてからwhileを抜けてくるので、tmp = 0.
  // バディがいなかった場合（tmp=0） -> paをkmem.freelist[order]に登録
  if(!tmp){
    struct run* tmp2 = (struct run*) r;
    tmp2->next = kmem.freelist[order];
    kmem.freelist[order] = tmp2;
    // 登録まで完了したので、ループから抜ける
    break;
  }

  // バディがいた場合 -> orderを１つ挙げてもう一段階上のbuddyを探す。

  // バディがいるもののorderがすでに最大になっている場合には、rとバディで値が小さい方を最大のorderのfreelistへ登録
  if(order==MAX_ORDER){
    if((uint64)r > buddy){
      // buddyが下位側のアドレスなのでbuddyを登録
      struct run* tmp2 = kmem.freelist[order]->next;
      kmem.freelist[order] = (struct run*) buddy;
      ((struct run*) buddy)->next = tmp2;
    }else{
      // r（freeされたpa）が下位側なので、rを登録
      struct run* tmp2 = kmem.freelist[order]->next;
      kmem.freelist[order] = r;
      r->next = tmp2;
    }
    break;
  }

  // バディがいて、かつorderが最大に達していない場合には、さらに上を検索することになる
  // 外側のwhileをもう一周する。
  // struct run* r = (struct run*) paで初期されているが、buddyがいた場合にはrとbuddyでアドレスが小さい方でrを更新してから
  // 次のループへ移動する必要がある。
  if ((uint64)r > buddy)
    r = (struct run*) buddy;

  order++;
  uint64 buddy = buddy_addr((uint64)r, order); // 更新した後のrに対するbuddyを再度計算
  tmp = kmem.freelist[order]; // tmpも次のkmem.freelist[order]へと更新
  head = &kmem.freelist[order];
}
  // kmemを解放して終了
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