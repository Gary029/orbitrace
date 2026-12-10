/*
 * orbictl - talk to orbitraced over its QNX named channel.
 * Usage: orbictl status | advise on|off | undo
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>

typedef struct {
    uint16_t type;
    uint16_t sub;
    char     arg[64];
} ctl_msg_t;
enum { CTL_STATUS = _IO_MAX + 10, CTL_ADVISE, CTL_UNDO };

int main(int argc, char **argv)
{
    ctl_msg_t m;
    memset(&m, 0, sizeof(m));
    const char *cmd = argc > 1 ? argv[1] : "status";
    if (!strcmp(cmd, "status")) m.type = CTL_STATUS;
    else if (!strcmp(cmd, "undo")) m.type = CTL_UNDO;
    else if (!strcmp(cmd, "advise") && argc > 2) { m.type = CTL_ADVISE; m.sub = !strcmp(argv[2], "on"); }
    else { fprintf(stderr, "usage: orbictl status | advise on|off | undo\n"); return 2; }

    int coid = name_open("orbitrace", 0);
    if (coid == -1) { fprintf(stderr, "orbitraced is not running (%s)\n", strerror(errno)); return 1; }
    static char reply[8192];
    if (MsgSend(coid, &m, sizeof(m), reply, sizeof(reply)) == -1) { perror("MsgSend"); return 1; }
    fputs(reply, stdout);
    name_close(coid);
    return 0;
}
