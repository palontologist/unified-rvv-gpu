/* PID-1 init for the Renode Linux UIO run: exec the hello-world client
 * against /dev/uio0, report its exit status on the console, power off.
 * Framebuffer: reserved-memory node at 0x8F000000 (16 MiB), see the DTS
 * patch in docs/linux-uio-renode.md. */
#include <stdio.h>
#include <sys/reboot.h>
#include <sys/wait.h>
#include <unistd.h>

int main(void) {
    printf("INIT: starting uio_hello\n");
    fflush(stdout);
    pid_t p = fork();
    if (p == 0) {
        execl("/uio_hello", "uio_hello", "/dev/uio0", "0x8F000000", (char *)0);
        _exit(127);
    }
    int st = 0;
    if (p < 0 || waitpid(p, &st, 0) < 0) {
        printf("INIT: fork/wait failed\n");
    } else if (WIFEXITED(st)) {
        printf("INIT_RESULT exit=%d\n", WEXITSTATUS(st));
    } else {
        printf("INIT_RESULT signaled=%d\n", WTERMSIG(st));
    }
    fflush(stdout);
    reboot(RB_POWER_OFF);
    for (;;) pause();
    return 0;
}
