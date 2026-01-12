#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "elf.h"
#include "rand.h"

static int loadseg(pde_t *, uint64, struct inode *, uint, uint);

int flags2perm(int flags)
{
    int perm = 0;
    if(flags & 0x1)
      perm = PTE_X;
    if(flags & 0x2)
      perm |= PTE_W;
    return perm;
}

#define MAX_PHDR 16

static void
sort_phdr_by_vaddr(struct proghdr *a, int n)
{
  // シンプルに挿入ソート（n<=16なら十分速い）
  for(int i = 1; i < n; i++){
    struct proghdr key = a[i];
    int j = i - 1;
    while(j >= 0 && a[j].vaddr > key.vaddr){
      a[j + 1] = a[j];
      j--;
    }
    a[j + 1] = key;
  }
}

// Confirmed that this implemntation (from line24 to line184) works.
int
exec(char *path, char **argv)
{
  char *s, *last;
  int i, off;
  uint64 argc, sz = 0, sp, ustack[MAXARG], stackbase;
  struct elfhdr elf;
  struct inode *ip;
  struct proghdr ph;
  struct proghdr phdrs[MAX_PHDR];
  int nph = 0;
  uint64 largest_segment_end = 0;
  pagetable_t pagetable = 0, oldpagetable;
  struct proc *p = myproc();

  if(p->grp->nthreads != 1)
    return -1;

  begin_op();

  if((ip = namei(path)) == 0){
    end_op();
    return -1;
  }
  ilock(ip);

  // Check ELF header
  if(readi(ip, 0, (uint64)&elf, 0, sizeof(elf)) != sizeof(elf))
    goto bad;

  if(elf.magic != ELF_MAGIC)
    goto bad;

  if((pagetable = proc_pagetable(p)) == 0)
    goto bad;


for(i=0, off=elf.phoff; i<elf.phnum; i++, off+=sizeof(ph)){
  if(readi(ip, 0, (uint64)&ph, off, sizeof(ph)) != sizeof(ph))
    goto bad;
  if(ph.type != ELF_PROG_LOAD)
    continue;
  if(ph.memsz < ph.filesz)
    goto bad;
  if(ph.vaddr + ph.memsz < ph.vaddr)
    goto bad;
  if(ph.vaddr % PGSIZE != 0)
    goto bad;

  if(nph >= MAX_PHDR)
    goto bad; // 16超は扱わない方針

  phdrs[nph++] = ph;

  uint64 end = ph.vaddr + ph.memsz;
  if(largest_segment_end < end)
    largest_segment_end = end;
}

sort_phdr_by_vaddr(phdrs, nph);

  // largest_segment_end is the same as the final sz after program load.
  uint64 future_sp = PGROUNDUP(largest_segment_end) + (USERSTACK+1)*PGSIZE;
  
  // get the first entropy
  if (future_sp >= TRAPFRAME)
    goto bad;
  uint64 entropy_max = PGROUNDDOWN(TRAPFRAME - future_sp);
  uint64 entropy = krand4k_lt(entropy_max);
  
   // Page mapping
  // As trampoline and trapframe is the reserved area for all processes, 
  // they are all ready mapped at this point for all processes by allocproc() and proc_pagetable() in proc.c
  for(i = 0; i < nph; i++){
  struct proghdr *pph = &phdrs[i];

  // map (xv6流：szを伸ばす)
  uint64 sz1;
  if((sz1 = uvmalloc(pagetable, sz,
                     pph->vaddr + entropy + pph->memsz,
                     flags2perm(pph->flags))) == 0)
    goto bad;
  sz = sz1;

  // load
  if(loadseg(pagetable, pph->vaddr + entropy, ip, pph->off, pph->filesz) < 0)
    goto bad;
}

  iunlockput(ip);
  end_op();
  ip = 0;

  p = myproc();
  uint64 oldsz = p->grp->sz;

  // Allocate some pages at the next page boundary.
  // Make the first inaccessible as a stack guard.
  // Use the rest as the user stack.
  sz = PGROUNDUP(sz);
  uint64 sz1;
  if((sz1 = uvmalloc(pagetable, sz, sz + (USERSTACK+1)*PGSIZE, PTE_W)) == 0)
    goto bad;
  sz = sz1;
  uvmclear(pagetable, sz-(USERSTACK+1)*PGSIZE);
  sp = sz;
  stackbase = sp - USERSTACK*PGSIZE;

  // Push argument strings, prepare rest of stack in ustack.
  for(argc = 0; argv[argc]; argc++) {
    if(argc >= MAXARG)
      goto bad;
    sp -= strlen(argv[argc]) + 1;
    sp -= sp % 16; // riscv sp must be 16-byte aligned
    if(sp < stackbase)
      goto bad;
    if(copyout(pagetable, sp, argv[argc], strlen(argv[argc]) + 1) < 0)
      goto bad;
    ustack[argc] = sp;
  }
  ustack[argc] = 0;

  // push the array of argv[] pointers.
  sp -= (argc+1) * sizeof(uint64);
  sp -= sp % 16;
  if(sp < stackbase)
    goto bad;
  if(copyout(pagetable, sp, (char *)ustack, (argc+1)*sizeof(uint64)) < 0)
    goto bad;

  // arguments to user main(argc, argv)
  // argc is returned via the system call return
  // value, which goes in a0.
  p->trapframe->a1 = sp;

  // Save program name for debugging.
  for(last=s=path; *s; s++)
    if(*s == '/')
      last = s+1;
  safestrcpy(p->grp->name, last, sizeof(p->grp->name));
    
  // Commit to the user image.
  oldpagetable = p->grp->pagetable;
  p->grp->pagetable = pagetable;
  p->grp->sz = sz;
  p->trapframe->epc = elf.entry+entropy;  // initial program counter = main
  p->trapframe->sp = sp; // initial stack pointer
  proc_freepagetable(oldpagetable, oldsz);

  // Debug
  printf("elf.entry ; %p\n", (void*) elf.entry);
  printf("entropy ; %p\n", (void*) entropy);
  printf("p->trapframe->epc ; %p\n", (void*) p->trapframe->epc);  
  printf("p->trapframe->sp ; %p\n", (void*) p->trapframe->sp);  
  

  return argc; // this ends up in a0, the first argument to main(argc, argv)

 bad:
  if(pagetable)
    proc_freepagetable(pagetable, sz);
  if(ip){
    iunlockput(ip);
    end_op();
  }
  return -1;
}

