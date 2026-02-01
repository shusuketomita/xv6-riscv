#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"

struct cpu cpus[NCPU];

struct proc proc[NPROC];

struct proc *initproc;

struct spinlock pid_lock;
static int nextpid = 1;
static struct spinlock join_lock;
extern struct spinlock join_lock;  // proc.c内で static なら不要

void
pidinit(void)
{
  initlock(&pid_lock, "pid");
}

extern void forkret(void);
static void freeproc(struct proc *p);

extern char trampoline[]; // trampoline.S

// helps ensure that wakeups of wait()ing
// parents are not lost. helps obey the
// memory model when using p->parent.
// must be acquired before any p->lock.
struct spinlock wait_lock;

// Allocate a page for each process's kernel stack.
// Map it high in memory, followed by an invalid
// guard page.
void
proc_mapstacks(pagetable_t kpgtbl)
{
  struct proc *p;
  
  for(p = proc; p < &proc[NPROC]; p++) {
    char *pa = kalloc();
    if(pa == 0)
      panic("kalloc");
    uint64 va = KSTACK((int) (p - proc));
    kvmmap(kpgtbl, va, (uint64)pa, PGSIZE, PTE_R | PTE_W);
  }
}

// kernel/proc.c

#define NGROUP 64   // 好きな上限。NPROCより小さくてもOK

struct {
  struct spinlock lock;
  struct pgroup grp[NGROUP];
} gtable;

void
gtableinit(void)
{
  initlock(&gtable.lock, "gtable");
  for(int i = 0; i < NGROUP; i++){
    memset(&gtable.grp[i], 0, sizeof(gtable.grp[i]));
    initlock(&gtable.grp[i].lock, "pgroup");
    gtable.grp[i].state = GRP_UNUSED;
  }
}

static int
allocpid(void)
{
  int pid;
  acquire(&pid_lock);
  pid = nextpid++;
  release(&pid_lock);
  return pid;
}

// 必須: initproc を作る前に呼ぶようにする
// main.c で procinit() と同様に呼ぶのが簡単
static struct pgroup*
allocgrp(void)
{
  acquire(&gtable.lock);
  for(int i = 0; i < NGROUP; i++){
    if(gtable.grp[i].state == GRP_UNUSED){
      struct pgroup *g = &gtable.grp[i];
      // いったん gtable.lock を持ったまま最低限初期化してもOKだが、
      // 分かりやすくここで全部やる
      acquire(&g->lock);
      g->pid = allocpid();       // 内部で gtable.lock を取るなら順序注意。簡単には別関数化推奨。
      g->parent = 0;
      g->state = GRP_ALIVE;
      g->xstate = 0;
      g->pagetable = 0;
      g->sz = 0;
      memset(g->ofile, 0, sizeof(g->ofile));
      g->cwd = 0;
      g->nthreads = 0;
      g->refcnt = 1;
      g->uid = 0;
      g->euid = 0;
      release(&g->lock);

      release(&gtable.lock);
      return g;
    }
  }
  release(&gtable.lock);
  return 0;
}

// grp資源（pagetable/ofile/cwd）を解放して GRP_UNUSED に戻す
static void
freegrp(struct pgroup *g)
{
  // 呼び出し側で「子がZOMBIEで、子のprocが回収済み」を保証する想定
  acquire(&g->lock);

  if(g->pagetable){
    proc_freepagetable(g->pagetable, g->sz);
    g->pagetable = 0;
  }
  for(int i = 0; i < NOFILE; i++){
    if(g->ofile[i]){
      fileclose(g->ofile[i]);
      g->ofile[i] = 0;
    }
  }
  if(g->cwd){
    iput(g->cwd);
    g->cwd = 0;
  }

  g->pid = 0;
  g->parent = 0;
  g->xstate = 0;
  g->sz = 0;
  g->nthreads = 0;
  g->refcnt = 0;
  g->state = GRP_UNUSED;

  release(&g->lock);
}

// initialize the proc table.
void
procinit(void)
{
  struct proc *p;
  
  initlock(&pid_lock, "nextpid");
  initlock(&wait_lock, "wait_lock");
  for(p = proc; p < &proc[NPROC]; p++) {
      initlock(&p->lock, "proc");
      p->state = UNUSED;
      p->kstack = KSTACK((int) (p - proc));
  }
  initlock(&join_lock, "join");
}

