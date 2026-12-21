#pragma once
/* all return 0 on success; reply gets the daemon's answer (or an error tag) */
int hid_cmd(const char *line, char *reply, int cap);
int hid_type(const char *text, char *reply, int cap);
int hid_status(int *connected);
