#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "elf.h"
#include "rand.h"

// NOTE: do NOT include <string.h> in xv6 kernel.

static int loadseg(pagetable_t, uint64, struct inode *, uint, uint);
static struct inode* namei_try_shared(const char *soname);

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

/*
 * ===========================================================
 * Minimal dynamic linker support (profile-limited for xv6)
 *  - main has DT_NEEDED: printf.so, libg.so
 *  - DSOs (printf.so/libg.so) must NOT have DT_NEEDED (reject if present)
 *  - DT_HASH only (SysV)
 *  - RELA only
 *  - Relocations supported: R_RISCV_RELATIVE, R_RISCV_64, R_RISCV_JUMP_SLOT
 *  - Symbol resolution: linear scan (main -> printf -> libg)
 * ===========================================================
 */

// ---- minimal ELF64 dynamic data types (local, to avoid editing elf.h) ----
struct Elf64_Dyn {
  uint64 d_tag;
  union {
    uint64 d_val;
    uint64 d_ptr;
  } d_un;
};

struct Elf64_Sym {
  uint32 st_name;
  uchar  st_info;
  uchar  st_other;
  ushort st_shndx;
  uint64 st_value;
  uint64 st_size;
};

struct Elf64_Rela {
  uint64 r_offset;
  uint64 r_info;
  uint64  r_addend;
};

#define SHN_UNDEF 0

#define ELF64_R_SYM(i)  ((uint32)((i) >> 32))
#define ELF64_R_TYPE(i) ((uint32)(i))

// dynamic tags (subset)
#define DT_NULL     0
#define DT_NEEDED   1
#define DT_HASH     4
#define DT_STRTAB   5
#define DT_SYMTAB   6
#define DT_RELA     7
#define DT_RELASZ   8
#define DT_RELAENT  9
#define DT_STRSZ    10
#define DT_SYMENT   11
#define DT_PLTGOT   3
#define DT_PLTRELSZ 2
#define DT_PLTREL   20
#define DT_JMPREL   23
#define DT_FLAGS    30

// DT_PLTREL values
#define DT_REL  17
#define DT_RELA 7

// RISC-V relocation types we support
#define R_RISCV_RELATIVE 3
#define R_RISCV_64       2
#define R_RISCV_JUMP_SLOT 5

// ---- tiny string helpers (avoid libc headers) ----
static int
streq(const char *a, const char *b)
{
  while(*a && *b && *a == *b){
    a++; b++;
  }
  return *a == 0 && *b == 0;
}

// static void
// safecpy(char *dst, const char *src, int n)
// {
//   // like safestrcpy but local + explicit
//   if(n <= 0) return;
//   int i = 0;
//   for(; i < n-1 && src[i]; i++)
//     dst[i] = src[i];
//   dst[i] = 0;
// }

// ---- user VA read/write helpers during exec (must use copyin/copyout) ----
static int
uread(pagetable_t pt, void *dst, uint64 uva, int n)
{
  return copyin(pt, (char*)dst, uva, n);
}

static int
uread_cstr(pagetable_t pt, uint64 uva, char *buf, int max)
{
  for(int i = 0; i < max-1; i++){
    char c;
    if(uread(pt, &c, uva + i, 1) < 0)
      return -1;
    buf[i] = c;
    if(c == 0)
      return 0;
  }
  buf[max-1] = 0;
  return 0;
}

static int
uwrite64(pagetable_t pt, uint64 uva, uint64 val)
{
  if(uva >= TRAPFRAME)  // reserved area (bug)
    return -1;
  return copyout(pt, uva, (char*)&val, sizeof(val));
}

// ---- dynamic info for one loaded object ----
struct dyninfo {
  uint64 base;       // load bias (ELF vaddr 0 maps to base)
  uint64 dyn_vaddr;  // PT_DYNAMIC.vaddr
  uint64 dyn_memsz;

