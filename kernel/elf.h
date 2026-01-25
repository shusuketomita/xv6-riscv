// Format of an ELF executable file

#define ELF_MAGIC 0x464C457FU  // "\x7FELF" in little endian

// File header
struct elfhdr {
  uint magic;  // must equal ELF_MAGIC
  uchar elf[12];
  ushort type;
  ushort machine;
  uint version;
  uint64 entry;
  uint64 phoff;
  uint64 shoff;
  uint flags;
  ushort ehsize;
  ushort phentsize;
  ushort phnum;
  ushort shentsize;
  ushort shnum;
  ushort shstrndx;
};

// Program section header
struct proghdr {
  uint32 type;
  uint32 flags;
  uint64 off;
  uint64 vaddr;
  uint64 paddr;
  uint64 filesz;
  uint64 memsz;
  uint64 align;
};



// Values for Proghdr type
#define ELF_PROG_LOAD           1

// Flag bits for Proghdr flags
#define ELF_PROG_FLAG_EXEC      1
#define ELF_PROG_FLAG_WRITE     2
#define ELF_PROG_FLAG_READ      4

// =============================
// Extra definitions for dynamic linking (minimal)
// =============================

// ELF file type values (e_type)
#define ELF_EXEC 2
#define ELF_DYN  3

// Program header types
#define ELF_PROG_DYNAMIC 2

// d_tag values (subset we use)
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
#define DT_PLTRELSZ 2
#define DT_PLTREL   20
#define DT_JMPREL   23
#define DT_RELAENT  9

// DT_PLTREL values
#define DT_REL  17
#define DT_RELA 7  // NOTE: for DT_PLTREL, value is DT_RELA or DT_REL

// Section index special value
#define SHN_UNDEF 0

// Extract relocation type and symbol index from r_info
#define ELF64_R_SYM(i)  ((uint32)((i) >> 32))
#define ELF64_R_TYPE(i) ((uint32)(i))

// (RISC-V) relocation types used by your current binaries
#define R_RISCV_64        2
#define R_RISCV_JUMP_SLOT 5