// AMINE OS terminal — native PTY bridge (JNI). Builds libamineterm.so.
// Spawns a child under a pseudo-terminal so interactive tools (msfconsole,
// vim, top, the Kali shell) work. bionic has forkpty() since API 23.
#include <jni.h>
#include <pty.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <errno.h>
#include <string.h>
#include <android/log.h>
#define LOG(...) __android_log_print(ANDROID_LOG_ERROR, "AMINEterm", __VA_ARGS__)

static char **to_argv(JNIEnv *e, jobjectArray a) {
    jsize n = a ? (*e)->GetArrayLength(e, a) : 0;
    char **v = calloc(n + 1, sizeof(char *));
    for (jsize i = 0; i < n; i++) {
        jstring s = (jstring)(*e)->GetObjectArrayElement(e, a, i);
        const char *c = (*e)->GetStringUTFChars(e, s, 0);
        v[i] = strdup(c);
        (*e)->ReleaseStringUTFChars(e, s, c);
    }
    return v;
}

// returns (pid << 32) | masterFd ; -1 on error
JNIEXPORT jlong JNICALL
Java_com_amine_os_TermSession_nStart(JNIEnv *e, jclass cls, jstring jcmd,
        jobjectArray jargv, jobjectArray jenv, jint cols, jint rows) {
    // Build argv/env and copy cmd BEFORE forkpty: JNI calls in a forked child
    // are undefined (the child dies silently). Only async-signal-safe calls
    // (putenv, execv, _exit) run after the fork.
    char **argv = to_argv(e, jargv);
    char **envp = to_argv(e, jenv);
    const char *c = (*e)->GetStringUTFChars(e, jcmd, 0);
    char *cmd = strdup(c);
    (*e)->ReleaseStringUTFChars(e, jcmd, c);

    // Manual openpty: bionic forkpty() uses TIOCGPTPEER, which this EMUI/Kirin
    // kernel rejects with ENODEV. Open the slave by its /dev/pts/N name instead.
    int master = open("/dev/ptmx", O_RDWR | O_NOCTTY);
    if (master < 0) { LOG("open ptmx failed errno=%d %s", errno, strerror(errno)); free(cmd); return -1; }
    if (grantpt(master) != 0 || unlockpt(master) != 0) { LOG("grant/unlock errno=%d", errno); close(master); free(cmd); return -1; }
    char sname[64];
    if (ptsname_r(master, sname, sizeof(sname)) != 0) { LOG("ptsname errno=%d", errno); close(master); free(cmd); return -1; }
    struct winsize ws = { (unsigned short)rows, (unsigned short)cols, 0, 0 };
    ioctl(master, TIOCSWINSZ, &ws);

    pid_t pid = fork();
    if (pid < 0) { LOG("fork failed errno=%d", errno); close(master); free(cmd); return -1; }
    if (pid == 0) {
        close(master);
        setsid();
        int slave = open(sname, O_RDWR);
        if (slave < 0) _exit(126);
        ioctl(slave, TIOCSCTTY, 0);
        dup2(slave, 0); dup2(slave, 1); dup2(slave, 2);
        if (slave > 2) close(slave);
        for (char **p = envp; *p; p++) putenv(*p);
        execv(cmd, argv);
        _exit(127);
    }
    free(cmd);
    fcntl(master, F_SETFL, fcntl(master, F_GETFL) & ~O_NONBLOCK);
    return ((jlong)pid << 32) | (jlong)(master & 0xffffffffL);
}

JNIEXPORT void JNICALL
Java_com_amine_os_TermSession_nSetSize(JNIEnv *e, jclass c, jint fd, jint cols, jint rows) {
    struct winsize ws = { (unsigned short)rows, (unsigned short)cols, 0, 0 };
    ioctl(fd, TIOCSWINSZ, &ws);
}

JNIEXPORT void JNICALL
Java_com_amine_os_TermSession_nClose(JNIEnv *e, jclass c, jint fd, jint pid) {
    if (fd >= 0) close(fd);
    if (pid > 0) { kill(pid, SIGHUP); waitpid(pid, NULL, WNOHANG); }
}