  uint64 strtab;     // base + DT_STRTAB
  uint64 symtab;     // base + DT_SYMTAB
  uint64 hash;       // base + DT_HASH
  uint32 dynsym_cnt; // DT_HASH.nchain

  uint64 rela;       // base + DT_RELA
  uint64 relasz;
  uint64 jmprel;     // base + DT_JMPREL
  uint64 pltrelsz;
  uint64 pltrel;     // DT_PLTREL must be DT_RELA if pltrelsz>0
};

static void
dyninfo_init(struct dyninfo *d)
{
  d->base = 0;
  d->dyn_vaddr = 0;
  d->dyn_memsz = 0;
  d->strtab = 0;
  d->symtab = 0;
  d->hash = 0;
  d->dynsym_cnt = 0;
  d->rela = 0;
  d->relasz = 0;
  d->jmprel = 0;
  d->pltrelsz = 0;
  d->pltrel = 0;
}

// Parse .dynamic from memory (already loaded in user pagetable).
// Also collects DT_NEEDED names into needed[] if needed != 0.
// If forbid_needed != 0, reject if any DT_NEEDED appears.
static int
parse_dynamic(pagetable_t pt, struct dyninfo *d,
              char needed[][64], int *nneed, int maxneed,
              int forbid_needed)
{
  if(nneed) *nneed = 0;

  // walk Elf64_Dyn array
  for(uint64 off = 0; off + sizeof(struct Elf64_Dyn) <= d->dyn_memsz; off += sizeof(struct Elf64_Dyn)){
    struct Elf64_Dyn dy;
    if(uread(pt, &dy, d->base + d->dyn_vaddr + off, sizeof(dy)) < 0)
      return -1;
    if(dy.d_tag == DT_NULL)
      break;

    switch(dy.d_tag){
    case DT_NEEDED:
      if(forbid_needed)
        return -1;
      if(needed && nneed){
        if(*nneed >= maxneed) return -1;
        // store offset for now in the first bytes? simpler: read name later after strtab is known.
        // Here we temporarily store the offset as a decimal string is ugly; instead we will do a second pass.
        // So just remember offsets in a small local array below after we know strtab.
      }
      break;

    case DT_STRTAB:
      d->strtab = d->base + dy.d_un.d_ptr;
      break;
    case DT_SYMTAB:
      d->symtab = d->base + dy.d_un.d_ptr;
      break;
    case DT_HASH:
      d->hash = d->base + dy.d_un.d_ptr;
      break;

    case DT_RELA:
      d->rela = d->base + dy.d_un.d_ptr;
      break;
    case DT_RELASZ:
      d->relasz = dy.d_un.d_val;
      break;

    case DT_JMPREL:
      d->jmprel = d->base + dy.d_un.d_ptr;
      break;
    case DT_PLTRELSZ:
      d->pltrelsz = dy.d_un.d_val;
      break;
    case DT_PLTREL:
      d->pltrel = dy.d_un.d_val;
      break;

    default:
      break;
    }
  }

  if(d->strtab == 0 || d->symtab == 0 || d->hash == 0)
    return -1;
  if(d->pltrelsz && d->pltrel != DT_RELA)
    return -1;

  // dynsym_cnt from DT_HASH header: nbucket, nchain
  uint32 hdr[2];
  if(uread(pt, hdr, d->hash, sizeof(hdr)) < 0)
    return -1;
  d->dynsym_cnt = hdr[1];
  if(d->dynsym_cnt == 0)
    return -1;

  // Second pass to actually collect DT_NEEDED strings (requires strtab)
  if(needed && nneed && maxneed > 0){
    uint64 offs[4]; // enough for small needs; reuse MAX_PHDR
    int cnt = 0;

    for(uint64 off = 0; off + sizeof(struct Elf64_Dyn) <= d->dyn_memsz; off += sizeof(struct Elf64_Dyn)){
      struct Elf64_Dyn dy;
      if(uread(pt, &dy, d->base + d->dyn_vaddr + off, sizeof(dy)) < 0)
        return -1;
      if(dy.d_tag == DT_NULL)
        break;
      if(dy.d_tag == DT_NEEDED){
        if(cnt >= maxneed) return -1;
        offs[cnt++] = dy.d_un.d_val;
      }
    }

    for(int i = 0; i < cnt; i++){
      if(uread_cstr(pt, d->strtab + offs[i], needed[i], 64) < 0)
        return -1;
    }
    *nneed = cnt;
  }

  return 0;
}

