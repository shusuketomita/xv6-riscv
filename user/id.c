#include "kernel/types.h"
#include "user/user.h"

int
main(void)
{
  printf("uid=%d euid=%d\n", getuid(), geteuid());
  exit(0);
}