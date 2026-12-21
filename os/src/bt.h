#pragma once
int  bt_running(void);
void bt_power(int on);   /* start/stop the whole stack (chip, bluetoothd, keyboard service) */
void bt_visible(int on); /* discoverable by new computers, or connectable for paired ones only */
