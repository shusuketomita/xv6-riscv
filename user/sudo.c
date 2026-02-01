#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

int
main(int argc, char **argv)
{
  if(argc < 2){
    fprintf(2, "usage: sudo command...\n");
    exit(1);
  }

  exec(argv[1], &argv[1]);

  // exec returns only on failure
  fprintf(2, "sudo: exec failed\n");
  exit(1);
}