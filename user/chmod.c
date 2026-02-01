#include "kernel/types.h"
#include "user/user.h"

static int
oct(const char *s)
{
  int x = 0;
  while(*s){
    if(*s < '0' || *s > '7')
      return -1;
    x = (x<<3) + (*s - '0');
    s++;
  }
  return x;
}

int
main(int argc, char **argv)
{
  if(argc != 3){
    fprintf(2, "usage: chmod MODE PATH\n");
    exit(1);
  }

  int mode = oct(argv[1]);
  if(mode < 0){
    fprintf(2, "chmod: MODE must be octal like 0755 or 4755\n");
    exit(1);
  }

  if(chmod(argv[2], mode) < 0){
    fprintf(2, "chmod: failed\n");
    exit(1);
  }

  exit(0);
}