// Linear lookup for a defined symbol in one DSO
static int
lookup_defined(pagetable_t pt, struct dyninfo *d, const char *name, uint64 *out_addr)
{
  for(uint32 i = 0; i < d->dynsym_cnt; i++){
    struct Elf64_Sym s;
    if(uread(pt, &s, d->symtab + (uint64)i * sizeof(s), sizeof(s)) < 0)
      return -1;
    if(s.st_shndx == SHN_UNDEF) continue;
    if(s.st_name == 0) continue;

    char nm[64];
    if(uread_cstr(pt, d->strtab + s.st_name, nm, sizeof(nm)) < 0)
      return -1;

    if(streq(nm, name)){
      *out_addr = d->base + s.st_value;
      return 0;
    }
  }
  return -1;
}

// Resolve symbol by name across loaded objects in fixed order: main -> printf -> libg
static int
resolve_symbol(pagetable_t pt, struct dyninfo *main_d, struct dyninfo *printf_d, struct dyninfo *libg_d,
               const char *name, uint64 *out_addr)
{
  if(lookup_defined(pt, main_d, name, out_addr) == 0) return 0;
  if(lookup_defined(pt, printf_d, name, out_addr) == 0) return 0;
  if(lookup_defined(pt, libg_d, name, out_addr) == 0) return 0;
  return -1;
}

// Apply RELA relocations for one object
static int
apply_rela(pagetable_t pt, struct dyninfo *self,
           struct dyninfo *main_d, struct dyninfo *printf_d, struct dyninfo *libg_d,
           uint64 rela_va, uint64 relasz)
{
  int n = relasz / sizeof(struct Elf64_Rela);
  for(int i = 0; i < n; i++){
    struct Elf64_Rela r;
    if(uread(pt, &r, rela_va + (uint64)i * sizeof(r), sizeof(r)) < 0)
      return -1;

    uint64 where = self->base + r.r_offset;
    uint32 type  = ELF64_R_TYPE(r.r_info);
    uint32 symi  = ELF64_R_SYM(r.r_info);

    if(type == R_RISCV_RELATIVE){
      // *where = base + addend
      if(uwrite64(pt, where, self->base + r.r_addend) < 0)
        return -1;
      continue;
    }

    if(type != R_RISCV_64 && type != R_RISCV_JUMP_SLOT)
      return -1;

    // read referenced symbol in self's dynsym to get its name (or use st_value if defined)
    struct Elf64_Sym ref;
    if(uread(pt, &ref, self->symtab + (uint64)symi * sizeof(ref), sizeof(ref)) < 0)
      return -1;

    uint64 S = 0;

    if(ref.st_shndx != SHN_UNDEF){
      // defined in self
      S = self->base + ref.st_value;
    } else {
      // undefined: resolve by name in other loaded objects
      char nm[64];
      if(uread_cstr(pt, self->strtab + ref.st_name, nm, sizeof(nm)) < 0)
        return -1;
      if(resolve_symbol(pt, main_d, printf_d, libg_d, nm, &S) < 0)
        return -1;
    }

    if(uwrite64(pt, where, S + r.r_addend) < 0)
      return -1;
  }
  return 0;
}
static struct inode*
namei_try_shared(const char *soname)
{
  struct inode *ip;

  // 1. そのままの名前で探す（"printf.so"）
  ip = namei((char*)soname);
  if(ip)
    return ip;

  // 2. 念のため "/printf.so" も試す
  char buf[64];
  safestrcpy(buf, "/", sizeof(buf));
  safestrcpy(buf + 1, soname, sizeof(buf) - 1);

  return namei(buf);
}