// Must be called with interrupts disabled,
// to prevent race with process being moved
// to a different CPU.
int
cpuid()
{
  int id = r_tp();
  return id;
}

// Return this CPU's cpu struct.
// Interrupts must be disabled.
struct cpu*
mycpu(void)
{
  int id = cpuid();
  struct cpu *c = &cpus[id];
  return c;
}

// Return the current struct proc *, or zero if none.
struct proc*
myproc(void)
{
  push_off();
  struct cpu *c = mycpu();
  struct proc *p = c->proc;
  pop_off();
  return p;
}



// Look in the process table for an UNUSED proc.
// If found, initialize state required to run in the kernel,
// and return with p->lock held.
// If there are no free procs, or a memory allocation fails, return 0.
static struct proc*
allocproc(void)
{
  struct proc *p;

  for(p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if(p->state == UNUSED) {
      goto found;
    } else {
      release(&p->lock);
    }
  }
  return 0;

found:
  // ★案2: allocproc では grp を作らない/触らない
  p->grp = 0;

  // スレッド固有の初期化
  p->tid = 0;
  p->tstatus = 0;
  p->joined = 0;

  p->state = USED;

  // Allocate a trapframe page.
  if((p->trapframe = (struct trapframe *)kalloc()) == 0){
    // freeproc(p) が p->grp を触るなら注意。ここでは最小で戻す。
    p->state = UNUSED;
    release(&p->lock);
    return 0;
  }

  // ★案2: user pagetable は grp 側で作るので、ここでは作らない
  // p->grp->pagetable = proc_pagetable(p);  // ←消す

  // Set up new context to start executing at forkret
  memset(&p->context, 0, sizeof(p->context));
  p->context.ra = (uint64)forkret;
  p->context.sp = p->kstack + PGSIZE;

  // p->lock は保持したまま返す（元仕様通り）
  return p;
}

// free a proc structure and the data hanging from it,
// including user pages.
// p->lock must be held.
// free a proc structure and the data hanging from it.
// p->lock must be held.
static void
freeproc(struct proc *p)
{
  if(p->trapframe)
    kfree((void*)p->trapframe);
  p->trapframe = 0;

  // ★案2: grpはここで解放しない
  p->grp = 0;

  p->chan = 0;
  p->killed = 0;
  p->tid = 0;
  p->tstatus = 0;
  p->joined = 0;

  p->state = UNUSED;
}

// Create a user page table for a given process, with no user memory,
// but with trampoline and trapframe pages.
pagetable_t
proc_pagetable(struct proc *p)
{
  pagetable_t pagetable;

  pagetable = uvmcreate();
  if(pagetable == 0)
    return 0;

  if(mappages(pagetable, TRAMPOLINE, PGSIZE,
              (uint64)trampoline, PTE_R | PTE_X) < 0){
    uvmfree(pagetable, 0);
    return 0;
  }

  // ★初期スレッドは tfva=TRAPFRAME とする（スレッド生成時は別VAを割り当てる）
  p->tfva = TRAPFRAME;

  if(mappages(pagetable, p->tfva, PGSIZE,
              (uint64)(p->trapframe), PTE_R | PTE_W) < 0){
    uvmunmap(pagetable, TRAMPOLINE, 1, 0);
    uvmfree(pagetable, 0);
    return 0;
  }

  return pagetable;
}

// Free a process's page table, and free the
// physical memory it refers to.
void
proc_freepagetable(pagetable_t pagetable, uint64 sz)
{
  uvmunmap(pagetable, TRAMPOLINE, 1, 0);
  uvmunmap(pagetable, TRAPFRAME, 1, 0);
  uvmfree(pagetable, sz);
}

// a user program that calls exec("/init")
// assembled from ../user/initcode.S
// od -t xC ../user/initcode
uchar initcode[] = {
  0x17, 0x05, 0x00, 0x00, 0x13, 0x05, 0x45, 0x02,
  0x97, 0x05, 0x00, 0x00, 0x93, 0x85, 0x35, 0x02,
  0x93, 0x08, 0x70, 0x00, 0x73, 0x00, 0x00, 0x00,
  0x93, 0x08, 0x20, 0x00, 0x73, 0x00, 0x00, 0x00,
  0xef, 0xf0, 0x9f, 0xff, 0x2f, 0x69, 0x6e, 0x69,
  0x74, 0x00, 0x00, 0x24, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00
};

