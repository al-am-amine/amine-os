/* Client for the Bluetooth keyboard daemon (pocket-hidd, abstract socket @pocket-hid). */
#include "hid.h"

#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

int hid_cmd(const char *line, char *reply, int cap) {
  reply[0] = 0;
  int s = socket(AF_UNIX, SOCK_STREAM, 0);
  if (s < 0) return -1;
  struct sockaddr_un a;
  memset(&a, 0, sizeof a);
  a.sun_family = AF_UNIX;
  const char *n = "pocket-hid";
  memcpy(a.sun_path + 1, n, strlen(n));
  if (connect(s, (struct sockaddr *)&a, offsetof(struct sockaddr_un, sun_path) + 1 + strlen(n)) < 0) {
    close(s);
    snprintf(reply, cap, "ERR no-daemon");
    return -1;
  }
  size_t L = strlen(line), off = 0;
  while (off < L) {
    ssize_t w = write(s, line + off, L - off);
    if (w <= 0) break;
    off += w;
  }
  /* typing is ~16 ms per character on the daemon side */
  struct pollfd p = {s, POLLIN, 0};
  int got = 0;
  if (poll(&p, 1, 30000) > 0) {
    got = read(s, reply, cap - 1);
    if (got < 0) got = 0;
  }
  reply[got] = 0;
  while (got && (reply[got - 1] == '\n' || reply[got - 1] == '\r')) reply[--got] = 0;
  close(s);
  return strncmp(reply, "OK", 2) ? -1 : 0;
}

int hid_type(const char *text, char *reply, int cap) {
  static char line[8192];
  int k = snprintf(line, sizeof line, "TYPE ");
  for (const unsigned char *p = (const unsigned char *)text; *p && k < (int)sizeof line - 4; p++) k += sprintf(line + k, "%02x", *p);
  line[k++] = '\n';
  line[k] = 0;
  int r = hid_cmd(line, reply, cap);
  memset(line, 0, sizeof line); /* the secret was in here */
  return r;
}

int hid_status(int *connected) {
  char r[96] = "";
  *connected = 0;
  if (hid_cmd("STATUS\n", r, sizeof r)) return -1;
  *connected = strlen(r) > 3 && r[3] == '1';
  return 0;
}
