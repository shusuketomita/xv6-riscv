#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

static void
chomp(char *s)
{
  int n = strlen(s);
  if(n > 0 && s[n-1] == '\n')
    s[n-1] = 0;
}

static int
auth(const char *user, const char *pass, int *out_uid)
{
  // Minimal hard-coded database:
  // root / root  -> uid 0
  // user / user  -> uid 1
  if(strcmp(user, "root") == 0 && strcmp(pass, "root") == 0){
    *out_uid = 0;
    return 1;
  }
  if(strcmp(user, "user") == 0 && strcmp(pass, "user") == 0){
    *out_uid = 1;
    return 1;
  }
  return 0;
}

int
main(void)
{
  char user[32];
  char pass[32];

  for(;;){
    printf("username: ");
    if(gets(user, sizeof(user)) == 0)
      continue;
    chomp(user);

    printf("password: ");
    if(gets(pass, sizeof(pass)) == 0)
      continue;
    chomp(pass);

    int uid;
    if(auth(user, pass, &uid)){
      // switch identity, then exec shell
      if(setuid(uid) < 0){
        printf("login: setuid failed\n");
        // Stay in login loop
        continue;
      }
      char *argv[] = { "sh", 0 };
      exec("sh", argv);
      // If exec fails:
      printf("login: exec sh failed\n");
    } else {
      printf("login incorrect\n");
    }
  }
}