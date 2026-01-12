// user/tblock.c
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

static int fds[2];
static volatile int ready = 0;

static void
reader(void *arg)
{
  (void)arg;
  char ch;

  printf("tblock: reader: blocking on read...\n");
  ready = 1;

  // ここでブロックするはず（誰も書かない間）
  int n = read(fds[0], &ch, 1);

  printf("tblock: reader: read returned n=%d ch=%c\n", n, ch);
  thread_exit(0);
}

static void
spinner(void *arg)
{
  (void)arg;
  // readerがreadに入るまで待つ（雑でOK）
  while(!ready) sleep(1);

  for(int i = 0; i < 50; i++){
    printf(".");
    sleep(2);
  }
  printf("\n");

  // ここで reader を解除
  char x = 'X';
  write(fds[1], &x, 1);

  thread_exit(0);
}

int
main(int argc, char **argv)
{
  if(pipe(fds) < 0){
    printf("tblock: pipe failed\n");
    exit(1);
  }

  int tr=-1, ts=-1;
  int sr=-1, ss=-1;

  if(thread_create(&tr, reader, 0) < 0){
    printf("tblock: thread_create reader failed\n");
    exit(1);
  }
  if(thread_create(&ts, spinner, 0) < 0){
    printf("tblock: thread_create spinner failed\n");
    exit(1);
  }

  thread_join(tr, &sr);
  thread_join(ts, &ss);

  printf("tblock: done sr=%d ss=%d\n", sr, ss);
  exit(0);
}