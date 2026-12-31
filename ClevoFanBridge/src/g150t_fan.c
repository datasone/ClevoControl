/*
 * g150t-fan - user space tool for ClevoFanBridge.kext (G150T / N15XSD)
 *
 * Talks to the kernel control "moe.datasone.clevocontrol.ctl".
 * Read-only commands are safe; write commands change EC fan policy and may
 * cause overheating if parameters are inappropriate.
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <sys/kern_control.h>
#include <sys/kern_event.h>

#define CTL_NAME "moe.datasone.clevocontrol.ctl"

struct FanBridgeRequest {
    uint32_t arg0, arg1, arg2;
};

struct FanBridgeReply {
    uint32_t status;
    uint32_t type;   /* 0 none, 1 integer, 2 buffer, 3 package */
    uint32_t count;
    uint8_t  data[256];
};

static int gFd = -1;

static int ctl_open(void)
{
    struct ctl_info info;
    struct sockaddr_ctl addr;

    gFd = socket(PF_SYSTEM, SOCK_DGRAM, SYSPROTO_CONTROL);
    if (gFd < 0) {
        perror("socket(PF_SYSTEM)");
        return -1;
    }
    memset(&info, 0, sizeof(info));
    strlcpy(info.ctl_name, CTL_NAME, sizeof(info.ctl_name));
    if (ioctl(gFd, CTLIOCGINFO, &info) != 0) {
        fprintf(stderr, "Cannot find kernel control '%s' (is ClevoFanBridge.kext loaded? errno=%d)\n",
                CTL_NAME, errno);
        close(gFd); gFd = -1;
        return -1;
    }
    memset(&addr, 0, sizeof(addr));
    addr.sc_len = sizeof(addr);
    addr.sc_family = AF_SYSTEM;
    addr.ss_sysaddr = AF_SYS_CONTROL;
    addr.sc_id = info.ctl_id;
    addr.sc_unit = 0;
    if (connect(gFd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        perror("connect (need root?)");
        close(gFd); gFd = -1;
        return -1;
    }
    struct timeval tv = { 3, 0 };
    setsockopt(gFd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    return 0;
}

static int wmb(uint32_t arg0, uint32_t arg1, uint32_t arg2, struct FanBridgeReply *rep)
{
    struct FanBridgeRequest req = { arg0, arg1, arg2 };
    memset(rep, 0, sizeof(*rep));
    if (send(gFd, &req, sizeof(req), 0) != (ssize_t)sizeof(req)) {
        perror("send");
        return -1;
    }
    ssize_t n = recv(gFd, rep, sizeof(*rep), 0);
    if (n < (ssize_t)sizeof(*rep)) {
        fprintf(stderr, "recv returned %zd bytes (kernel reply timeout or no WMBB response)\n", n);
        return -1;
    }
    if (rep->status != 0) {
        fprintf(stderr, "WMBB(%u, 0x%02X, 0x%08X) failed: errno %u\n", arg0, arg1, arg2, rep->status);
        return -1;
    }
    return 0;
}

static uint64_t get_u64(const uint8_t *p)
{
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)p[i] << (8 * i);
    return v;
}

static void dump_reply(const char *label, const struct FanBridgeReply *r)
{
    printf("  %-22s type=%u count=%u: ", label, r->type, r->count);
    if (r->type == 1 && r->count >= 1) {
        printf("0x%016llX (%llu)\n",
               (unsigned long long)get_u64(r->data),
               (unsigned long long)get_u64(r->data));
    } else if (r->type == 2 || r->type == 3) {
        for (uint32_t i = 0; i < r->count && i < 64; i++) {
            printf("%02X ", r->data[i]);
        }
        if (r->count > 64) printf("...");
        printf("\n");
    } else {
        printf("(no data)\n");
    }
}

static void parse_pk0c(const uint8_t *b, uint32_t n)
{
    if (n < 8) { printf("  PK0C buffer too short (%u bytes)\n", n); return; }
    for (int i = 0; i < 3; i++) {
        uint32_t off = 2 + 2 * i;
        uint32_t period = ((uint32_t)b[off] << 8) | b[off + 1];
        if (period == 0 || period > 0x7FFF) {
            printf("  Fan %d: -- (raw period %u)\n", i + 1, period);
        } else {
            printf("  Fan %d: %.0f RPM (raw period %u, duty byte 0x%02X)\n",
                   i + 1, 2156250.0 / period, period,
                   (n > (uint32_t)(0x10 + 3 * i) ? b[0x10 + 3 * i] : 0));
        }
    }
}

static void usage(void)
{
    printf("g150t-fan - Clevo WMBB fan tool for G150T / N15XSD (macOS)\n\n");
    printf("Usage: sudo g150t-fan <command> [args]\n\n");
    printf("  ping                  Echo self-test of kern_ctl transport (never touches ACPI/EC)\n");
    printf("Read-only (safe):\n");
    printf("  probe                 Probe firmware WMBB commands (0x0C, 0x0D, 0x63, 0x64)\n");
    printf("  status                Read fan RPM / duty (PK0C or FANINFO)\n");
    printf("\nWrite (changes EC fan policy, use with care):\n");
    printf("  auto                  Restore firmware automatic fan control\n");
    printf("  max                   Set fans to maximum (short test only)\n");
    printf("  curve START STOP PCT  Legacy Clevo curve, e.g. curve 45 65 75\n");
    printf("  raw A0 A1 A2          Raw WMBB call in hex (experts only)\n");
    printf("\nExamples:\n");
    printf("  sudo ./g150t-fan probe\n");
    printf("  sudo ./g150t-fan status\n");
    printf("  sudo ./g150t-fan auto\n");
}

int main(int argc, char **argv)
{
    if (argc < 2 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "help") == 0) {
        usage();
        return 0;
    }
    if (geteuid() != 0) {
        fprintf(stderr, "Error: this tool requires root (sudo).\n");
        return 1;
    }
    if (ctl_open() != 0) return 1;

    const char *cmd = argv[1];
    struct FanBridgeReply r;
    int rc = 0;

    if (strcmp(cmd, "ping") == 0) {
        if (wmb(0, 0xDEADBEEFu, 0x12345678u, &r) == 0) {
            uint64_t v = get_u64(r.data);
            const uint64_t expect = 0xEDCBA987ULL;
            if (r.type == 1 && r.count == 1 && v == expect) {
                printf("PING OK: kern_ctl round-trip verified (reply=0x%llX)\n", (unsigned long long)v);
            } else {
                printf("PING MISMATCH: type=%u count=%u value=0x%llX (expected 0x%llX)\n",
                       r.type, r.count, (unsigned long long)v, (unsigned long long)expect);
                rc = 3;
            }
        } else rc = 1;
    } else if (strcmp(cmd, "probe") == 0) {
        printf("Probing WMBB commands (read-only)...\n");
        uint32_t cmds[]   = { 0x0C, 0x0D, 0x63, 0x64, 0x6E };
        const char *labels[] = { "PK0C status", "PK0D table", "FANINFO1", "FANINFO2", "FANINFO3" };
        for (unsigned i = 0; i < sizeof(cmds)/sizeof(cmds[0]); i++) {
            if (wmb(0, cmds[i], 0, &r) == 0) {
                printf("  %-14s (0x%02X): ", labels[i], cmds[i]);
                if (r.type == 2 || r.type == 3) {
                    for (uint32_t j = 0; j < r.count && j < 32; j++) printf("%02X ", r.data[j]);
                    if (r.count > 32) printf("...");
                } else if (r.type == 1) {
                    printf("0x%llX", (unsigned long long)get_u64(r.data));
                } else printf("(empty)");
                printf("\n");
            }
        }
    } else if (strcmp(cmd, "status") == 0) {
        if (wmb(0, 0x0C, 0, &r) == 0 && (r.type == 2 || r.type == 3) && r.count >= 8) {
            printf("PK0C fan status:\n");
            parse_pk0c(r.data, r.count);
        } else if (wmb(0, 0x63, 0, &r) == 0) {
            printf("FANINFO1 response:\n");
            dump_reply("0x63", &r);
        } else {
            fprintf(stderr, "No supported fan status command responded. Your EC firmware may use another interface.\n");
            rc = 2;
        }
    } else if (strcmp(cmd, "auto") == 0) {
        /* Legacy ClevoControl auto sequence (0x79/0x01000000 also equals SCMD fan mode 0) */
        if (wmb(0, 0x79, 0x01000000u, &r) == 0 &&
            wmb(0, 0x79, 0x07000000u, &r) == 0) {
            printf("Sent fan auto / restore-default commands.\n");
        } else rc = 1;
    } else if (strcmp(cmd, "max") == 0) {
        printf("WARNING: setting fans to 100%% for 10 seconds. Press Ctrl-C now to abort.\n");
        sleep(3);
        if (wmb(0, 0x79, 0x01000001u, &r) == 0)
            printf("Sent SCMD fan mode 1 (max). Remember to run 'auto' afterwards.\n");
        else rc = 1;
    } else if (strcmp(cmd, "curve") == 0) {
        if (argc < 5) { usage(); return 1; }
        int st = atoi(argv[2]), sp = atoi(argv[3]), pct = atoi(argv[4]);
        if (st < 30 || st > 95 || sp <= st || sp > 100 || pct < 20 || pct > 100) {
            fprintf(stderr, "Invalid curve: require 30<=START<STOP<=100, 20<=PCT<=100\n");
            return 1;
        }
        uint32_t arg2 = 0x07000000u | ((uint32_t)pct << 16) | ((uint32_t)sp << 8) | (uint32_t)st;
        if (wmb(0, 0x79, arg2, &r) == 0)
            printf("Sent legacy curve: start=%dC stop=%dC max=%d%% (0x%08X)\n", st, sp, pct, arg2);
        else rc = 1;
    } else if (strcmp(cmd, "raw") == 0) {
        if (argc < 5) { usage(); return 1; }
        uint32_t a0 = (uint32_t)strtoul(argv[2], NULL, 16);
        uint32_t a1 = (uint32_t)strtoul(argv[3], NULL, 16);
        uint32_t a2 = (uint32_t)strtoul(argv[4], NULL, 16);
        printf("WARNING: raw WMBB(0x%X, 0x%X, 0x%X) may alter EC state.\n", a0, a1, a2);
        if (wmb(a0, a1, a2, &r) == 0) dump_reply("reply", &r);
        else rc = 1;
    } else {
        fprintf(stderr, "Unknown command: %s\n\n", cmd);
        usage();
        rc = 1;
    }

    close(gFd);
    return rc;
}
