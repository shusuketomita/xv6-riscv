#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"
#include "kernel/fs.h"
#include "kernel/fcntl.h"

int __ls_longfmt = 0;

static void
mode_str(ushort mode, short type, char out[11])
{
  out[0] = (type == T_DIR) ? 'd' : '-';
  out[1] = (mode & MODE_IRUSR) ? 'r' : '-';
  out[2] = (mode & MODE_IWUSR) ? 'w' : '-';
  out[3] = (mode & MODE_IXUSR) ? 'x' : '-';
  out[4] = '-'; // no group
  out[5] = '-';
  out[6] = '-';
  out[7] = (mode & MODE_IROTH) ? 'r' : '-';
  out[8] = (mode & MODE_IWOTH) ? 'w' : '-';
  out[9] = (mode & MODE_IXOTH) ? 'x' : '-';
  out[10] = 0;
  // setuid 표시: owner x の位置に s
  if(mode & MODE_SUID){
    out[3] = (out[3] == 'x') ? 's' : 'S';
  }
}


char*
fmtname(char *path)
{
  static char buf[DIRSIZ+1];
  char *p;

  // Find first character after last slash.
  for(p=path+strlen(path); p >= path && *p != '/'; p--)
    ;
  p++;

  // Return blank-padded name.
  if(strlen(p) >= DIRSIZ)
    return p;
  memmove(buf, p, strlen(p));
  memset(buf+strlen(p), ' ', DIRSIZ-strlen(p));
  return buf;
}

void
ls(char *path)
{
  char buf[512], *p;
  int fd;
  struct dirent de;
  struct stat st;
  int longfmt = __ls_longfmt;

  if((fd = open(path, O_RDONLY)) < 0){
    fprintf(2, "ls: cannot open %s\n", path);
    return;
  }

  if(fstat(fd, &st) < 0){
    fprintf(2, "ls: cannot stat %s\n", path);
    close(fd);
    return;
  }

  switch(st.type){
  case T_DEVICE:
  case T_FILE:
    // printf("%s %d %d %d\n", fmtname(path), st.type, st.ino, (int) st.size);
    if(longfmt){
      char m[11];
      mode_str(st.mode, st.type, m);
      printf("%s %d %d %d %d %s\n", m, st.uid, st.nlink, st.ino, (int)st.size, fmtname(path));
    } else
      printf("%s %d %d %d\n", fmtname(path), st.type, st.ino, (int)st.size);
    break;

  case T_DIR:
    if(strlen(path) + 1 + DIRSIZ + 1 > sizeof buf){
      printf("ls: path too long\n");
      break;
    }
    strcpy(buf, path);
    p = buf+strlen(buf);
    *p++ = '/';
    while(read(fd, &de, sizeof(de)) == sizeof(de)){
      if(de.inum == 0)
        continue;
      memmove(p, de.name, DIRSIZ);
      p[DIRSIZ] = 0;
      if(stat(buf, &st) < 0){
        printf("ls: cannot stat %s\n", buf);
        continue;
      }
      // printf("%s %d %d %d\n", fmtname(buf), st.type, st.ino, (int) st.size);
      if(longfmt){
        char m[11];
        mode_str(st.mode, st.type, m);
        printf("%s %d %d %d %d %s\n", m, st.uid, st.nlink, st.ino, (int)st.size, fmtname(buf));
      } else{
        printf("%s %d %d %d\n", fmtname(buf), st.type, st.ino, (int)st.size);
     }
    }
    break;
  }
  close(fd);
}

int
main(int argc, char *argv[])
{

  // if(argc < 2){
  //   ls(".");
  //   exit(0);
  // }
  int longfmt = 0;
  int i = 1;
  if(argc >= 2 && strcmp(argv[1], "-l") == 0){
    longfmt = 1;
    i = 2;
  }
  
  __ls_longfmt = longfmt;

  if(i >= argc){
    ls(".");
    exit(0);
  }

  for(; i<argc; i++)
    ls(argv[i]);
  exit(0);
}

