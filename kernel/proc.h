// proc.h など
#define MAXTHREAD 16

// Saved registers for kernel context switches.
struct context {
  uint64 ra;
  uint64 sp;

  // callee-saved
  uint64 s0;
  uint64 s1;
  uint64 s2;
  uint64 s3;
  uint64 s4;
  uint64 s5;
  uint64 s6;
  uint64 s7;
  uint64 s8;
  uint64 s9;
  uint64 s10;
  uint64 s11;
};

// Per-CPU state.
struct cpu {
  struct proc *proc;          // The process running on this cpu, or null.
  struct context context;     // swtch() here to enter scheduler().
  int noff;                   // Depth of push_off() nesting.
  int intena;                 // Were interrupts enabled before push_off()?
};

extern struct cpu cpus[NCPU];

// per-process data for the trap handling code in trampoline.S.
// sits in a page by itself just under the trampoline page in the
// user page table. not specially mapped in the kernel page table.
// uservec in trampoline.S saves user registers in the trapframe,
// then initializes registers from the trapframe's
// kernel_sp, kernel_hartid, kernel_satp, and jumps to kernel_trap.
// usertrapret() and userret in trampoline.S set up
// the trapframe's kernel_*, restore user registers from the
// trapframe, switch to the user page table, and enter user space.
// the trapframe includes callee-saved user registers like s0-s11 because the
// return-to-user path via usertrapret() doesn't return through
// the entire kernel call stack.
struct trapframe {
  /*   0 */ uint64 kernel_satp;   // kernel page table
  /*   8 */ uint64 kernel_sp;     // top of process's kernel stack
  /*  16 */ uint64 kernel_trap;   // usertrap()
  /*  24 */ uint64 epc;           // saved user program counter
  /*  32 */ uint64 kernel_hartid; // saved kernel tp
  /*  40 */ uint64 ra;
  /*  48 */ uint64 sp;
  /*  56 */ uint64 gp;
  /*  64 */ uint64 tp;
  /*  72 */ uint64 t0;
  /*  80 */ uint64 t1;
  /*  88 */ uint64 t2;
  /*  96 */ uint64 s0;
  /* 104 */ uint64 s1;
  /* 112 */ uint64 a0;
  /* 120 */ uint64 a1;
  /* 128 */ uint64 a2;
  /* 136 */ uint64 a3;
  /* 144 */ uint64 a4;
  /* 152 */ uint64 a5;
  /* 160 */ uint64 a6;
  /* 168 */ uint64 a7;
  /* 176 */ uint64 s2;
  /* 184 */ uint64 s3;
  /* 192 */ uint64 s4;
  /* 200 */ uint64 s5;
  /* 208 */ uint64 s6;
  /* 216 */ uint64 s7;
  /* 224 */ uint64 s8;
  /* 232 */ uint64 s9;
  /* 240 */ uint64 s10;
  /* 248 */ uint64 s11;
  /* 256 */ uint64 t3;
  /* 264 */ uint64 t4;
  /* 272 */ uint64 t5;
  /* 280 */ uint64 t6;
};

enum procstate { UNUSED, USED, SLEEPING, RUNNABLE, RUNNING, ZOMBIE };

// kernel/proc.h

// 追加: grpの状態
enum grpstate {
  GRP_UNUSED = 0,
  GRP_ALIVE,
  GRP_ZOMBIE,
};

struct pgroup {
  struct spinlock lock;

  // process identity / hierarchy
  char name[16];
  int pid;
  struct pgroup *parent;
  enum grpstate state;
  int xstate;          // wait() に返す exit status
  uint16 tfmask;   // bit i = trapframe slot i in use (0..MAXTHREAD-1)

  // shared resources
  pagetable_t pagetable;
  uint64 sz;
  struct file *ofile[NOFILE];
  struct inode *cwd;

  // thread accounting
  int nexttid;   // 次に割り当てるtid（pgroup内で一意）
  int nthreads;        // alive threads (runnable/running/sleeping + maybe zombies depending policy)
  int refcnt;          // number of procs pointing to this grp (and/or other refs)
  int uid;
  int euid;
};

struct proc {
  struct spinlock lock;
  enum procstate state;

  // thread-private
  struct trapframe *trapframe;
  uint64 kstack;
  struct context context;
  void *chan;
  int killed;

  int tid;
  int tstatus;
  int joined;
  uint64 tfva;

  // process-shared
  struct pgroup *grp;
};

static inline int cur_euid(struct proc *p) {
  return p->grp ? p->grp->euid : p->grp->euid;
}