// Set up first user process.
// Set up first user process.
void
userinit(void)
{
  struct proc *p;

  p = allocproc();
  if(p == 0)
    panic("userinit: allocproc");

  // grp を作って p に紐付ける
  struct pgroup *g = allocgrp();
  if(g == 0)
    panic("userinit: allocgrp");

  // p->lock は allocproc が保持したまま返す流儀
  p->grp = g;

  // ユーザページテーブル作成（grp側に持たせる）
  g->pagetable = proc_pagetable(p);
  if(g->pagetable == 0)
    panic("userinit: proc_pagetable");

  // grp初期化（必要最小）
  acquire(&g->lock);
  g->sz = 0;
  g->parent = 0;
  g->state = GRP_ALIVE;
  g->xstate = 0;
  g->nthreads = 1;
  g->refcnt = 1;

  // ★tid採番（grp内で一意）
  g->nexttid = 1;        // 次に割り当てるtid
  g->tfmask |= (1 << 0); // slot0(TRAPFRAME) 使用中

  release(&g->lock);

  // ★最初のスレッドは tid=0（これが重要）
  p->tid = 0;

  // cwd
  g->cwd = namei("/");

  // load initcode into the user page table
  uvmfirst(g->pagetable, initcode, sizeof(initcode));
  acquire(&g->lock);
  g->sz = PGSIZE;
  release(&g->lock);

  // prepare for the first "return" to user space
  p->trapframe->epc = 0;
  p->trapframe->sp = PGSIZE;

  // commit
  p->state = RUNNABLE;
  initproc = p;

  release(&p->lock);
}

// Grow or shrink user memory by n bytes.
int
growproc(int n)
{
  uint64 sz;
  struct proc *p = myproc();

  sz = p->grp->sz;
  if(n > 0){
    if(sz + n > TRAPFRAME)
      return -1;
    if((sz = uvmalloc(p->grp->pagetable, sz, sz + n, PTE_W)) == 0)
      return -1;
  } else if(n < 0){
    sz = uvmdealloc(p->grp->pagetable, sz, sz + n);
  }
  p->grp->sz = sz;
  return 0;
}

int
fork(void)
{
  int i, pid;
  struct proc *p = myproc();
  struct pgroup *pg = p->grp;

  // 子grpを作る
  struct pgroup *cg = allocgrp();
  if(cg == 0)
    return -1;

  // 子スレッド（proc）を1本作る
  struct proc *np = allocproc();
  if(np == 0){
    freegrp(cg);
    return -1;
  }
  // ここから np->lock held

  // 子のgrpを設定
  np->grp = cg;

  // 子grpのpagetableを作る
  cg->pagetable = proc_pagetable(np);
  if(cg->pagetable == 0){
    release(&np->lock);
    freegrp(cg);
    return -1;
  }

  // 親のアドレス空間をコピー
  acquire(&pg->lock);
  uint64 psz = pg->sz;
  pagetable_t ppt = pg->pagetable;
  release(&pg->lock);

  if(uvmcopy(ppt, cg->pagetable, psz) < 0){
    // 子のpagetable等を解放
    proc_freepagetable(cg->pagetable, 0 /*暫定*/);
    cg->pagetable = 0;
    release(&np->lock);
    freegrp(cg);
    return -1;
  }

  // 子grpの基本情報
  acquire(&cg->lock);
  cg->sz = psz;
  cg->parent = pg;
  cg->state = GRP_ALIVE;
  cg->xstate = 0;
  cg->nthreads = 1;
  cg->refcnt = 1;
  cg->uid = pg->uid;
  cg->euid = pg->euid;

  // ★tid採番（grp内で一意）
  cg->nexttid = 1;
  cg->tfmask |= (1 << 0);   // slot0(TRAPFRAME) 使用中

  release(&cg->lock);

  // trapframeコピー（子は戻り値0）
  *(np->trapframe) = *(p->trapframe);
  np->trapframe->a0 = 0;

  // ★子の最初のスレッドは tid=0
  np->tid = 0;

  // ファイルとcwdコピー（ロックを丁寧に）
  acquire(&pg->lock);
  acquire(&cg->lock);
  for(i = 0; i < NOFILE; i++){
    if(pg->ofile[i])
      cg->ofile[i] = filedup(pg->ofile[i]);
  }
  cg->cwd = idup(pg->cwd);
  release(&cg->lock);
  release(&pg->lock);

  pid = cg->pid;

  // スケジューリングへ
  np->state = RUNNABLE;
  release(&np->lock);

  return pid;
}

