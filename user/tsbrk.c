// user/tsbrk.c
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

struct arg {
  int id;
  int iters;
};

static volatile int fail = 0;

static void
sbworker(void *vp)
{
  struct arg *a = (struct arg*)vp;

  for(int i = 0; i < a->iters; i++){
    char *p = sbrk(4096);
    if((long)p == -1){
      printf("tsbrk: id=%d sbrk failed\n", a->id);
      fail = 1;
      break;
    }
    // 自分のページに書いてみる
    // 先頭と末尾
    p[0] = (char)a->id;
    p[4095] = (char)(a->id + 10);

    // たまにyield代わり
    if((i % 8) == 0) sleep(1);
  }

  thread_exit(fail ? 1 : 0);
}

int
main(int argc, char **argv)
{
  int iters = 64;
  if(argc >= 2) iters = atoi(argv[1]);

  int t1=-1, t2=-1;
  int s1=-1, s2=-1;

  struct arg a1 = {.id=1, .iters=iters};
  struct arg a2 = {.id=2, .iters=iters};

  if(thread_create(&t1, sbworker, &a1) < 0){
    printf("tsbrk: create t1 failed\n");
    exit(1);
  }
  if(thread_create(&t2, sbworker, &a2) < 0){
    printf("tsbrk: create t2 failed\n");
    exit(1);
  }

  thread_join(t1, &s1);
  thread_join(t2, &s2);

  printf("tsbrk: done s1=%d s2=%d\n", s1, s2);
  exit((s1||s2) ? 1 : 0);
}