// Open shared object by "/name" then "name"
// PT_DYNAMIC / ET_DYN をこの exec.c 内で明示（elf.h に無くても動く）
#ifndef ELF_PROG_DYNAMIC
#define ELF_PROG_DYNAMIC 2
#endif
#ifndef ELF_DYN
#define ELF_DYN 3
#endif

static int
load_shared_contiguous(pagetable_t pt, uint64 *psz, const char *soname,
                       struct dyninfo *out)
{
  struct inode *lip = 0;
  struct elfhdr eh;
  struct proghdr ph;

  // ★ stackを節約するため、PHDR配列はheapに置く
  struct proghdr *phdrs = 0;
  int nph = 0;

  uint64 dyn_vaddr = 0, dyn_memsz = 0;
  uint64 minv = (uint64)-1;

  // 1) open
  lip = namei_try_shared(soname);
  if(lip == 0){
    printf("dl: namei failed: %s\n", soname);
    goto fail;
  }
  ilock(lip);

  // 2) read ELF header
  if(readi(lip, 0, (uint64)&eh, 0, sizeof(eh)) != sizeof(eh)){
    printf("dl: read elf hdr failed: %s\n", soname);
    goto fail;
  }
  if(eh.magic != ELF_MAGIC){
    printf("dl: bad ELF magic: %s\n", soname);
    goto fail;
  }
  if(eh.type != ELF_DYN){
    // ここが怪しい場合があるので値も出す
    printf("dl: not ET_DYN type=%d: %s\n", (int)eh.type, soname);
    goto fail;
  }

  // 3) allocate temp phdr array
  phdrs = (struct proghdr*)kalloc();
  if(phdrs == 0){
    printf("dl: kalloc phdrs failed: %s\n", soname);
    goto fail;
  }
  memset(phdrs, 0, PGSIZE);

  // 4) scan program headers
  for(int i=0, off=eh.phoff; i<eh.phnum; i++, off+=sizeof(ph)){
    if(readi(lip, 0, (uint64)&ph, off, sizeof(ph)) != sizeof(ph)){
      printf("dl: read phdr failed: %s\n", soname);
      goto fail;
    }

    if(ph.type == ELF_PROG_DYNAMIC){
      dyn_vaddr = ph.vaddr;
      dyn_memsz = ph.memsz;
      continue;
    }

    if(ph.type != ELF_PROG_LOAD)
      continue;

    if(ph.memsz < ph.filesz){
      printf("dl: memsz<filesz: %s\n", soname);
      goto fail;
    }
    if(ph.vaddr + ph.memsz < ph.vaddr){
      printf("dl: vaddr overflow: %s\n", soname);
      goto fail;
    }
    if(nph >= MAX_PHDR){
      printf("dl: too many PT_LOAD: %s\n", soname);
      goto fail;
    }

    phdrs[nph++] = ph;
    if(ph.vaddr < minv) minv = ph.vaddr;
  }

  if(nph == 0){
    printf("dl: no PT_LOAD: %s\n", soname);
    goto fail;
  }
  if(dyn_vaddr == 0 || dyn_memsz == 0){
    printf("dl: no PT_DYNAMIC: %s\n", soname);
    goto fail;
  }
  if(minv == (uint64)-1){
    printf("dl: minv missing: %s\n", soname);
    goto fail;
  }

  sort_phdr_by_vaddr(phdrs, nph);

  // 5) place contiguously after current sz
  uint64 load_base = PGROUNDUP(*psz);
  uint64 base = load_base - minv;

