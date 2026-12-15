#include <stdio.h>
#include <string.h>

/* Userspace shell source; userspace stdio and startup are still needed. */
int main(void) {
    while (1) {
prompt:
        printf("> ");
        char cmdline[128];
        for (unsigned i = 0;; i++) {
            char ch = getchar();
            putchar(ch);
            if (i == sizeof(cmdline) - 1) {
                printf("command line too long\n");
                goto prompt;
            } else if (ch == '\r') {
                printf("\n");
                cmdline[i] = '\0';
                break;
            } else {
                cmdline[i] = ch;
            }
        }

        if (strcmp(cmdline, "hello") == 0)
            printf("Hello world from shell!\n");
        else
            printf("unknown command: %s\n", cmdline);
    }
}