// Load a program segment into pagetable at virtual address va.
// va must be page-aligned
// and the pages from va to va+sz must already be mapped.
// Returns 0 on success, -1 on failure.
static int
loadseg(pagetable_t pagetable, uint64 va, struct inode *ip, uint offset, uint sz)
{
  uint i, n;
  uint64 pa;

  for(i = 0; i < sz; i += PGSIZE){
    pa = walkaddr(pagetable, va + i);
    if(pa == 0)
      panic("loadseg: address should exist");
    if(sz - i < PGSIZE)
      n = sz - i;
    else
      n = PGSIZE;
    if(readi(ip, 0, (uint64)pa, offset+i, n) != n)
      return -1;
  }
  
  return 0;
}


// initial implementation of ASLR
// this exec works alone. sort_phdr_by_vaddr(), struct proghdr phdrs[MAX_PHDR], nor int nph = 0 is needed.

// int
// exec(char *path, char **argv)
// {
//   char *s, *last;
//   int i, off;
//   uint64 argc, sz = 0, sp, ustack[MAXARG], stackbase;
//   struct elfhdr elf;
//   struct inode *ip;
//   struct proghdr ph;
//   uint64 largest_segment_end = 0;
//   pagetable_t pagetable = 0, oldpagetable;
//   struct proc *p = myproc();

//   begin_op();

//   if((ip = namei(path)) == 0){
//     end_op();
//     return -1;
//   }
//   ilock(ip);

//   // Check ELF header
//   if(readi(ip, 0, (uint64)&elf, 0, sizeof(elf)) != sizeof(elf))
//     goto bad;

//   if(elf.magic != ELF_MAGIC)
//     goto bad;

//   if((pagetable = proc_pagetable(p)) == 0)
//     goto bad;

//   // find the largest ph.vaddr out of all the segment.
//   for(i=0, off=elf.phoff; i<elf.phnum; i++, off+=sizeof(ph)){
//     if(readi(ip, 0, (uint64)&ph, off, sizeof(ph)) != sizeof(ph))
//       goto bad;
//     if(ph.type != ELF_PROG_LOAD)
//       continue;
//     if(ph.memsz < ph.filesz)
//       goto bad;
//     if(ph.vaddr + ph.memsz < ph.vaddr)
//       goto bad;
//     if(ph.vaddr % PGSIZE != 0)
//       goto bad;
//     // update the largest vaddr
//     if(largest_segment_end <  ph.vaddr + ph.memsz){
//       largest_segment_end = ph.vaddr + ph.memsz;
//     }
//   }