// Give up on passing orphaned children to init.
static void
reparent(struct proc *p)
{
  struct pgroup *pg = p->grp;

  for(struct proc *pp = proc; pp < &proc[NPROC]; pp++){
    // ppが生きているかどうかは元コードに合わせて条件を入れる
    if(pp->state != UNUSED && pp->grp && pp->grp->parent == pg){
      pp->grp->parent = initproc->grp;
      wakeup(initproc->grp); // waitがparent grpでsleepするなら
    }
  }
}

void
exit(int status)
{
  struct proc *p = myproc();
  struct pgroup *g = p->grp;

  // grp を ZOMBIE化
  acquire(&g->lock);
  g->xstate = status;
  g->state = GRP_ZOMBIE;
  release(&g->lock);

  // 同一grpの他スレッドに killed を立てて起こす
  for(struct proc *q = proc; q < &proc[NPROC]; q++){
    if(q == p) continue;
    acquire(&q->lock);
    if(q->state != UNUSED && q->grp == g){
      q->killed = 1;
      if(q->state == SLEEPING)
        q->state = RUNNABLE;
    }
    release(&q->lock);
  }

  reparent(p);

  // 親grpを起こす（waitが親grpをchanにしてsleepする設計）
  // parentが無い場合（init）もある
  acquire(&g->lock);
  struct pgroup *parent = g->parent;
  release(&g->lock);
  if(parent)
    wakeup(parent);

  // 自分自身のprocをZOMBIEへ（thread joinとは別。プロセス終了なので一括回収の対象）
  acquire(&p->lock);
  p->state = ZOMBIE;

  sched();
  panic("zombie exit");
}

int
wait(uint64 addr)
{
  struct proc *p = myproc();
  struct pgroup *pg = p->grp;

  for(;;){
    int havekids = 0;

    acquire(&gtable.lock);
    for(int i = 0; i < NGROUP; i++){
      struct pgroup *cg = &gtable.grp[i];
      // cg自体のlockは cg->lock
      acquire(&cg->lock);

      if(cg->state != GRP_UNUSED && cg->parent == pg){
        havekids = 1;
        if(cg->state == GRP_ZOMBIE){
          int pid = cg->pid;
          int st = cg->xstate;

          // 子grpに属するproc（スレッド）を全部回収
          // ※ 本来は「全部ZOMBIEになっている」ことを期待するが、念のため掃除
          for(struct proc *q = proc; q < &proc[NPROC]; q++){
            acquire(&q->lock);
            if(q->state != UNUSED && q->grp == cg){
              // ここでは強制的に解放する（exit(E1)の一括回収経路）
              // freeproc(q) 相当の処理（kstack/trapframe解放、q->state=UNUSED等）
              // ※あなたのfreeproc実装に合わせて呼んでください
              freeproc(q);
            }
            release(&q->lock);
          }

          release(&cg->lock);
          release(&gtable.lock);

          if(addr != 0 && copyout(pg->pagetable, addr, (char*)&st, sizeof(st)) < 0)
            return -1;

          // grp資源を解放して unusedへ
          freegrp(cg);

          return pid;
        }
      }

      release(&cg->lock);
    }

    if(!havekids){
      release(&gtable.lock);
      return -1;
    }

    // 子のexitで wakeup(parentgrp) されるのを待つ
    sleep(pg, &gtable.lock);
    // sleep は gtable.lock を解放し、起床後に再取得する流儀のはず
    // sleepから戻ったらロック解放済みなのでループへ
    release(&gtable.lock);
  }
}

