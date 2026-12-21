/* Bluetooth power and visibility, driving the boot scripts. */
#include "bt.h"

#include <stdlib.h>
#include <unistd.h>

/* no fork: bluetoothd's init-style socket exists only while the stack runs */
int bt_running(void) { return access("/dev/socket/bluetooth", F_OK) == 0 && access("/sys/class/bluetooth/hci0", F_OK) == 0; }

void bt_power(int on) {
  /* run detached: bring-up takes a few seconds and must not block the UI */
  system(on ? "/data/alm/bin/alm-run -d -l /tmp/alm/bt.log -- /system/bin/sh /data/alm/bin/bt-up.sh"
            : "/system/bin/sh /data/alm/bin/bt-down.sh");
}

void bt_visible(int on) {
  system(on ? "/data/alm/bin/alm-hci scan 3 >/dev/null 2>&1" : "/data/alm/bin/alm-hci scan 2 >/dev/null 2>&1");
}
