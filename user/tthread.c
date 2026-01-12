// user/tthread.c
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

// stop flag and counters
static volatile int stop = 0;
static volatile uint64 c1 = 0;
static volatile uint64 c2 = 0;

struct worker_arg {
  int id;
  int sleep_ticks;
};

// 小さいメモリバリア（GCC builtin）
static inline void
mb(void)
{
  __sync_synchronize();
}

static void
worker(void *vp)
{
  struct worker_arg *a = (struct worker_arg*)vp;

  for(;;){
    // stop の読み取りが他コア/他スレッドで可視になるように
    mb();
    if(stop)
      break;

    if(a->id == 1) c1++;
    else          c2++;

    // たまに譲る（printfは重いので抑える）
    uint64 v = (a->id == 1 ? c1 : c2);
    if(v % 2000000ULL == 0){
      if(a->sleep_ticks > 0)
        sleep(a->sleep_ticks);
    }
  }

  // 終了ログ（多すぎると混線するので1回だけ）
  printf("tthread: worker %d exiting\n", a->id);

  thread_exit(0);
  // thread_exit は戻らない想定
  thread_exit(1);
}

int
main(int argc, char **argv)
{
  int tid1 = -1, tid2 = -1;
  int st1 = -1, st2 = -1;

  struct worker_arg a1 = {.id = 1, .sleep_ticks = 1};
  struct worker_arg a2 = {.id = 2, .sleep_ticks = 1};

  if(thread_create(&tid1, worker, &a1) < 0){
    printf("tthread: thread_create 1 failed\n");
    exit(1);
  }
  if(thread_create(&tid2, worker, &a2) < 0){
    printf("tthread: thread_create 2 failed\n");
    exit(1);
  }

  printf("tthread: created tid1=%d tid2=%d\n", tid1, tid2);

  // しばらく回す（あなたのログの通り20回出す）
  for(int i = 0; i < 20; i++){
    sleep(10);
    printf("tthread: c1=%ld c2=%ld\n", c1, c2);
  }

  // stop を立ててから join へ
  stop = 1;
  mb();
  printf("tthread: stop=1, joining...\n");

  // join 1
  printf("tthread: joining tid1=%d\n", tid1);
  if(thread_join(tid1, &st1) < 0){
    printf("tthread: join tid1 failed\n");
    exit(1);
  }
  printf("tthread: joined tid1 st1=%d\n", st1);

  // join 2
  printf("tthread: joining tid2=%d\n", tid2);
  if(thread_join(tid2, &st2) < 0){
    printf("tthread: join tid2 failed\n");
    exit(1);
  }
  printf("tthread: joined tid2 st2=%d\n", st2);

  printf("tthread: done st1=%d st2=%d c1=%ld c2=%ld\n", st1, st2, c1, c2);
  exit(0);
}