// Per-CPU process scheduler.
// Each CPU calls scheduler() after setting itself up.
// Scheduler never returns.  It loops, doing:
//  - choose a process to run.
//  - swtch to start running that process.
//  - eventually that process transfers control
//    via swtch back to the scheduler.
void
scheduler(void)
{
  struct proc *p;
  struct cpu *c = mycpu();

  c->proc = 0;
  for(;;){
    // The most recent process to run may have had interrupts
    // turned off; enable them to avoid a deadlock if all
    // processes are waiting.
    intr_on();

    int found = 0;
    for(p = proc; p < &proc[NPROC]; p++) {
      acquire(&p->lock);
      if(p->state == RUNNABLE) {
        // Switch to chosen process.  It is the process's job
        // to release its lock and then reacquire it
        // before jumping back to us.
        p->state = RUNNING;
        c->proc = p;
        swtch(&c->context, &p->context);

        // Process is done running for now.
        // It should have changed its p->state before coming back.
        c->proc = 0;
        found = 1;
      }
      release(&p->lock);
    }
    if(found == 0) {
      // nothing to run; stop running on this core until an interrupt.
      intr_on();
      asm volatile("wfi");
    }
  }
}

// Switch to scheduler.  Must hold only p->lock
// and have changed proc->state. Saves and restores
// intena because intena is a property of this
// kernel thread, not this CPU. It should
// be proc->intena and proc->noff, but that would
// break in the few places where a lock is held but
// there's no process.
void
sched(void)
{
  int intena;
  struct proc *p = myproc();

  if(!holding(&p->lock)) {
    uint64 ra = (uint64)__builtin_return_address(0);
    printf("panic: sched p->lock cpu=%d ra=%p p=%p state=%d noff=%d\n",
           cpuid(), (void*)ra, p, p ? p->state : -1, mycpu()->noff);
    panic("sched p->lock");
  }

  if(mycpu()->noff != 1) {
    uint64 ra = (uint64)__builtin_return_address(0);
    printf("panic: sched locks cpu=%d ra=%p noff=%d state=%d\n",
          cpuid(), (void*)ra, mycpu()->noff, p ? p->state : -1);
    panic("sched locks");
  }
  if(p->state == RUNNING)
    panic("sched running");
  if(intr_get())
    panic("sched interruptible");

  intena = mycpu()->intena;
  swtch(&p->context, &mycpu()->context);
  mycpu()->intena = intena;
}

// Give up the CPU for one scheduling round.
void
yield(void)
{
  struct proc *p = myproc();
  acquire(&p->lock);
  p->state = RUNNABLE;
  sched();
  release(&p->lock);
}

// A fork child's very first scheduling by scheduler()
// will swtch to forkret.
void
forkret(void)
{
  static int first = 1;

  // Still holding p->lock from scheduler.
  release(&myproc()->lock);

  if (first) {
    // File system initialization must be run in the context of a
    // regular process (e.g., because it calls sleep), and thus cannot
    // be run from main().
    fsinit(ROOTDEV);

    first = 0;
    // ensure other cores see first=0.
    __sync_synchronize();
  }

  usertrapret();
}

// Atomically release lock and sleep on chan.
// Reacquires lock when awakened.
void
sleep(void *chan, struct spinlock *lk)
{
  struct proc *p = myproc();

  // 呼び出し側は lk を保持して sleep を呼ぶはず
  // (release(lk) 自体は holding(lk) を確認するので、ここでは noff を見る)
  acquire(&p->lock);

  // lk を保持していたなら、ここで noff は「2」になるはず
  //   1: 呼び出し側が lk を持っている分
  //   +1: 今 acquire(&p->lock) した分
  if(mycpu()->noff != 2)
    panic("sleep: noff!=2 (lk not held or extra locks)");

  release(lk);

  // lk を放したので、ここで noff は「1」になるはず（p->lock だけ）
  if(mycpu()->noff != 1)
    panic("sleep: noff!=1 (lk not released?)");

  p->chan = chan;
  p->state = SLEEPING;

  sched();

  p->chan = 0;

  release(&p->lock);
  acquire(lk);
}

// Wake up all processes sleeping on chan.
// Must be called without any p->lock.
void
wakeup(void *chan)
{
  struct proc *p;

  for(p = proc; p < &proc[NPROC]; p++) {
    if(p != myproc()){
      acquire(&p->lock);
      if(p->state == SLEEPING && p->chan == chan) {
        p->state = RUNNABLE;
      }
      release(&p->lock);
    }
  }
}

