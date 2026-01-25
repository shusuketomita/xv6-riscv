// user/t_gotvar.c
#include "kernel/types.h"
#include "user/user.h"

extern int g;   // libg.so にある変数

int
main(void)
{
  // g を読む/書く（GOT 経由のアドレス解決を発生させたい）
  printf("g(before)=%d\n", g);
  g += 1;
  printf("g(after)=%d\n", g);
  exit(0);
}