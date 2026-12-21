/* alm-wifi: talk to wpa_supplicant from a shell.  alm-wifi STATUS | SCAN | SCAN_RESULTS | LIST_NETWORKS ... */
#include <stdio.h>
#include <string.h>

#include "wifi.h"

int main(int argc, char **argv) {
  if (argc < 2) { fprintf(stderr, "usage: alm-wifi COMMAND [ARGS]  (wpa_supplicant control commands)\n"); return 2; }
  char cmd[512] = "", reply[8192];
  for (int i = 1; i < argc; i++) {
    if (i > 1) strncat(cmd, " ", sizeof cmd - strlen(cmd) - 1);
    strncat(cmd, argv[i], sizeof cmd - strlen(cmd) - 1);
  }
  if (wifi_request(cmd, reply, sizeof reply)) { fprintf(stderr, "alm-wifi: no answer (Wi-Fi off?)\n"); return 1; }
  fputs(reply, stdout);
  if (reply[0] && reply[strlen(reply) - 1] != '\n') putchar('\n');
  return 0;
}