int
kill(int pid)
{
  // pid一致のgrpを探す
  struct pgroup *g = 0;

  acquire(&gtable.lock);
  for(int i = 0; i < NGROUP; i++){
    acquire(&gtable.grp[i].lock);
    if(gtable.grp[i].state != GRP_UNUSED && gtable.grp[i].pid == pid){
      g = &gtable.grp[i];
      release(&gtable.grp[i].lock);
      break;
    }
    release(&gtable.grp[i].lock);
  }
  release(&gtable.lock);

  if(g == 0)
    return -1;

  // grp内の全スレッドに killed
  for(struct proc *p = proc; p < &proc[NPROC]; p++){
    acquire(&p->lock);
    if(p->state != UNUSED && p->grp == g){
      p->killed = 1;
      if(p->state == SLEEPING)
        p->state = RUNNABLE;
    }
    release(&p->lock);
  }
  return 0;
}

void
setkilled(struct proc *p)
{
  acquire(&p->lock);
  p->killed = 1;
  release(&p->lock);
}

int
killed(struct proc *p)
{
  int k;
  
  acquire(&p->lock);
  k = p->killed;
  release(&p->lock);
  return k;
}

// Copy to either a user address, or kernel address,
// depending on usr_dst.
// Returns 0 on success, -1 on error.
int
either_copyout(int user_dst, uint64 dst, void *src, uint64 len)
{
  struct proc *p = myproc();
  if(user_dst){
    return copyout(p->grp->pagetable, dst, src, len);
  } else {
    memmove((char *)dst, src, len);
    return 0;
  }
}

// Copy from either a user address, or kernel address,
// depending on usr_src.
// Returns 0 on success, -1 on error.
int
either_copyin(void *dst, int user_src, uint64 src, uint64 len)
{
  struct proc *p = myproc();
  if(user_src){
    return copyin(p->grp->pagetable, dst, src, len);
  } else {
    memmove(dst, (char*)src, len);
    return 0;
  }
}

// Print a process listing to console.  For debugging.
// Runs when user types ^P on console.
// No lock to avoid wedging a stuck machine further.
void
procdump(void)
{
  static char *states[] = {
  [UNUSED]    "unused",
  [USED]      "used",
  [SLEEPING]  "sleep ",
  [RUNNABLE]  "runble",
  [RUNNING]   "run   ",
  [ZOMBIE]    "zombie"
  };
  struct proc *p;
  char *state;

  printf("\n");
  for(p = proc; p < &proc[NPROC]; p++){
    if(p->state == UNUSED)
      continue;
    if(p->state >= 0 && p->state < NELEM(states) && states[p->state])
      state = states[p->state];
    else
      state = "???";
    printf("%d %s %s", p->grp->pid, state, p->grp->name);
    printf("\n");
  }
}