  uint64 sz = *psz;
    for(int i=0; i<nph; i++){
    struct proghdr *pph = &phdrs[i];

    // Handle non-page-aligned p_vaddr like Linux loader:
    // map/load from floor(vaddr) and adjust file offset accordingly.
    uint64 seg_vaddr = pph->vaddr;     // original
    uint64 seg_off   = pph->off;
    uint64 seg_filesz= pph->filesz;
    uint64 seg_memsz = pph->memsz;

    uint64 vpage = PGROUNDDOWN(seg_vaddr);
    uint64 delta = seg_vaddr - vpage;

    // file offset must be able to back up by delta
    if(seg_off < delta){
      printf("dl: bad p_offset (underflow): %s off=%p delta=%p\n",
             soname, (void*)seg_off, (void*)delta);
      goto fail;
    }

    uint64 va0 = vpage + base;
    uint64 off0 = seg_off - delta;
    uint64 filesz0 = seg_filesz + delta;
    uint64 memsz0  = seg_memsz  + delta;

    uint64 need = va0 + memsz0;
    if(need >= TRAPFRAME){
      printf("dl: overlap TRAPFRAME: %s need=%p\n", soname, (void*)need);
      goto fail;
    }

    uint64 sz1 = uvmalloc(pt, sz, need, flags2perm(pph->flags));
    if(sz1 == 0){
      printf("dl: uvmalloc failed: %s old=%p new=%p\n", soname, (void*)sz, (void*)need);
      goto fail;
    }
    sz = sz1;

    if(loadseg(pt, va0, lip, off0, filesz0) < 0){
      printf("dl: loadseg failed: %s\n", soname);
      goto fail;
    }

    // The bytes [va0, va0+delta) correspond to file bytes before seg_off,
    // which are typically padding. It's ok to have whatever was loaded there.
    // BSS tail is handled by uvmalloc() zeroing beyond filesz0 automatically.
  }

  *psz = sz;

  // 6) cleanup + output
  if(phdrs) { kfree((void*)phdrs); phdrs = 0; }
  iunlockput(lip);
  lip = 0;

  dyninfo_init(out);
  out->base = base;
  out->dyn_vaddr = dyn_vaddr;
  out->dyn_memsz = dyn_memsz;
  return 0;

fail:
  if(phdrs) { kfree((void*)phdrs); phdrs = 0; }
  if(lip){
    iunlockput(lip);
    lip = 0;
  }
  return -1;
}

