// On-disk file system format.
// Both the kernel and user programs use this header file.

#define MODE_SUID  0x0800
#define MODE_IRUSR 0x0100
#define MODE_IWUSR 0x0080
#define MODE_IXUSR 0x0040
#define MODE_IROTH 0x0004
#define MODE_IWOTH 0x0002
#define MODE_IXOTH 0x0001

#define MODE_DIR_DEFAULT  (MODE_IRUSR|MODE_IWUSR|MODE_IXUSR|MODE_IROTH|MODE_IXOTH) // 0755
#define MODE_FILE_DEFAULT (MODE_IRUSR|MODE_IWUSR|MODE_IROTH)                       // 0644
#define MODE_EXEC_DEFAULT (MODE_DIR_DEFAULT)                                       // 0755

#define R_OK 4
#define W_OK 2
#define X_OK 1

#define ROOTINO  1   // root i-number
#define BSIZE 1024  // block size

// Disk layout:
// [ boot block | super block | log | inode blocks |
//                                          free bit map | data blocks]
//
// mkfs computes the super block and builds an initial file system. The
// super block describes the disk layout:
struct superblock {
  uint magic;        // Must be FSMAGIC
  uint size;         // Size of file system image (blocks)
  uint nblocks;      // Number of data blocks
  uint ninodes;      // Number of inodes.
  uint nlog;         // Number of log blocks
  uint logstart;     // Block number of first log block
  uint inodestart;   // Block number of first inode block
  uint bmapstart;    // Block number of first free map block
};

#define FSMAGIC 0x10203040

#define NDIRECT 12
#define NINDIRECT (BSIZE / sizeof(uint))
#define MAXFILE (NDIRECT + NINDIRECT)

// On-disk inode structure
struct dinode {
  short type;           // File type
  short major;          // Major device number (T_DEVICE only)
  short minor;          // Minor device number (T_DEVICE only)
  short nlink;          // Number of links to inode in file system
  uint size;            // Size of file (bytes)
  uint addrs[NDIRECT+1];   // Data block addresses
  ushort uid;           // Owner uid
  ushort mode;          // Permission bits + setuid
};

// Inodes per block.
#define IPB           (BSIZE / sizeof(struct dinode))

// Block containing inode i
#define IBLOCK(i, sb)     ((i) / IPB + sb.inodestart)

// Bitmap bits per block
#define BPB           (BSIZE*8)

// Block of free map containing bit for block b
#define BBLOCK(b, sb) ((b)/BPB + sb.bmapstart)

// Directory is a file containing a sequence of dirent structures.
#define DIRSIZ 14

struct dirent {
  ushort inum;
  char name[DIRSIZ];
};