int
thread_create(int *utid, void (*start)(void*), void *arg)
{
  struct proc *p = myproc();
  struct pgroup *g = p->grp;

  struct proc *np = allocproc();
  if(np == 0)
    return -1;  // allocprocはlock heldで返すが、0なら何もなし

  // ここから np->lock held

  np->grp = g;
  np->tid = g->nexttid++;

  // ---- trapframe VA slot を確保して pagetable にマップ ----
  int slot = -1;
  uint64 tfva = 0;

  acquire(&g->lock);

  if(g->state != GRP_ALIVE){
    release(&g->lock);
    release(&np->lock);
    return -1;
  }

  // slot0 は初期スレッド(TRAPFRAME)用なので、1.. を探す
  for(int i = 1; i < MAXTHREAD; i++){
    if((g->tfmask & (1 << i)) == 0){
      g->tfmask |= (1 << i);
      slot = i;
      break;
    }
  }
  if(slot < 0){
    release(&g->lock);
    release(&np->lock);
    return -1;
  }

  tfva = TRAPFRAME - (uint64)slot * PGSIZE;

  if(mappages(g->pagetable, tfva, PGSIZE, (uint64)np->trapframe, PTE_R | PTE_W) < 0){
    g->tfmask &= ~(1 << slot);
    release(&g->lock);
    release(&np->lock);
    return -1;
  }

  // スレッド数
  g->nthreads++;
  g->refcnt++;

  // ---- ユーザスタック確保（簡易：sz末尾に1ページ追加）----
  uint64 oldsz = g->sz;
  uint64 newsz = uvmalloc(g->pagetable, oldsz, oldsz + PGSIZE, PTE_W);
  if(newsz == 0){
    uvmunmap(g->pagetable, tfva, 1, 0);
    g->tfmask &= ~(1 << slot);
    g->nthreads--;
    g->refcnt--;
    release(&g->lock);
    release(&np->lock);
    return -1;
  }
  g->sz = newsz;
  uint64 stack_top = oldsz + PGSIZE;

  release(&g->lock);

  np->tfva = tfva;

  // trapframe初期化
  *(np->trapframe) = *(p->trapframe);
  np->trapframe->epc = (uint64)start;
  np->trapframe->a0  = (uint64)arg;
  np->trapframe->sp  = stack_top;

  if(copyout(g->pagetable, (uint64)utid, (char*)&np->tid, sizeof(np->tid)) < 0){
    // 失敗時は最小限の巻き戻し
    acquire(&g->lock);
    uvmunmap(g->pagetable, np->tfva, 1, 0);
    int s = (int)((TRAPFRAME - np->tfva) / PGSIZE);
    if(1 <= s && s < MAXTHREAD) g->tfmask &= ~(1 << s);
    g->nthreads--;
    g->refcnt--;
    release(&g->lock);

    release(&np->lock);
    return -1;
  }

  np->state = RUNNABLE;
  release(&np->lock);
  return 0;
}

void
thread_exit(int status)
{
  struct proc *p = myproc();

  // まずZOMBIE化（p->lock下）
  acquire(&p->lock);
  p->tstatus = status;
  p->state = ZOMBIE;
  release(&p->lock);

  // ★join待ちをまとめて起こす（chanは &join_lock に統一）
  acquire(&join_lock);
  wakeup(&join_lock);
  release(&join_lock);

  // sched は p->lock held 必須
  acquire(&p->lock);
  sched();
  panic("thread_exit");
}

int
thread_join(int tid, int *ustatus)
{
  struct proc *cur = myproc();
  struct pgroup *g = cur->grp;

  // 自分自身を join しようとするのは拒否（保険）
  if(tid == cur->tid)
    return -1;

  acquire(&join_lock);
  for(;;){
    struct proc *t = 0;

    // 同一grp内で tid を探す（自分は除外）
    for(struct proc *p = proc; p < &proc[NPROC]; p++){
      acquire(&p->lock);

      if(p == cur){
        release(&p->lock);
        continue;
      }

      if(p->state != UNUSED && p->grp == g && p->tid == tid){
        t = p;       // t->lock held
        break;
      }
      release(&p->lock);
    }

    if(t == 0){
      release(&join_lock);
      return -1;
    }

    if(t->joined){
      release(&t->lock);
      release(&join_lock);
      return -1;
    }

    if(t->state == ZOMBIE){
      int st = t->tstatus;
      t->joined = 1;
      uint64 tfva = t->tfva;

      // ここで t->lock は持っているが、以降 t を触るのを最小化するため一旦放す
      release(&t->lock);

      // status をユーザへ
      if(copyout(g->pagetable, (uint64)ustatus, (char*)&st, sizeof(st)) < 0){
        release(&join_lock);
        return -1;
      }

      // trapframe mapping を外す＆slot解放（grp資源）
      acquire(&g->lock);
      uvmunmap(g->pagetable, tfva, 1, 0);
      int slot = (int)((TRAPFRAME - tfva) / PGSIZE);
      if(1 <= slot && slot < MAXTHREAD)
        g->tfmask &= ~(1 << slot);
      g->nthreads--;
      g->refcnt--;
      release(&g->lock);

      // ★ここが修正Bの本体：t を直接回収（proc配列を再走査しない）
      acquire(&t->lock);
      freeproc(t);
      release(&t->lock);

      release(&join_lock);
      return 0;
    }

    // まだ生きてる：まとめて起床されるまで待つ
    release(&t->lock);
    sleep(&join_lock, &join_lock);
    // 戻ったら join_lock は再取得されている
  }
}