//   // largest_segment_end is the same as the final sz after program load.
//   uint64 future_sp = PGROUNDUP(largest_segment_end) + (USERSTACK+1)*PGSIZE;
  
//   // get the first entropy
//   if (future_sp >= TRAPFRAME)
//     goto bad;
//   uint64 entropy_max = PGROUNDDOWN(TRAPFRAME - future_sp);
//   uint64 entropy = krand4k_lt(entropy_max);
  
//    // Page mapping
//   // As trampoline and trapframe is the reserved area for all processes, 
//   // they are all ready mapped at this point for all processes by allocproc() and proc_pagetable() in proc.c
//   for(i=0, off=elf.phoff; i<elf.phnum; i++, off+=sizeof(ph)){
//     if(readi(ip, 0, (uint64)&ph, off, sizeof(ph)) != sizeof(ph))
//       goto bad;
//     if(ph.type != ELF_PROG_LOAD)
//       continue;
//     if(ph.memsz < ph.filesz)
//       goto bad;
//     if(ph.vaddr + ph.memsz < ph.vaddr)
//       goto bad;
//     if(ph.vaddr % PGSIZE != 0)
//       goto bad;

//     uint64 sz1;
//     // the virtual memory is mapped here, not actually loaded.
//     if((sz1 = uvmalloc(pagetable, sz, ph.vaddr + entropy + ph.memsz, flags2perm(ph.flags))) == 0)
//       goto bad;
//     sz = sz1;
//     // loaded here.
//     if(loadseg(pagetable, ph.vaddr+entropy, ip, ph.off, ph.filesz) < 0)
//       goto bad;
//   }

//   iunlockput(ip);
//   end_op();
//   ip = 0;

//   p = myproc();
//   uint64 oldsz = p->sz;

//   // Allocate some pages at the next page boundary.
//   // Make the first inaccessible as a stack guard.
//   // Use the rest as the user stack.
//   sz = PGROUNDUP(sz);
//   uint64 sz1;
//   if((sz1 = uvmalloc(pagetable, sz, sz + (USERSTACK+1)*PGSIZE, PTE_W)) == 0)
//     goto bad;
//   sz = sz1;
//   uvmclear(pagetable, sz-(USERSTACK+1)*PGSIZE);
//   sp = sz;
//   stackbase = sp - USERSTACK*PGSIZE;

//   // Push argument strings, prepare rest of stack in ustack.
//   for(argc = 0; argv[argc]; argc++) {
//     if(argc >= MAXARG)
//       goto bad;
//     sp -= strlen(argv[argc]) + 1;
//     sp -= sp % 16; // riscv sp must be 16-byte aligned
//     if(sp < stackbase)
//       goto bad;
//     if(copyout(pagetable, sp, argv[argc], strlen(argv[argc]) + 1) < 0)
//       goto bad;
//     ustack[argc] = sp;
//   }
//   ustack[argc] = 0;

//   // push the array of argv[] pointers.
//   sp -= (argc+1) * sizeof(uint64);
//   sp -= sp % 16;
//   if(sp < stackbase)
//     goto bad;
//   if(copyout(pagetable, sp, (char *)ustack, (argc+1)*sizeof(uint64)) < 0)
//     goto bad;

//   // arguments to user main(argc, argv)
//   // argc is returned via the system call return
//   // value, which goes in a0.
//   p->trapframe->a1 = sp;

//   // Save program name for debugging.
//   for(last=s=path; *s; s++)
//     if(*s == '/')
//       last = s+1;
//   safestrcpy(p->name, last, sizeof(p->name));
    
//   // Commit to the user image.
//   oldpagetable = p->pagetable;
//   p->pagetable = pagetable;
//   p->sz = sz;
//   p->trapframe->epc = elf.entry+entropy;  // initial program counter = main
//   p->trapframe->sp = sp; // initial stack pointer
//   proc_freepagetable(oldpagetable, oldsz);

//   // Debug
//   printf("elf.entry ; %p\n", (void*) elf.entry);
//   printf("entropy ; %p\n", (void*) entropy);
//   printf("p->trapframe->epc ; %p\n", (void*) p->trapframe->epc);  
//   printf("p->trapframe->sp ; %p\n", (void*) p->trapframe->sp);  
  

//   return argc; // this ends up in a0, the first argument to main(argc, argv)

//  bad:
//   if(pagetable)
//     proc_freepagetable(pagetable, sz);
//   if(ip){
//     iunlockput(ip);
//     end_op();
//   }
//   return -1;
// }
