/* PID-1 init for the Renode Linux UIO run: exec the hello-world client
 * against /dev/uio0, report its exit status on the console, power off.
 * Framebuffer: reserved-memory node at 0x8F000000 (16 MiB), see the DTS
 * patch in docs/linux-uio-renode.md. */
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/wait.h>
#include <unistd.h>

/* Raw-write console marker: bypasses stdio buffering entirely. Kernel
 * PID-1 fds point at /dev/console; if that open failed or stdio is
 * fully buffered (non-tty), printf output is silently lost while a
 * direct write() to a fresh /dev/console fd still reaches the UART. */
static void marker(const char *s) {
    int fd = open("/dev/console", O_WRONLY);
    if (fd >= 0) {
        ssize_t r = write(fd, s, strlen(s));
        (void)r;
        close(fd);
    }
    ssize_t r = write(1, s, strlen(s)); /* inherited stdout, unbuffered */
    (void)r;
}

int main(void) {
    /* Embedded-initramfs boot skips prepare_namespace(), so the kernel
     * never mounts devtmpfs on /dev (do_mounts.c): /dev would contain
     * only the cpio console/null nodes and /dev/uio0 would not exist.
     * Mount it ourselves; devtmpfs recreates console/null/uio nodes. */
    if (mount("devtmpfs", "/dev", "devtmpfs", 0, NULL) < 0)
        marker("INIT: devtmpfs mount FAILED\n");
    marker("INIT: alive (raw write)\n");
    printf("INIT: starting uio_hello\n");
    fflush(stdout);
    pid_t p = fork();
    if (p == 0) {
        execl("/uio_hello", "uio_hello", "/dev/uio0", "0x8F000000", (char *)0);
        marker("INIT: execl uio_hello FAILED\n");
        _exit(127);
    }
    int st = 0;
    char buf[64];
    if (p < 0 || waitpid(p, &st, 0) < 0) {
        marker("INIT: fork/wait failed (raw)\n");
        printf("INIT: fork/wait failed\n");
    } else if (WIFEXITED(st)) {
        snprintf(buf, sizeof(buf), "INIT_RESULT exit=%d\n", WEXITSTATUS(st));
        marker(buf);
        printf("INIT_RESULT exit=%d\n", WEXITSTATUS(st));
    } else {
        snprintf(buf, sizeof(buf), "INIT_RESULT signaled=%d\n", WTERMSIG(st));
        marker(buf);
        printf("INIT_RESULT signaled=%d\n", WTERMSIG(st));
    }
    fflush(stdout);
    marker("INIT: powering off\n");
    reboot(RB_POWER_OFF);
    for (;;) pause();
    return 0;
}
