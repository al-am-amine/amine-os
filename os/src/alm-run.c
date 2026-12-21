/* alm-run: start a daemon the way Android init would, without init.
 *   alm-run [-d] [-l LOG] [-s NAME[:MODE]]... -- PROG ARGS...
 * -s  create /dev/socket/NAME (stream, MODE octal, default 0666) and pass
 *     it as ANDROID_SOCKET_NAME=<fd>, like init's "socket" option.
 * -d  detach: new session, ignore SIGHUP, survive the adb shell that started it.
 * -l  send stdout/stderr to LOG (default /dev/null when detached).
 * -r  respawn: start the program again whenever it exits (2 s apart, backing
 *     off to 60 s if it keeps dying at once); each exit is logged with its cause.
 * -g  supplementary groups, e.g. 1002,3001,3002 (Android "paranoid network"
 *     only lets net_bt_admin/net_bt/inet members open those sockets). */
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <grp.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int mksock(const char *spec) {
  char name[64];
  int mode = 0666;
  const char *c = strchr(spec, ':');
  size_t n = c ? (size_t)(c - spec) : strlen(spec);
  if (n >= sizeof name) n = sizeof name - 1;
  memcpy(name, spec, n);
  name[n] = 0;
  if (c) mode = strtol(c + 1, 0, 8);
  int s = socket(AF_UNIX, SOCK_STREAM, 0);
  if (s < 0) return -1;
  struct sockaddr_un a;
  memset(&a, 0, sizeof a);
  a.sun_family = AF_UNIX;
  snprintf(a.sun_path, sizeof a.sun_path, "/dev/socket/%s", name);
  mkdir("/dev/socket", 0755);
  unlink(a.sun_path);
  if (bind(s, (struct sockaddr *)&a, sizeof a) < 0) { perror(a.sun_path); return -1; }
  chmod(a.sun_path, mode);
  char env[96], val[16];
  snprintf(env, sizeof env, "ANDROID_SOCKET_%s", name);
  snprintf(val, sizeof val, "%d", s);
  setenv(env, val, 1);
  return s; /* no CLOEXEC: the child inherits it */
}

int main(int argc, char **argv) {
  int detach = 0, respawn = 0, i = 1;
  const char *log = 0;
  for (; i < argc && strcmp(argv[i], "--"); i++) {
    if (!strcmp(argv[i], "-d")) detach = 1;
    else if (!strcmp(argv[i], "-r")) respawn = 1;
    else if (!strcmp(argv[i], "-l") && i + 1 < argc) log = argv[++i];
    else if (!strcmp(argv[i], "-g") && i + 1 < argc) {
      gid_t g[16];
      int n = 0;
      for (char *p = argv[++i]; *p && n < 16;) {
        g[n++] = strtoul(p, &p, 10);
        if (*p == ',') p++;
      }
      if (setgroups(n, g)) { perror("setgroups"); return 1; }
    }
    else if (!strcmp(argv[i], "-s") && i + 1 < argc) { if (mksock(argv[++i]) < 0) return 1; }
    else { fprintf(stderr, "alm-run: bad option %s\n", argv[i]); return 2; }
  }
  if (i + 1 >= argc) { fprintf(stderr, "usage: alm-run [-d] [-l log] [-s name[:mode]]... -- prog args\n"); return 2; }
  if (detach) {
    signal(SIGHUP, SIG_IGN); /* before fork: the adb session may hang up at once */
    if (fork() > 0) return 0;
    setsid();
    if (fork() > 0) _exit(0); /* double fork: never reacquire a terminal */
    if (!log) log = "/dev/null";
  }
  if (log) {
    int f = open(log, O_WRONLY | O_CREAT | O_APPEND, 0644);
    int nul = open("/dev/null", O_RDONLY);
    if (nul >= 0) dup2(nul, 0);
    if (f >= 0) { dup2(f, 1); dup2(f, 2); }
  }
  setenv("LD_LIBRARY_PATH", "/system/lib", 0);
  setenv("ANDROID_ROOT", "/system", 0);
  setenv("ANDROID_DATA", "/data", 0);
  for (int delay = 2; respawn;) { /* supervisor: the parent watches, a child runs */
    time_t t0 = time(0);
    pid_t pid = fork();
    if (pid == 0) break;
    if (pid < 0) { sleep(5); continue; }
    int st = 0;
    while (waitpid(pid, &st, 0) < 0) {}
    time_t now = time(0);
    char ts[16];
    strftime(ts, sizeof ts, "%H:%M:%S", localtime(&now));
    if (WIFSIGNALED(st)) fprintf(stderr, "%s alm-run: %s killed by signal %d, restarting\n", ts, argv[i + 1], WTERMSIG(st));
    else fprintf(stderr, "%s alm-run: %s exited with %d, restarting\n", ts, argv[i + 1], WEXITSTATUS(st));
    delay = now - t0 > 30 ? 2 : delay * 2 > 60 ? 60 : delay * 2; /* a crash loop backs off */
    sleep(delay);
  }
  execv(argv[i + 1], argv + i + 1);
  perror(argv[i + 1]);
  return 127;
}