// Confirmed that this implemntation works (PIE+ASLR main load).
// We extend it: if main has DT_NEEDED, we load printf.so/libg.so contiguously and apply relocations.
int
exec(char *path, char **argv)
{
  printf("exec enter: %s\n", path);
  int stage = 1;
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

  // Remember main PT_DYNAMIC (if present)
  uint64 main_dyn_vaddr = 0;
  uint64 main_dyn_memsz = 0;

  if(p->grp->nthreads != 1)
    return -1;

  int did_begin = 0;
  begin_op();
  did_begin = 1;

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

  // Read PHDRs: collect PT_LOAD, remember PT_DYNAMIC
  for(i=0, off=elf.phoff; i<elf.phnum; i++, off+=sizeof(ph)){
    if(readi(ip, 0, (uint64)&ph, off, sizeof(ph)) != sizeof(ph))
      goto bad;

    if(ph.type == 2 /*ELF_PROG_DYNAMIC*/){
      main_dyn_vaddr = ph.vaddr;
      main_dyn_memsz = ph.memsz;
      continue;
    }

    if(ph.type != ELF_PROG_LOAD)
      continue;

    if(ph.memsz < ph.filesz)
      goto bad;
    if(ph.vaddr + ph.memsz < ph.vaddr)
      goto bad;
    if(ph.vaddr % PGSIZE != 0)
      goto bad;

    if(nph >= MAX_PHDR)
      goto bad;

    phdrs[nph++] = ph;

    uint64 end = ph.vaddr + ph.memsz;
    if(largest_segment_end < end)
      largest_segment_end = end;
  }

  sort_phdr_by_vaddr(phdrs, nph);

  // entropy based on main only (as original).
  // NOTE: because libs are placed contiguously after main, their size will extend sz, but do not require
  // additional "holes". Keep entropy modest if you hit memory pressure.
  uint64 future_sp = PGROUNDUP(largest_segment_end) + (USERSTACK+1)*PGSIZE;
  if(future_sp >= TRAPFRAME)
    goto bad;
  uint64 entropy_max = PGROUNDDOWN(TRAPFRAME - future_sp);
  uint64 entropy = krand4k_lt(entropy_max);

  // Load main segments at vaddr + entropy
  for(i = 0; i < nph; i++){
    struct proghdr *pph = &phdrs[i];

    uint64 sz1;
    if((sz1 = uvmalloc(pagetable, sz,
                       pph->vaddr + entropy + pph->memsz,
                       flags2perm(pph->flags))) == 0)
      goto bad;
    sz = sz1;

    if(loadseg(pagetable, pph->vaddr + entropy, ip, pph->off, pph->filesz) < 0)
      goto bad;
  }
  stage = 2;

  // Close main file now (we already loaded it)
  iunlockput(ip);
  printf("exec leaving fs tx: %s\n", path);
  ip = 0;

  // ----------------------------
  // Dynamic link (only if main has PT_DYNAMIC AND DT_NEEDED)
  // ----------------------------
  struct dyninfo main_d, printf_d, libg_d;
  dyninfo_init(&main_d);
  dyninfo_init(&printf_d);
  dyninfo_init(&libg_d);

  if(main_dyn_vaddr != 0 && main_dyn_memsz != 0){
    main_d.base = entropy;
    main_d.dyn_vaddr = main_dyn_vaddr;
    main_d.dyn_memsz = main_dyn_memsz;

    static char needed[2][64];
    int nneed = 0;

    // parse main .dynamic and collect DT_NEEDED
    if(parse_dynamic(pagetable, &main_d, needed, &nneed, 2, 0) < 0)
      goto bad;
    stage = 4;  // main .dynamic parsed
    printf("dl: nneed=%d (%s,%s)\n", nneed, needed[0], (nneed>1?needed[1]:"-"));

    if(nneed > 0){
      // Expect exactly printf.so and libg.so in some order (profile-fixed).
      // Load both, then reject if DSOs have DT_NEEDED.
      for(int k = 0; k < nneed; k++){
        if(streq(needed[k], "printf.so")){
          if(load_shared_contiguous(pagetable, &sz, "printf.so", &printf_d) < 0){
            printf("dl: load printf.so failed\n");
            goto bad;
          }
          stage = 5;  // printf loaded
          printf("dl: loaded printf.so base=%p dyn=%p memsz=%p\n", (void*)printf_d.base, (void*)printf_d.dyn_vaddr, (void*)printf_d.dyn_memsz);
          // parse DSO, forbid DT_NEEDED
          if(parse_dynamic(pagetable, &printf_d, 0, 0, 0, 1) < 0)
            goto bad;
        } else if(streq(needed[k], "libg.so")){
          if(load_shared_contiguous(pagetable, &sz, "libg.so", &libg_d) < 0){
            printf("dl: load libg.so failed\n");
            goto bad;
          }
          stage = 6;  // libg loaded
          printf("dl: loaded libg.so base=%p dyn=%p memsz=%p\n",
       (void*)libg_d.base, (void*)libg_d.dyn_vaddr, (void*)libg_d.dyn_memsz);
          if(parse_dynamic(pagetable, &libg_d, 0, 0, 0, 1) < 0)
            goto bad;
        } else {
          // profile-locked: only these libs allowed for now
          goto bad;
        }
      }

      // Apply relocations (main, then printf; libg usually has none)
      if(main_d.relasz){
        if(apply_rela(pagetable, &main_d, &main_d, &printf_d, &libg_d, main_d.rela, main_d.relasz) < 0)
          goto bad;
      }
      if(main_d.pltrelsz){
        if(apply_rela(pagetable, &main_d, &main_d, &printf_d, &libg_d, main_d.jmprel, main_d.pltrelsz) < 0)
          goto bad;
      }
      stage = 7;  // main relocs applied

      if(printf_d.relasz){
        if(apply_rela(pagetable, &printf_d, &main_d, &printf_d, &libg_d, printf_d.rela, printf_d.relasz) < 0)
          goto bad;
      }
      if(printf_d.pltrelsz){
        if(apply_rela(pagetable, &printf_d, &main_d, &printf_d, &libg_d, printf_d.jmprel, printf_d.pltrelsz) < 0)
          goto bad;
      }
      stage = 8;

      if(libg_d.relasz){
        if(apply_rela(pagetable, &libg_d, &main_d, &printf_d, &libg_d, libg_d.rela, libg_d.relasz) < 0)
          goto bad;
      }
      if(libg_d.pltrelsz){
        if(apply_rela(pagetable, &libg_d, &main_d, &printf_d, &libg_d, libg_d.jmprel, libg_d.pltrelsz) < 0)
          goto bad;
      }
    }
  }

  stage = 9;
  end_op();
  // ----------------------------
  // Stack setup (original xv6 logic)
  // ----------------------------
  p = myproc();
  uint64 oldsz = p->grp->sz;

  sz = PGROUNDUP(sz);
  uint64 sz1;
  if((sz1 = uvmalloc(pagetable, sz, sz + (USERSTACK+1)*PGSIZE, PTE_W)) == 0)
    goto bad;
  sz = sz1;
  uvmclear(pagetable, sz-(USERSTACK+1)*PGSIZE);
  sp = sz;
  stackbase = sp - USERSTACK*PGSIZE;

  for(argc = 0; argv[argc]; argc++) {
    if(argc >= MAXARG)
      goto bad;
    sp -= strlen(argv[argc]) + 1;
    sp -= sp % 16;
    if(sp < stackbase)
      goto bad;
    if(copyout(pagetable, sp, argv[argc], strlen(argv[argc]) + 1) < 0)
      goto bad;
    ustack[argc] = sp;
  }
  ustack[argc] = 0;

  sp -= (argc+1) * sizeof(uint64);
  sp -= sp % 16;
  if(sp < stackbase)
    goto bad;
  if(copyout(pagetable, sp, (char *)ustack, (argc+1)*sizeof(uint64)) < 0)
    goto bad;

  p->trapframe->a1 = sp;

  for(last=s=path; *s; s++)
    if(*s == '/')
      last = s+1;
  safestrcpy(p->grp->name, last, sizeof(p->grp->name));

  oldpagetable = p->grp->pagetable;
  p->grp->pagetable = pagetable;
  p->grp->sz = sz;
  p->trapframe->epc = elf.entry + entropy;
  p->trapframe->sp = sp;
  proc_freepagetable(oldpagetable, oldsz);

  // Debug
  printf("elf.entry ; %p\n", (void*) elf.entry);
  printf("entropy ; %p\n", (void*) entropy);
  printf("p->trapframe->epc ; %p\n", (void*) p->trapframe->epc);
  printf("p->trapframe->sp ; %p\n", (void*) p->trapframe->sp);

  printf("exec ok: %s\n", path);
  return argc;

bad:
  printf("exec bad: %s stage=%d\n", path, stage);
  if(pagetable)
    proc_freepagetable(pagetable, sz);
  if(ip) iunlockput(ip);
  if(did_begin) end_op();
  return -1;
}

// Load a program segment into pagetable at virtual address va.
// va must be page-aligned and pages must already be mapped.
static int
loadseg(pagetable_t pagetable, uint64 va, struct inode *ip, uint offset, uint sz)
{
  uint i, n;
  uint64 pa;

  for(i = 0; i < sz; i += PGSIZE){
    pa = walkaddr(pagetable, va + i);
    if(pa == 0)
      panic("loadseg: address should exist");
    n = (sz - i < PGSIZE) ? (sz - i) : PGSIZE;
    if(readi(ip, 0, (uint64)pa, offset+i, n) != n)
      return -1;
  }
  return 0;
}