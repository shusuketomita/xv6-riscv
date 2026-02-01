#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"

uint64
sys_exit(void)
{
  int n;
  argint(0, &n);
  exit(n);
  return 0;  // not reached
}

uint64
sys_getpid(void)
{
  return myproc()->grp->pid;
}

uint64
sys_fork(void)
{
  return fork();
}

uint64
sys_wait(void)
{
  uint64 p;
  argaddr(0, &p);
  return wait(p);
}

uint64
sys_sbrk(void)
{
  int n;
  argint(0, &n);

  struct proc *p = myproc();
  struct pgroup *g = p->grp;

  uint64 addr;

  acquire(&g->lock);
  addr = g->sz;

  if(n > 0){
    if(g->sz + n > TRAPFRAME){
      release(&g->lock);
      return (uint64)-1;
    }
    uint64 newsz = uvmalloc(g->pagetable, g->sz, g->sz + n, PTE_W);
    if(newsz == 0){
      release(&g->lock);
      return (uint64)-1;
    }
    g->sz = newsz;
  } else if(n < 0){
    g->sz = uvmdealloc(g->pagetable, g->sz, g->sz + n);
  }

  release(&g->lock);
  return addr;
}

uint64
sys_sleep(void)
{
  int n;
  uint ticks0;

  argint(0, &n);
  if(n < 0)
    n = 0;
  acquire(&tickslock);
  ticks0 = ticks;
  while(ticks - ticks0 < n){
    if(killed(myproc())){
      release(&tickslock);
      return -1;
    }
    sleep(&ticks, &tickslock);
  }
  release(&tickslock);
  return 0;
}

uint64
sys_kill(void)
{
  int pid;

  argint(0, &pid);
  return kill(pid);
}

// return how many clock tick interrupts have occurred
// since start.
uint64
sys_uptime(void)
{
  uint xticks;

  acquire(&tickslock);
  xticks = ticks;
  release(&tickslock);
  return xticks;
}

int thread_create(int *utid, void (*start)(void*), void *arg);
void thread_exit(int status);
int thread_join(int tid, int *ustatus);

uint64
sys_thread_create(void)
{
  uint64 start, arg;
  int *tid;

  argaddr(0, (uint64*)&tid);
  argaddr(1, &start);
  argaddr(2, &arg);

  return thread_create(tid, (void(*)(void*))start, (void*)arg);
}

uint64
sys_thread_exit(void)
{
  int status;
  argint(0, &status);
  thread_exit(status);
  return 0;
}

uint64
sys_thread_join(void)
{
  int tid;
  uint64 status;
  argint(0, &tid);
  argaddr(1, &status);
  return thread_join(tid, (int*)status);
}

uint64
sys_setuid(void)
{
  int uid;
  struct proc* p = myproc();

  argint(0, &uid);

  if(p->grp->euid!=0){
    return -1;
  }

  p->grp->uid = uid;
  p->grp->euid = uid;
  return 0;  
}

uint64
sys_getuid(void)
{
  return myproc()->grp->uid;
}

uint64
sys_geteuid(void)
{
  return myproc()->grp->euid;
}

