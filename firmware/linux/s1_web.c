/* S1_WEB.ELF: Standalone Zero-Dependency ARMv7 Linux HTTP + Shared-Memory Daemon
 * for Lutista+ REMOTE.S1P (DC-S1 V2.40).
 *
 * Features:
 *   - 256 KiB streaming transfer window + HTTP Range (206 Partial Content) for fast
 *     RAW/MOV video download & inline browser playback.
 *   - Camera AP mode (custom SSID/pass) + External 5 GHz/2.4 GHz STA mode (wpa_supplicant + dhcpcd)
 *     with live IPv4 reporting back to camera LCD via SIOCGIFADDR.
 *   - Full REST API for Lutista+ UI reflection (/api/ui/tree, /api/ui/set, /api/kv/flush),
 *     file management, Wi-Fi settings, and live dmesg.
 *   - Built-in offline mobile-first 4-tab Web UI (Controls / LUTs / Files / System) with
 *     automatic 8.3 filename sanitization + LUT LIST.TXT auto-management.
 */
#include <stdint.h>
#include "s1_linux_bridge_abi.h"

/* ---------- ARM EABI Linux syscall numbers ---------- */
#define __NR_exit        1
#define __NR_fork        2
#define __NR_read        3
#define __NR_write       4
#define __NR_open        5
#define __NR_close       6
#define __NR_execve      11
#define __NR_getpid      20
#define __NR_kill        37
#define __NR_ioctl       54
#define __NR_setsid      66
#define __NR_syslog      103
#define __NR_wait4       114
#define __NR_sched_yield 158
#define __NR_nanosleep   162
#define __NR_poll        168
#define __NR_mmap2       192
#define __NR_socket      281
#define __NR_bind        282
#define __NR_listen      284
#define __NR_accept      285
#define __NR_send        289
#define __NR_recv        291
#define __NR_setsockopt  294

#define O_WRONLY         1
#define O_RDWR           2
#define O_CREAT          0x40
#define O_TRUNC          0x200
#define O_SYNC           0x101000
#define PROT_READ        1
#define PROT_WRITE       2
#define MAP_SHARED       1

#define AF_INET          2
#define SOCK_STREAM      1
#define SOCK_DGRAM       2
#define SOL_SOCKET       1
#define IPPROTO_TCP      6
#define TCP_NODELAY      1
#define SO_REUSEADDR     2
#define SO_SNDBUF        7
#define SO_RCVTIMEO      20
#define SO_SNDTIMEO      21
#define MSG_NOSIGNAL     0x4000
#define POLLIN           0x0001
#define SIOCGIFADDR      0x8915

static inline long sc0(long nr) {
    register long r7 __asm__("r7") = nr;
    register long r0 __asm__("r0");
    __asm__ volatile("svc #0" : "=r"(r0) : "r"(r7) : "memory");
    return r0;
}
static inline long sc1(long nr, long a0) {
    register long r7 __asm__("r7") = nr;
    register long r0 __asm__("r0") = a0;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7) : "memory");
    return r0;
}
static inline long sc2(long nr, long a0, long a1) {
    register long r7 __asm__("r7") = nr;
    register long r0 __asm__("r0") = a0;
    register long r1 __asm__("r1") = a1;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7), "r"(r1) : "memory");
    return r0;
}
static inline long sc3(long nr, long a0, long a1, long a2) {
    register long r7 __asm__("r7") = nr;
    register long r0 __asm__("r0") = a0;
    register long r1 __asm__("r1") = a1;
    register long r2 __asm__("r2") = a2;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2) : "memory");
    return r0;
}
static inline long sc4(long nr, long a0, long a1, long a2, long a3) {
    register long r7 __asm__("r7") = nr;
    register long r0 __asm__("r0") = a0;
    register long r1 __asm__("r1") = a1;
    register long r2 __asm__("r2") = a2;
    register long r3 __asm__("r3") = a3;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2), "r"(r3) : "memory");
    return r0;
}
static inline long sc5(long nr, long a0, long a1, long a2, long a3, long a4) {
    register long r7 __asm__("r7") = nr;
    register long r0 __asm__("r0") = a0;
    register long r1 __asm__("r1") = a1;
    register long r2 __asm__("r2") = a2;
    register long r3 __asm__("r3") = a3;
    register long r4 __asm__("r4") = a4;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2), "r"(r3), "r"(r4) : "memory");
    return r0;
}
static inline long sc6(long nr, long a0, long a1, long a2, long a3, long a4, long a5) {
    register long r7 __asm__("r7") = nr;
    register long r0 __asm__("r0") = a0;
    register long r1 __asm__("r1") = a1;
    register long r2 __asm__("r2") = a2;
    register long r3 __asm__("r3") = a3;
    register long r4 __asm__("r4") = a4;
    register long r5 __asm__("r5") = a5;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5) : "memory");
    return r0;
}

static void sleep_ms(uint32_t ms) {
    struct { long tv_sec; long tv_nsec; } ts;
    ts.tv_sec  = (long)(ms / 1000u);
    ts.tv_nsec = (long)((ms % 1000u) * 1000000u);
    sc2(__NR_nanosleep, (long)&ts, 0);
}

/* ---------- Minimal string/memory helpers ---------- */
static uint32_t slen(const char *s) { uint32_t n = 0u; while (s[n]) n++; return n; }
static int sstarts(const char *s, const char *p) { while (*p) if (*s++ != *p++) return 0; return 1; }
static int seq(const char *a, const char *b) { while (*a && *b) if (*a++ != *b++) return 0; return *a == *b; }
static char to_lo(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static int sstarts_ci(const char *s, const char *p) { while (*p) if (to_lo(*s++) != to_lo(*p++)) return 0; return 1; }
static int sends_ci(const char *s, const char *suf) {
    uint32_t ls = slen(s), lf = slen(suf);
    if (ls < lf) return 0;
    return sstarts_ci(s + (ls - lf), suf);
}
static uint32_t parse_u32(const char *s) {
    uint32_t v = 0u;
    while (*s == ' ' || *s == '\t') s++;
    while (*s >= '0' && *s <= '9') { v = v * 10u + (uint32_t)(*s - '0'); s++; }
    return v;
}
static int32_t parse_i32(const char *s) {
    int neg = 0;
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '-') { neg = 1; s++; }
    uint32_t v = parse_u32(s);
    return neg ? -(int32_t)v : (int32_t)v;
}
static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static void url_decode(char *dst, uint32_t cap, const char *src, uint32_t src_len) {
    uint32_t o = 0u;
    for (uint32_t i = 0u; i < src_len && o + 1u < cap; ++i) {
        if (src[i] == '%' && i + 2u < src_len) {
            int hi = hex_val(src[i + 1u]), lo = hex_val(src[i + 2u]);
            if (hi >= 0 && lo >= 0) { dst[o++] = (char)((hi << 4) | lo); i += 2u; continue; }
        } else if (src[i] == '+') { dst[o++] = ' '; continue; }
        dst[o++] = src[i];
    }
    dst[o] = '\0';
}

typedef struct StrBuf { char *p; uint32_t len; uint32_t cap; } StrBuf;
static void sb_putc(StrBuf *b, char c) { if (b->len + 1u < b->cap) b->p[b->len++] = c; }
static void sb_puts(StrBuf *b, const char *s) { while (*s) sb_putc(b, *s++); }
static void sb_u32(StrBuf *b, uint32_t v) {
    char tmp[12]; uint32_t n = 0u;
    if (v == 0u) { sb_putc(b, '0'); return; }
    while (v > 0u && n < sizeof(tmp)) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (n > 0u) sb_putc(b, tmp[--n]);
}
static void sb_jstr(StrBuf *b, const char *s) {
    sb_putc(b, '"');
    while (*s) {
        char c = *s++;
        if (c == '"' || c == '\\') { sb_putc(b, '\\'); sb_putc(b, c); }
        else if ((uint8_t)c >= 32u) sb_putc(b, c);
    }
    sb_putc(b, '"');
}

/* ---------- Shared memory bridge ---------- */
static volatile S1BridgeCtrl *g_ctrl     = 0;
static volatile uint8_t      *g_data     = 0;
static uint32_t               g_data_cap = S1_BRIDGE_DATA_SIZE;

static void vol_to_cstr(char *dst, uint32_t cap, const volatile char *src) {
    uint32_t i = 0u;
    while (i + 1u < cap && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}
static void cstr_to_vol(volatile char *dst, uint32_t cap, const char *src) {
    uint32_t i = 0u;
    while (i + 1u < cap && src[i]) { dst[i] = src[i]; i++; }
    while (i < cap) dst[i++] = '\0';
}

/* 32-byte ARM LDM/STM burst copy (10x-15x faster than byte-by-byte on O_SYNC /dev/mem!) */
static void burst_copy_fast(void *dst, const void *src, uint32_t len) {
    uint8_t       *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if ((((uintptr_t)d | (uintptr_t)s) & 3u) == 0u) {
        uint32_t blocks = len >> 5; /* 32 bytes per LDMIA/STMIA burst */
        if (blocks > 0u) {
            __asm__ volatile(
                "1:\n\t"
                "ldmia %1!, {r3-r10}\n\t"
                "stmia %0!, {r3-r10}\n\t"
                "subs  %2, %2, #1\n\t"
                "bne   1b\n\t"
                : "+r"(d), "+r"(s), "+r"(blocks)
                :
                : "r3","r4","r5","r6","r7","r8","r9","r10","cc","memory"
            );
            len &= 31u;
        }
        while (len >= 4u) {
            *(volatile uint32_t *)d = *(const volatile uint32_t *)s;
            d += 4u; s += 4u; len -= 4u;
        }
    }
    while (len-- > 0u) *d++ = *s++;
}

static int bridge_rpc(uint32_t cmd, const char *path, uint32_t arg0, uint32_t arg1, uint32_t data_len) {
    if (!g_ctrl || g_ctrl->magic != S1_BRIDGE_MAGIC || !g_ctrl->rtos_ready)
        return S1_BR_ERR_UNSUP;
    for (uint32_t i = 0u; i < sizeof(g_ctrl->path); ++i) g_ctrl->path[i] = '\0';
    if (path) {
        for (uint32_t i = 0u; i + 1u < sizeof(g_ctrl->path) && path[i]; ++i) g_ctrl->path[i] = path[i];
    }
    g_ctrl->cmd      = cmd;
    g_ctrl->arg0     = arg0;
    g_ctrl->arg1     = arg1;
    g_ctrl->data_len = data_len;
    g_ctrl->status   = 0;
    __asm__ volatile("dmb sy" ::: "memory");

    uint32_t seq_n = g_ctrl->req_seq + 1u;
    g_ctrl->req_seq = seq_n;
    __asm__ volatile("dmb sy" ::: "memory");

    /* Quick yield spin first for prefetched hits, then 1 ms sleep */
    for (uint32_t spin = 0u; spin < 64u; ++spin) {
        __asm__ volatile("dmb sy" ::: "memory");
        if (g_ctrl->ack_seq == seq_n) return g_ctrl->status;
        sc0(__NR_sched_yield);
    }
    for (uint32_t wait_ms = 0u; wait_ms < 5000u; ++wait_ms) {
        __asm__ volatile("dmb sy" ::: "memory");
        if (g_ctrl->ack_seq == seq_n) return g_ctrl->status;
        sleep_ms(1u);
    }
    return S1_BR_ERR_IO;
}

/* ---------- Live IPv4 query & Wi-Fi AP / 5G STA control ---------- */
static int get_iface_ipv4(const char *ifname, char out[24]) {
    out[0] = '\0';
    int fd = (int)sc3(__NR_socket, AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    uint8_t ifr[40];
    for (int i = 0; i < 40; ++i) ifr[i] = 0u;
    for (int i = 0; i < 15 && ifname[i]; ++i) ifr[i] = (uint8_t)ifname[i];
    long rc = sc3(__NR_ioctl, fd, SIOCGIFADDR, (long)ifr);
    sc1(__NR_close, fd);
    if (rc < 0) return -1;
    /* sockaddr_in starts at offset 16; sin_addr at offset 20 */
    StrBuf b = { out, 0u, 24u };
    sb_u32(&b, ifr[20]); sb_putc(&b, '.');
    sb_u32(&b, ifr[21]); sb_putc(&b, '.');
    sb_u32(&b, ifr[22]); sb_putc(&b, '.');
    sb_u32(&b, ifr[23]);
    out[b.len] = '\0';
    return 0;
}

static uint32_t g_my_pid = 0u;

static void refresh_ip_str(void) {
    if (!g_ctrl) return;
    if (g_my_pid > 0u) {
        g_ctrl->linux_pid   = g_my_pid;
        g_ctrl->linux_port  = S1_WEB_HTTP_PORT;
        g_ctrl->linux_ready = 1u;
    }
    char ip[24];
    if (get_iface_ipv4("wlan0", ip) == 0 && ip[0]) {
        cstr_to_vol(g_ctrl->ip_str, sizeof(g_ctrl->ip_str), ip);
        if (g_ctrl->wifi_state == S1_WIFI_ST_STARTING) g_ctrl->wifi_state = S1_WIFI_ST_STA_UP;
    } else if (get_iface_ipv4("ap0", ip) == 0 && ip[0]) {
        cstr_to_vol(g_ctrl->ip_str, sizeof(g_ctrl->ip_str), ip);
    } else {
        cstr_to_vol(g_ctrl->ip_str, sizeof(g_ctrl->ip_str), "");
    }
}

static int write_tmp_file(const char *path, const char *data, uint32_t len) {
    long fd = sc3(__NR_open, (long)path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    sc3(__NR_write, fd, (long)data, (long)len);
    sc1(__NR_close, fd);
    return 0;
}

static int run_sh_cmd(const char *cmd) {
    long pid = sc0(__NR_fork);
    if (pid == 0) {
        char *argv[4] = { (char *)"/bin/sh", (char *)"-c", (char *)cmd, 0 };
        char *envp[3] = { (char *)"PATH=/sbin:/bin:/usr/sbin:/usr/bin:/usr/pvc/bin",
                          (char *)"LD_LIBRARY_PATH=/usr/pvc/lib", 0 };
        sc3(__NR_execve, (long)"/bin/sh", (long)argv, (long)envp);
        sc1(__NR_exit, 127);
    }
    if (pid > 0) {
        int st = 0;
        sc4(__NR_wait4, pid, (long)&st, 0, 0);
        return st;
    }
    return -1;
}

static const char k_ap_run_cmd[] =
    "export LD_LIBRARY_PATH=/usr/pvc/lib; "
    "[ -x /mnt/rfs2/usr/sbin/dhcpd ] || mount -t squashfs -n -r /dev/mtdblock1 /mnt/rfs2; "
    "pkill hostapd 2>/dev/null; pkill dhcpd 2>/dev/null; pkill wpa_supplicant 2>/dev/null; pkill dhcpcd 2>/dev/null; "
    "ifconfig wlan0 down 2>/dev/null; ifconfig ap0 down 2>/dev/null; "
    "echo 0 > /dev/wmtWifi 2>/dev/null; sleep 1; "
    "echo 1 > /dev/wmtWifi; sleep 1; echo AP > /dev/wmtWifi; sleep 1; "
    "ifconfig ap0 192.168.54.1 netmask 255.255.255.0 up; "
    ": > /tmp/s1_dhcpd.leases; "
    "/usr/pvc/bin/hostapd -B /tmp/s1_hapd.conf >/tmp/s1_hapd.log 2>&1; "
    "/usr/sbin/dhcpd -cf /tmp/s1_dhcpd.conf -lf /tmp/s1_dhcpd.leases -pf /tmp/s1_dhcpd.pid ap0 >/tmp/s1_dhcpd.log 2>&1";

static const char k_sta_run_cmd[] =
    "export LD_LIBRARY_PATH=/usr/pvc/lib; "
    "[ -x /mnt/rfs2/sbin/dhcpcd ] || mount -t squashfs -n -r /dev/mtdblock1 /mnt/rfs2; "
    "pkill hostapd 2>/dev/null; pkill dhcpd 2>/dev/null; pkill wpa_supplicant 2>/dev/null; "
    "pkill dhcpcd 2>/dev/null; pkill dhclient 2>/dev/null; "
    "rm -f /var/run/dhcpcd-*.pid /tmp/dhcpcd-*.pid 2>/dev/null; "
    "ifconfig ap0 down 2>/dev/null; ifconfig wlan0 down 2>/dev/null; "
    "echo 0 > /dev/wmtWifi 2>/dev/null; sleep 1; "
    "echo 1 > /dev/wmtWifi; sleep 1; "
    "ifconfig lo 127.0.0.1 up 2>/dev/null; "
    "iwpriv wlan0 set_p2p_mode 0 0 2>/dev/null; "
    "ifconfig wlan0 up; "
    "mkdir -p /var/run/wpa_supplicant /var/db; "
    "/usr/pvc/bin/wpa_supplicant -B -Dnl80211 -iwlan0 -c/tmp/s1_wpa.conf >/tmp/s1_wpa.log 2>&1; "
    "i=0; while [ $i -lt 18 ]; do "
    "  /usr/pvc/bin/wpa_cli -iwlan0 status 2>/dev/null | grep -q 'wpa_state=COMPLETED' && break; "
    "  sleep 1; i=$((i+1)); "
    "done; "
    "ST=$(/usr/pvc/bin/wpa_cli -iwlan0 status 2>/dev/null | tr '\\n' ' '); "
    "echo \"[s1_sta] $ST\" > /dev/kmsg 2>/dev/null; "
    "/sbin/dhcpcd -L -t 15 wlan0 >/tmp/s1_dhcpcd.log 2>&1 || /sbin/dhclient -1 wlan0 >/tmp/s1_dhcpcd.log 2>&1; "
    "LG=$(head -n 4 /tmp/s1_wpa.log /tmp/s1_dhcpcd.log 2>/dev/null | tr '\\n' ' '); "
    "echo \"[s1_sta_log] $LG\" > /dev/kmsg 2>/dev/null";

static const char k_wifi_stop_cmd[] =
    "pkill hostapd 2>/dev/null; pkill dhcpd 2>/dev/null; "
    "pkill wpa_supplicant 2>/dev/null; pkill dhcpcd 2>/dev/null; "
    "ifconfig ap0 down 2>/dev/null; ifconfig wlan0 down 2>/dev/null; "
    "echo 0 > /dev/wmtWifi 2>/dev/null";

static void handle_wifi_control(void) {
    if (!g_ctrl) return;
    uint32_t want = g_ctrl->want_wifi;
    if (want == S1_WIFI_CMD_IDLE) return;
    g_ctrl->want_wifi = S1_WIFI_CMD_IDLE;

    if (want == S1_WIFI_CMD_START_AP) {
        g_ctrl->wifi_state = S1_WIFI_ST_STARTING;
        char ssid[32], pass[32], conf[512];
        vol_to_cstr(ssid, sizeof(ssid), g_ctrl->ap_ssid);
        vol_to_cstr(pass, sizeof(pass), g_ctrl->ap_pass);
        if (!ssid[0]) { const char *d = "Lumix-S1-Mod"; for (int i = 0; d[i] || (ssid[i]='\0',0); ++i) ssid[i] = d[i]; }
        StrBuf b = { conf, 0u, sizeof(conf) };
        sb_puts(&b, "interface=ap0\ndriver=nl80211\nssid="); sb_puts(&b, ssid);
        sb_puts(&b, "\ncountry_code=CN\nhw_mode=g\nchannel=6\nieee80211n=1\nwmm_enabled=1\nht_capab=[SHORT-GI-20]\nauth_algs=1\n");
        if (slen(pass) >= 8u) {
            sb_puts(&b, "wpa=2\nwpa_passphrase="); sb_puts(&b, pass);
            sb_puts(&b, "\nwpa_key_mgmt=WPA-PSK\nrsn_pairwise=CCMP\n");
        }
        write_tmp_file("/tmp/s1_hapd.conf", conf, b.len);
        static const char k_dhcp[] =
            "ddns-update-style none;\ndefault-lease-time 600;\nmax-lease-time 7200;\n"
            "subnet 192.168.54.0 netmask 255.255.255.0 { range 192.168.54.10 192.168.54.50; option routers 192.168.54.1; }\n";
        write_tmp_file("/tmp/s1_dhcpd.conf", k_dhcp, sizeof(k_dhcp) - 1u);
        int rc = run_sh_cmd(k_ap_run_cmd);
        refresh_ip_str();
        g_ctrl->wifi_state = (rc == 0) ? S1_WIFI_ST_AP_UP : S1_WIFI_ST_ERR;
    } else if (want == S1_WIFI_CMD_START_STA) {
        g_ctrl->wifi_state = S1_WIFI_ST_STARTING;
        char ssid[32], pass[32], conf[512];
        vol_to_cstr(ssid, sizeof(ssid), g_ctrl->sta_ssid);
        vol_to_cstr(pass, sizeof(pass), g_ctrl->sta_pass);
        StrBuf b = { conf, 0u, sizeof(conf) };
        sb_puts(&b, "ctrl_interface=/var/run/wpa_supplicant\ncountry=CN\nap_scan=1\nnetwork={\n  ssid=\"");
        sb_puts(&b, ssid); sb_puts(&b, "\"\n  scan_ssid=1\n");
        if (pass[0]) {
            sb_puts(&b, "  proto=RSN WPA\n  key_mgmt=WPA-PSK\n  pairwise=CCMP TKIP\n  group=CCMP TKIP\n  psk=\"");
            sb_puts(&b, pass); sb_puts(&b, "\"\n");
        } else {
            sb_puts(&b, "  key_mgmt=NONE\n");
        }
        sb_puts(&b, "}\n");
        write_tmp_file("/tmp/s1_wpa.conf", conf, b.len);
        run_sh_cmd(k_sta_run_cmd);
        char ip[24];
        if (get_iface_ipv4("wlan0", ip) == 0 && ip[0]) {
            cstr_to_vol(g_ctrl->ip_str, sizeof(g_ctrl->ip_str), ip);
            g_ctrl->wifi_state = S1_WIFI_ST_STA_UP;
        } else {
            g_ctrl->wifi_state = S1_WIFI_ST_STARTING;
        }
    } else if (want == S1_WIFI_CMD_STOP) {
        run_sh_cmd(k_wifi_stop_cmd);
        cstr_to_vol(g_ctrl->ip_str, sizeof(g_ctrl->ip_str), "");
        g_ctrl->wifi_state = S1_WIFI_ST_OFF;
    }
}

/* ---------- Socket helpers ---------- */
static int send_all(int fd, const void *buf, uint32_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    uint32_t sent = 0u;
    while (sent < len) {
        long r = sc4(__NR_send, fd, (long)(p + sent), (long)(len - sent), MSG_NOSIGNAL);
        if (r <= 0) return -1;
        sent += (uint32_t)r;
    }
    return 0;
}

static void send_http_resp(int fd, const char *status_line, const char *ctype, const void *body, uint32_t body_len) {
    char hdr[512];
    StrBuf b = { hdr, 0u, sizeof(hdr) };
    sb_puts(&b, "HTTP/1.1 "); sb_puts(&b, status_line); sb_puts(&b, "\r\n");
    sb_puts(&b, "Content-Type: "); sb_puts(&b, ctype); sb_puts(&b, "\r\n");
    sb_puts(&b, "Content-Length: "); sb_u32(&b, body_len); sb_puts(&b, "\r\n");
    sb_puts(&b, "Access-Control-Allow-Origin: *\r\n");
    sb_puts(&b, "Access-Control-Allow-Methods: GET, POST, DELETE, OPTIONS\r\n");
    sb_puts(&b, "Access-Control-Allow-Headers: Content-Type, Range\r\n");
    sb_puts(&b, "Cache-Control: no-cache\r\n");
    sb_puts(&b, "Connection: close\r\n\r\n");
    send_all(fd, hdr, b.len);
    if (body && body_len > 0u) send_all(fd, body, body_len);
}

/* ---------- Built-in Offline 4-Tab Mobile Companion Web UI ---------- */
static const char k_index_html[] =
"<!doctype html><html><head><meta charset=utf-8>"
"<meta name=viewport content='width=device-width,initial-scale=1,maximum-scale=1'>"
"<title>Lutista+ Remote</title><style>"
"*{box-sizing:border-box}body{margin:0;padding:12px 12px 72px;font-family:-apple-system,sans-serif;background:#0e0f12;color:#eee}"
"h1{font-size:17px;margin:0 0 10px;color:#f5b041;display:flex;justify-content:space-between;align-items:center}"
".card{background:#191b20;border:1px solid #262932;border-radius:12px;padding:12px;margin-bottom:10px}"
".row{display:flex;gap:8px;flex-wrap:wrap;align-items:center;margin-bottom:8px}"
".item{display:flex;justify-content:space-between;align-items:center;gap:8px;padding:9px 0;border-bottom:1px solid #252830}"
".item:last-child{border-bottom:none}"
"button,select,input[type=text],input[type=password]{background:#262933;color:#fff;border:1px solid #3a3f4d;border-radius:8px;padding:7px 11px;font-size:14px}"
"button.pri{background:#d48806;border-color:#d48806;color:#000;font-weight:700}"
"button.del{background:#7f1d1d;border-color:#991b1b;color:#fff}"
"button.sm{padding:5px 9px;font-size:12px}"
".pills{display:flex;gap:6px;overflow-x:auto;padding-bottom:6px;margin-bottom:8px}"
".pill{white-space:nowrap;padding:6px 12px;border-radius:16px;background:#23262f;color:#bbb;border:none;font-size:13px}"
".pill.on{background:#f5b041;color:#000;font-weight:700}"
".nav{position:fixed;left:0;right:0;bottom:0;height:58px;background:#14161b;border-top:1px solid #262932;display:flex}"
".nav button{flex:1;background:none;border:none;color:#888;font-size:13px;border-radius:0}"
".nav button.on{color:#f5b041;font-weight:700}"
".sub{margin-left:10px;padding-left:10px;border-left:2px solid #333}"
".muted{color:#8e94a4;font-size:12px}.dir{color:#f5b041;font-weight:600;cursor:pointer}"
"input[type=range]{flex:1;accent-color:#f5b041}"
"pre{background:#000;color:#8f8;padding:8px;border-radius:8px;overflow:auto;max-height:260px;font-size:11px;white-space:pre-wrap}"
".modal{position:fixed;inset:0;background:rgba(0,0,0,.88);display:none;flex-direction:column;align-items:center;justify-content:center;padding:12px;z-index:9}"
".modal img,.modal video{max-width:100%;max-height:78vh;border-radius:8px}"
".bar{width:100%;height:6px;background:#262933;border-radius:3px;overflow:hidden;display:none;margin-top:6px}"
".bar div{height:100%;background:#f5b041;width:0}"
"</style></head><body>"
"<h1><span>Lumix S1 · Lutista+</span><button class='pri sm' onclick=kvFlush()>保存配置</button></h1>"
"<div id=tab0></div><div id=tab1 style=display:none></div>"
"<div id=tab2 style=display:none></div><div id=tab3 style=display:none></div>"
"<div class=nav>"
"<button id=n0 class=on onclick=swTab(0)>控制</button>"
"<button id=n1 onclick=swTab(1)>LUT</button>"
"<button id=n2 onclick=swTab(2)>文件</button>"
"<button id=n3 onclick=swTab(3)>系统</button>"
"</div>"
"<div id=mod class=modal onclick='this.style.display=\"none\";this.innerHTML=\"\"'></div>"
"<script>"
"let CUR_TAB=0,PLUG_IDX=0,TREE=[],CWD='A:\\\\',DRV='A';"
"function swTab(n){CUR_TAB=n;for(let i=0;i<4;i++){document.getElementById('tab'+i).style.display=i==n?'':'none';document.getElementById('n'+i).className=i==n?'on':'';}"
"if(n==0)loadTree();if(n==1)loadLuts();if(n==2)ls();if(n==3)loadSys();}"
"async function kvFlush(){let r=await fetch('/api/kv/flush',{method:'POST'});alert(r.ok?'配置已写入卡':'保存失败');}"
"function fmtSz(b){return b>1048576?(b/1048576).toFixed(1)+' MB':b>1024?(b/1024).toFixed(1)+' KB':b+' B';}"
"function to83(name,used){let p=name.lastIndexOf('.');let ext=(p>0?name.slice(p+1):'').toUpperCase().replace(/[^A-Z0-9]/g,'').slice(0,3);"
"let base=(p>0?name.slice(0,p):name).toUpperCase().replace(/[^A-Z0-9_]/g,'').slice(0,8);"
"if(base.length<1)base='FILE';let cand=ext?base+'.'+ext:base;let n=1;"
"while(used.has(cand)){let s=String(n++);cand=base.slice(0,8-s.length)+s+(ext?'.'+ext:'');}return cand;}"
/* --- Tab 0: Controls --- */
"async function loadTree(){let r=await fetch('/api/ui/tree');TREE=await r.json();renderCtrl();}"
"async function uiSet(pidx,path,v){await fetch(`/api/ui/set?p=${pidx}&path=${encodeURIComponent(path)}&v=${v}`,{method:'POST'});setTimeout(loadTree,120);}"
"function renderItems(el,pidx,items){items.forEach(it=>{"
"if(it.t==4){let d=document.createElement('div');d.className='card';d.innerHTML=`<div class=row><b>${it.l}</b><span class=muted>${it.sum||''}</span></div>`;"
"let s=document.createElement('div');s.className='sub';renderItems(s,pidx,it.items||[]);d.append(s);el.append(d);return;}"
"let r=document.createElement('div');r.className='item';"
"let lb=document.createElement('span');lb.textContent=it.l;r.append(lb);"
"if(it.t==0){let b=document.createElement('button');b.className=it.v?'pri sm':'sm';b.textContent=it.v?'开启':'关闭';b.onclick=()=>uiSet(pidx,it.p,it.v?0:1);r.append(b);}"
"else if(it.t==1||it.t==6){let s=document.createElement('select');(it.opts||[]).forEach((o,i)=>{let op=document.createElement('option');op.value=i;op.textContent=o;if(i==it.v)op.selected=true;s.append(op);});"
"s.onchange=()=>uiSet(pidx,it.p,s.value);r.append(s);}"
"else if(it.t==2){let w=document.createElement('div');w.style.cssText='display:flex;align-items:center;gap:6px;width:52%';"
"let sl=document.createElement('input');sl.type='range';sl.min=it.min;sl.max=it.max;sl.step=it.step||1;sl.value=it.v;"
"let vl=document.createElement('span');vl.className='muted';vl.textContent=it.v+(it.u||'');"
"sl.oninput=()=>vl.textContent=sl.value+(it.u||'');sl.onchange=()=>uiSet(pidx,it.p,sl.value);w.append(sl,vl);r.append(w);}"
"else if(it.t==3){let b=document.createElement('button');b.className='sm';b.textContent=it.btn||'执行';b.onclick=()=>uiSet(pidx,it.p,0);r.append(b);}"
"else if(it.t==5){let s=document.createElement('span');s.className='muted';s.textContent=it.txt||'';r.append(s);}"
"el.append(r);});}"
"function renderCtrl(){let el=document.getElementById('tab0');el.innerHTML='';"
"if(!Array.isArray(TREE)||!TREE.length){el.innerHTML='<div class=card>等待插件树...</div>';return;}"
"let ps=document.createElement('div');ps.className='pills';"
"TREE.forEach((p,i)=>{let b=document.createElement('button');b.className='pill'+(i==PLUG_IDX?' on':'');b.textContent=p.title;b.onclick=()=>{PLUG_IDX=i;renderCtrl();};ps.append(b);});"
"el.append(ps);let c=document.createElement('div');c.className='card';renderItems(c,TREE[PLUG_IDX].idx,TREE[PLUG_IDX].items||[]);el.append(c);}"
/* --- Tab 1: LUT Manager (Auto 8.3 + LIST.TXT) --- */
"async function loadLuts(){let el=document.getElementById('tab1');"
"el.innerHTML=`<div class=card><div class=row><b>上传 .cube / .s1l (自动 8.3 命名 + 更新 LIST.TXT)</b></div>"
"<div class=row><input type=file id=lf multiple accept='.cube,.s1l,.cub' style='flex:1'><button class=pri onclick=upLuts()>上传</button></div>"
"<div class=bar id=lbar><div></div></div></div><div class=card id=llist>加载中...</div>`;"
"let txt='';try{let r=await fetch(`/api/file?path=${encodeURIComponent(DRV+':\\\\LUT\\\\LIST.TXT')}`);if(r.ok)txt=await r.text();}catch(e){}"
"let lines=txt.split(/\\r?\\n/).map(s=>s.trim()).filter(s=>s&&!s.startsWith('#'));"
"let box=document.getElementById('llist');box.innerHTML='<div class=row><b>LIST.TXT 列表 ('+lines.length+')</b></div>';"
"lines.forEach((ln,i)=>{let d=document.createElement('div');d.className='item';"
"d.innerHTML=`<span>${ln}</span>`;let rm=document.createElement('button');rm.className='del sm';rm.textContent='删除';"
"rm.onclick=async()=>{let fn=ln.split('|')[0].trim();await fetch(`/api/file?path=${encodeURIComponent(DRV+':\\\\LUT\\\\'+fn)}`,{method:'DELETE'});"
"lines.splice(i,1);await fetch(`/api/file?path=${encodeURIComponent(DRV+':\\\\LUT\\\\LIST.TXT')}`,{method:'POST',body:lines.join('\\r\\n')+'\\r\\n'});loadLuts();};"
"d.append(rm);box.append(d);});}"
"async function upLuts(){let inp=document.getElementById('lf');if(!inp.files.length)return;"
"await fetch(`/api/mkdir?path=${encodeURIComponent(DRV+':\\\\LUT')}`,{method:'POST'});"
"let txt='';try{let r=await fetch(`/api/file?path=${encodeURIComponent(DRV+':\\\\LUT\\\\LIST.TXT')}`);if(r.ok)txt=await r.text();}catch(e){}"
"let lines=txt.split(/\\r?\\n/).map(s=>s.trim()).filter(s=>s&&!s.startsWith('#'));"
"let used=new Set(lines.map(l=>l.split('|')[0].trim().toUpperCase()));"
"let bar=document.getElementById('lbar');bar.style.display='block';"
"for(let i=0;i<inp.files.length;i++){let f=inp.files[i];let n83=to83(f.name,used);used.add(n83);"
"bar.firstChild.style.width=((i+1)*100/inp.files.length)+'%';"
"let r=await fetch(`/api/file?path=${encodeURIComponent(DRV+':\\\\LUT\\\\'+n83)}`,{method:'POST',body:f});"
"if(r.ok)lines.push(n83);}"
"await fetch(`/api/file?path=${encodeURIComponent(DRV+':\\\\LUT\\\\LIST.TXT')}`,{method:'POST',body:lines.join('\\r\\n')+'\\r\\n'});"
"bar.style.display='none';alert('LUT 上传并写入 LIST.TXT 完成！请在相机 LUT 页点击重新扫描或直接切换');loadLuts();}"
/* --- Tab 2: Files --- */
"function go(p){CWD=p;ls();}"
"function up(){let p=CWD.replace(/\\\\+$/,'');let i=p.lastIndexOf('\\\\');CWD=(i>1)?p.slice(0,i+1):p.slice(0,2)+'\\\\';ls();}"
"function prev(fp,isVid){let m=document.getElementById('mod');let u='/api/file?path='+encodeURIComponent(fp);"
"m.innerHTML=isVid?`<video src='${u}' controls autoplay playsinline onclick='event.stopPropagation()'></video>`:`<img src='${u}'>`;"
"m.style.display='flex';}"
"async function ls(){let el=document.getElementById('tab2');"
"el.innerHTML=`<div class=card><div class=row>"
"<button class=sm onclick=\"go('A:\\\\')\">CFexpress A:</button>"
"<button class=sm onclick=\"go('B:\\\\')\">SD B:</button>"
"<button class=sm onclick=\"go('A:\\\\DCIM')\">A:\\DCIM</button>"
"<button class=sm onclick=\"go('B:\\\\DCIM')\">B:\\DCIM</button>"
"<button class=sm onclick=up()>上级</button><button class=sm onclick=ls()>刷新</button></div>"
"<div class=row><b id=cwd>${CWD}</b></div>"
"<div class=row><input type=file id=ff style='flex:1'><button class='pri sm' onclick=upFile()>上传</button></div>"
"</div><div class=card id=flist>加载中...</div>`;"
"let box=document.getElementById('flist');"
"try{let r=await fetch('/api/ls?path='+encodeURIComponent(CWD));let arr=await r.json();"
"if(!Array.isArray(arr)){box.textContent=JSON.stringify(arr);return;}"
"box.innerHTML='';arr.forEach(x=>{let d=document.createElement('div');d.className='item';"
"let fp=CWD.endsWith('\\\\')?CWD+x.name:CWD+'\\\\'+x.name;"
"let n=document.createElement('span');n.className=x.dir?'dir':'';n.style.wordBreak='break-all';n.textContent=(x.dir?'📁 ':'')+x.name;"
"if(x.dir)n.onclick=()=>go(fp);let right=document.createElement('div');right.style.cssText='display:flex;gap:5px;align-items:center';"
"if(!x.dir){let s=document.createElement('span');s.className='muted';s.textContent=fmtSz(x.size);right.append(s);"
"let lo=x.name.toLowerCase();"
"if(lo.endsWith('.jpg')||lo.endsWith('.jpeg')){let pv=document.createElement('button');pv.className='sm';pv.textContent='看图';pv.onclick=()=>prev(fp,0);right.append(pv);}"
"if(lo.endsWith('.mov')||lo.endsWith('.mp4')){let pv=document.createElement('button');pv.className='sm';pv.textContent='播放';pv.onclick=()=>prev(fp,1);right.append(pv);}"
"let dl=document.createElement('button');dl.className='pri sm';dl.textContent='下载';dl.onclick=()=>location.href='/api/file?dl=1&path='+encodeURIComponent(fp);"
"let rm=document.createElement('button');rm.className='del sm';rm.textContent='删';rm.onclick=async()=>{if(!confirm('删除 '+x.name+'?'))return;await fetch('/api/file?path='+encodeURIComponent(fp),{method:'DELETE'});ls();};"
"right.append(dl,rm);}d.append(n,right);box.append(d);});}catch(e){box.textContent='Error: '+e;}}"
"async function upFile(){let inp=document.getElementById('ff');if(!inp.files.length)return;let f=inp.files[0];"
"let nm=to83(f.name,new Set());if(nm!==f.name.toUpperCase()){let c=prompt('exFAT/FAT32 需 8.3 短文件名，确认保存为：',nm);if(!c)return;nm=c;}"
"let fp=CWD.endsWith('\\\\')?CWD+nm:CWD+'\\\\'+nm;"
"let r=await fetch('/api/file?path='+encodeURIComponent(fp),{method:'POST',body:f});alert(await r.text());ls();}"
/* --- Tab 3: System & Wi-Fi --- */
"async function loadSys(){let r=await fetch('/api/wifi/config');let w=await r.json();let s=await (await fetch('/api/status')).json();"
"DRV=s.drive||'A';let el=document.getElementById('tab3');"
"el.innerHTML=`<div class=card><b>运行状态</b><div class=muted style='margin-top:6px'>IP: ${w.ip||'-'}:8080 | 模式: ${w.wifi_state==3?'外部 5G/STA':w.wifi_state==2?'相机 AP':'关闭'} | 缓冲: ${s.fast_kb||256}KB ${s.fast_ram?'Normal-NC':'Fallback'} | PID: ${s.linux_pid}</div>"
"<div class=row style='margin-top:8px'><button class=sm onclick=runBench()>测纯 Wi-Fi 速率 (16MB)</button><span id=bres class=muted></span></div></div>"
"<div class=card><b>相机热点 (AP 模式)</b>"
"<div class=row style='margin-top:8px'><input id=as type=text value='${w.ap_ssid}' placeholder='AP SSID' style='flex:1'><input id=ap type=text value='${w.ap_pass}' placeholder='密码(>=8位)' style='flex:1'></div>"
"<b>外部热点 (支持 5G Wi-Fi / 手机热点)</b>"
"<div class=row style='margin-top:8px'><input id=ss type=text value='${w.sta_ssid}' placeholder='手机热点名' style='flex:1'><input id=sp type=password value='${w.sta_pass}' placeholder='密码' style='flex:1'></div>"
"<div class=row><button class=pri onclick=saveWifi()>保存 Wi-Fi 配置</button>"
"<button onclick=\"wifiAct('sta')\">切到 5G 外部热点</button>"
"<button onclick=\"wifiAct('ap')\">切到相机热点</button>"
"<button class=del onclick=\"wifiAct('stop')\">关闭 Wi-Fi</button></div></div>"
"<div class=card><div class=row><b>Linux dmesg</b><button class=sm onclick=loadLog()>刷新</button></div><pre id=dlog>(点击刷新)</pre></div>`;}"
"async function saveWifi(){let q=`ap_ssid=${encodeURIComponent(as.value)}&ap_pass=${encodeURIComponent(ap.value)}&sta_ssid=${encodeURIComponent(ss.value)}&sta_pass=${encodeURIComponent(sp.value)}`;"
"let r=await fetch('/api/wifi/config?'+q,{method:'POST'});alert(r.ok?'Wi-Fi 配置已保存到相机！':'保存失败');}"
"async function wifiAct(m){await fetch('/api/wifi/action?mode='+m,{method:'POST'});alert('已下发切换指令，请查看相机屏幕新 IP');}"
"async function runBench(){let el=document.getElementById('bres');el.textContent='测速中...';let t0=performance.now();"
"let r=await fetch('/api/bench');let b=await r.arrayBuffer();let dt=(performance.now()-t0)/1000;"
"el.textContent=(b.byteLength/1048576/dt).toFixed(2)+' MB/s ('+dt.toFixed(2)+'s)';}"
"async function loadLog(){let r=await fetch('/api/dmesg');document.getElementById('dlog').textContent=await r.text();}"
"fetch('/api/status').then(r=>r.json()).then(s=>{if(s.drive)DRV=s.drive;CWD=DRV+':\\\\';});loadTree();"
"</script></body></html>";

/* ---------- Request & 512 KiB streaming buffers ---------- */
static char    s_req_buf[8192];
static uint8_t s_io_buf[S1_FAST_BUF_MAX_SIZE]; /* 512 KiB streaming chunk */
static char    s_kmsg_buf[16384];

static int extract_query_param(const char *query, const char *key, char *out, uint32_t cap) {
    uint32_t klen = slen(key);
    const char *p = query;
    while (p && *p) {
        if (sstarts(p, key) && p[klen] == '=') {
            const char *v = p + klen + 1u;
            uint32_t vlen = 0u;
            while (v[vlen] && v[vlen] != '&' && v[vlen] != ' ') vlen++;
            url_decode(out, cap, v, vlen);
            return 1;
        }
        while (*p && *p != '&') p++;
        if (*p == '&') p++;
    }
    return 0;
}

static const char *mime_for_path(const char *path) {
    if (sends_ci(path, ".jpg") || sends_ci(path, ".jpeg")) return "image/jpeg";
    if (sends_ci(path, ".mov")) return "video/quicktime";
    if (sends_ci(path, ".mp4")) return "video/mp4";
    if (sends_ci(path, ".txt") || sends_ci(path, ".lst") || sends_ci(path, ".cube")) return "text/plain; charset=utf-8";
    return "application/octet-stream";
}

static void handle_client(int cfd) {
    struct { long tv_sec; long tv_usec; } tv = { 15, 0 };
    int sndbuf = 524288;
    int nodelay = 1;
    sc5(__NR_setsockopt, cfd, SOL_SOCKET, SO_RCVTIMEO, (long)&tv, sizeof(tv));
    sc5(__NR_setsockopt, cfd, SOL_SOCKET, SO_SNDTIMEO, (long)&tv, sizeof(tv));
    sc5(__NR_setsockopt, cfd, SOL_SOCKET, SO_SNDBUF,   (long)&sndbuf, sizeof(sndbuf));
    sc5(__NR_setsockopt, cfd, IPPROTO_TCP, TCP_NODELAY, (long)&nodelay, sizeof(nodelay));

    uint32_t hdr_len = 0u, hdr_end = 0u;
    while (hdr_len + 1u < sizeof(s_req_buf)) {
        long n = sc4(__NR_recv, cfd, (long)(s_req_buf + hdr_len), (long)(sizeof(s_req_buf) - 1u - hdr_len), 0);
        if (n <= 0) break;
        hdr_len += (uint32_t)n;
        s_req_buf[hdr_len] = '\0';
        for (uint32_t i = 0u; i + 3u < hdr_len; ++i) {
            if (s_req_buf[i] == '\r' && s_req_buf[i+1] == '\n' &&
                s_req_buf[i+2] == '\r' && s_req_buf[i+3] == '\n') { hdr_end = i + 4u; break; }
        }
        if (hdr_end) break;
    }
    if (!hdr_end) return;
    if (g_ctrl) g_ctrl->linux_req_count++;

    char method[12], target[256];
    uint32_t i = 0u, m = 0u, t = 0u;
    while (i < hdr_end && s_req_buf[i] != ' ' && m + 1u < sizeof(method)) method[m++] = s_req_buf[i++];
    method[m] = '\0';
    while (i < hdr_end && s_req_buf[i] == ' ') i++;
    while (i < hdr_end && s_req_buf[i] != ' ' && s_req_buf[i] != '\r' && t + 1u < sizeof(target)) target[t++] = s_req_buf[i++];
    target[t] = '\0';

    const char *query = 0;
    for (uint32_t j = 0u; target[j]; ++j) {
        if (target[j] == '?') { target[j] = '\0'; query = &target[j + 1u]; break; }
    }

    uint32_t content_len = 0u;
    int      has_range   = 0;
    uint32_t range_start = 0u, range_end = 0xFFFFFFFFu;
    for (uint32_t j = 0u; j < hdr_end; ++j) {
        if (s_req_buf[j] == '\n' && j + 8u < hdr_end) {
            const char *h = &s_req_buf[j + 1u];
            if (sstarts_ci(h, "content-length:")) {
                content_len = parse_u32(h + 15);
            } else if (sstarts_ci(h, "range:")) {
                const char *eq = h + 6;
                while (*eq == ' ' || *eq == '\t') eq++;
                if (sstarts_ci(eq, "bytes=")) {
                    const char *p = eq + 6;
                    has_range = 1;
                    range_start = parse_u32(p);
                    while (*p >= '0' && *p <= '9') p++;
                    if (*p == '-' && p[1] >= '0' && p[1] <= '9') range_end = parse_u32(p + 1);
                }
            }
        }
    }

    if (seq(method, "OPTIONS")) { send_http_resp(cfd, "204 No Content", "text/plain", 0, 0u); return; }

    /* GET / */
    if (seq(method, "GET") && seq(target, "/")) {
        send_http_resp(cfd, "200 OK", "text/html; charset=utf-8", k_index_html, slen(k_index_html));
        return;
    }

    /* GET /api/status */
    if (seq(method, "GET") && seq(target, "/api/status")) {
        char json[384], ip[24];
        vol_to_cstr(ip, sizeof(ip), g_ctrl ? g_ctrl->ip_str : (volatile char *)"");
        StrBuf b = { json, 0u, sizeof(json) };
        char drv = (g_ctrl && g_ctrl->rtos_drive_char >= 'A' && g_ctrl->rtos_drive_char <= 'Z')
                   ? (char)g_ctrl->rtos_drive_char : 'A';
        sb_puts(&b, "{\"bridge_ver\":"); sb_u32(&b, S1_BRIDGE_VERSION);
        sb_puts(&b, ",\"rtos_ready\":"); sb_u32(&b, g_ctrl ? g_ctrl->rtos_ready : 0u);
        sb_puts(&b, ",\"rtos_hb\":");    sb_u32(&b, g_ctrl ? g_ctrl->rtos_heartbeat : 0u);
        sb_puts(&b, ",\"drive\":\"");    sb_putc(&b, drv); sb_putc(&b, '"');
        sb_puts(&b, ",\"plugins\":");    sb_u32(&b, g_ctrl ? g_ctrl->rtos_plugins : 0u);
        sb_puts(&b, ",\"hooks\":");      sb_u32(&b, g_ctrl ? g_ctrl->rtos_hooks : 0u);
        sb_puts(&b, ",\"linux_pid\":");  sb_u32(&b, g_ctrl ? g_ctrl->linux_pid : 0u);
        sb_puts(&b, ",\"linux_hb\":");   sb_u32(&b, g_ctrl ? g_ctrl->linux_heartbeat : 0u);
        sb_puts(&b, ",\"req_count\":");  sb_u32(&b, g_ctrl ? g_ctrl->linux_req_count : 0u);
        sb_puts(&b, ",\"wifi_state\":"); sb_u32(&b, g_ctrl ? g_ctrl->wifi_state : 0u);
        sb_puts(&b, ",\"fast_kb\":");    sb_u32(&b, g_data_cap >> 10);
        sb_puts(&b, ",\"fast_ram\":");   sb_u32(&b, (g_ctrl && g_ctrl->fast_buf_pa >= 0x82000000u) ? 1u : 0u);
        sb_puts(&b, ",\"ip\":");         sb_jstr(&b, ip);
        sb_puts(&b, "}");
        send_http_resp(cfd, "200 OK", "application/json", json, b.len);
        return;
    }

    /* GET /api/bench -> pure 16 MiB Linux RAM-to-Wi-Fi TCP throughput test (zero RTOS/disk) */
    if (seq(method, "GET") && seq(target, "/api/bench")) {
        static const char k_hdr[] =
            "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n"
            "Content-Length: 16777216\r\nAccess-Control-Allow-Origin: *\r\n"
            "Cache-Control: no-store\r\nConnection: close\r\n\r\n";
        if (send_all(cfd, k_hdr, sizeof(k_hdr) - 1u) != 0) return;
        for (uint32_t k = 0u; k < 32u; ++k) {
            if (send_all(cfd, s_io_buf, S1_FAST_BUF_MAX_SIZE) != 0) break;
        }
        return;
    }

    /* GET /api/ui/tree */
    if (seq(method, "GET") && seq(target, "/api/ui/tree")) {
        int rc = bridge_rpc(S1_BR_CMD_UI_TREE, 0, 0u, 0u, 0u);
        if (rc != S1_BR_OK) { send_http_resp(cfd, "500 Internal Server Error", "application/json", "[]", 2u); return; }
        uint32_t dlen = g_ctrl->data_len;
        if (dlen > sizeof(s_io_buf)) dlen = sizeof(s_io_buf);
        for (uint32_t k = 0u; k < dlen; ++k) s_io_buf[k] = g_data[k];
        send_http_resp(cfd, "200 OK", "application/json; charset=utf-8", s_io_buf, dlen);
        return;
    }

    /* POST /api/ui/set?p=0&path=0&v=1 */
    if (seq(method, "POST") && seq(target, "/api/ui/set")) {
        char ps[16], ipath[64], vs[24];
        if (!extract_query_param(query, "p", ps, sizeof(ps)) ||
            !extract_query_param(query, "path", ipath, sizeof(ipath))) {
            send_http_resp(cfd, "400 Bad Request", "text/plain", "missing params", 14u);
            return;
        }
        int32_t val = extract_query_param(query, "v", vs, sizeof(vs)) ? parse_i32(vs) : 0;
        int rc = bridge_rpc(S1_BR_CMD_UI_SET, ipath, parse_u32(ps), (uint32_t)val, 0u);
        if (rc == S1_BR_OK) send_http_resp(cfd, "200 OK", "application/json", "{\"ok\":1}", 8u);
        else send_http_resp(cfd, "400 Bad Request", "application/json", "{\"ok\":0}", 8u);
        return;
    }

    /* POST /api/kv/flush */
    if (seq(method, "POST") && seq(target, "/api/kv/flush")) {
        int rc = bridge_rpc(S1_BR_CMD_KV_FLUSH, 0, 0u, 0u, 0u);
        if (rc == S1_BR_OK) send_http_resp(cfd, "200 OK", "application/json", "{\"ok\":1}", 8u);
        else send_http_resp(cfd, "500 Internal Server Error", "application/json", "{\"ok\":0}", 8u);
        return;
    }

    /* GET /api/wifi/config */
    if (seq(method, "GET") && seq(target, "/api/wifi/config")) {
        char json[384], as[32], ap[32], ss[32], sp[32], ip[24];
        vol_to_cstr(as, sizeof(as), g_ctrl->ap_ssid);
        vol_to_cstr(ap, sizeof(ap), g_ctrl->ap_pass);
        vol_to_cstr(ss, sizeof(ss), g_ctrl->sta_ssid);
        vol_to_cstr(sp, sizeof(sp), g_ctrl->sta_pass);
        vol_to_cstr(ip, sizeof(ip), g_ctrl->ip_str);
        StrBuf b = { json, 0u, sizeof(json) };
        sb_puts(&b, "{\"ap_ssid\":");  sb_jstr(&b, as);
        sb_puts(&b, ",\"ap_pass\":");  sb_jstr(&b, ap);
        sb_puts(&b, ",\"sta_ssid\":"); sb_jstr(&b, ss);
        sb_puts(&b, ",\"sta_pass\":"); sb_jstr(&b, sp);
        sb_puts(&b, ",\"ip\":");       sb_jstr(&b, ip);
        sb_puts(&b, ",\"wifi_state\":"); sb_u32(&b, g_ctrl->wifi_state);
        sb_puts(&b, "}");
        send_http_resp(cfd, "200 OK", "application/json", json, b.len);
        return;
    }

    /* POST /api/wifi/config?ap_ssid=...&ap_pass=...&sta_ssid=...&sta_pass=... */
    if (seq(method, "POST") && seq(target, "/api/wifi/config")) {
        char v[32];
        if (extract_query_param(query, "ap_ssid",  v, sizeof(v))) cstr_to_vol(g_ctrl->ap_ssid,  sizeof(g_ctrl->ap_ssid),  v);
        if (extract_query_param(query, "ap_pass",  v, sizeof(v))) cstr_to_vol(g_ctrl->ap_pass,  sizeof(g_ctrl->ap_pass),  v);
        if (extract_query_param(query, "sta_ssid", v, sizeof(v))) cstr_to_vol(g_ctrl->sta_ssid, sizeof(g_ctrl->sta_ssid), v);
        if (extract_query_param(query, "sta_pass", v, sizeof(v))) cstr_to_vol(g_ctrl->sta_pass, sizeof(g_ctrl->sta_pass), v);
        int rc = bridge_rpc(S1_BR_CMD_WIFI_SAVE, 0, 0u, 0u, 0u);
        if (rc == S1_BR_OK) send_http_resp(cfd, "200 OK", "application/json", "{\"ok\":1}", 8u);
        else send_http_resp(cfd, "500 Internal Server Error", "application/json", "{\"ok\":0}", 8u);
        return;
    }

    /* POST /api/wifi/action?mode=ap|sta|stop */
    if (seq(method, "POST") && seq(target, "/api/wifi/action")) {
        char md[16];
        if (extract_query_param(query, "mode", md, sizeof(md))) {
            if (seq(md, "ap"))        g_ctrl->want_wifi = S1_WIFI_CMD_START_AP;
            else if (seq(md, "sta"))  g_ctrl->want_wifi = S1_WIFI_CMD_START_STA;
            else if (seq(md, "stop")) g_ctrl->want_wifi = S1_WIFI_CMD_STOP;
        }
        send_http_resp(cfd, "200 OK", "application/json", "{\"ok\":1}", 8u);
        return;
    }

    /* GET /api/dmesg */
    if (seq(method, "GET") && seq(target, "/api/dmesg")) {
        long n = sc3(__NR_syslog, 3, (long)s_kmsg_buf, sizeof(s_kmsg_buf) - 1u);
        if (n < 0) n = 0;
        send_http_resp(cfd, "200 OK", "text/plain; charset=utf-8", s_kmsg_buf, (uint32_t)n);
        return;
    }

    /* GET /api/ls?path=... */
    if (seq(method, "GET") && seq(target, "/api/ls")) {
        char fpath[128];
        if (!extract_query_param(query, "path", fpath, sizeof(fpath)) || !fpath[0]) {
            fpath[0] = 'A'; fpath[1] = ':'; fpath[2] = '\\'; fpath[3] = '\0';
        }
        int rc = bridge_rpc(S1_BR_CMD_LS, fpath, 0u, 0u, 0u);
        if (rc != S1_BR_OK) { send_http_resp(cfd, "500 Internal Server Error", "application/json", "[]", 2u); return; }
        uint32_t dlen = g_ctrl->data_len;
        if (dlen > sizeof(s_io_buf)) dlen = sizeof(s_io_buf);
        for (uint32_t k = 0u; k < dlen; ++k) s_io_buf[k] = g_data[k];
        send_http_resp(cfd, "200 OK", "application/json", s_io_buf, dlen);
        return;
    }

    /* GET /api/file?path=... (&dl=1) with 256 KiB streaming & HTTP Range 206 support */
    if (seq(method, "GET") && seq(target, "/api/file")) {
        char fpath[128], dl[8];
        if (!extract_query_param(query, "path", fpath, sizeof(fpath)) || !fpath[0]) {
            send_http_resp(cfd, "400 Bad Request", "text/plain", "missing path", 12u);
            return;
        }
        int force_dl = extract_query_param(query, "dl", dl, sizeof(dl)) && dl[0] == '1';
        uint32_t first_off = has_range ? range_start : 0u;
        uint32_t max_blk   = (g_data_cap <= sizeof(s_io_buf)) ? g_data_cap : (uint32_t)sizeof(s_io_buf);
        int rc = bridge_rpc(S1_BR_CMD_READ_FILE, fpath, first_off, max_blk, 0u);
        if (rc != S1_BR_OK) { send_http_resp(cfd, "404 Not Found", "text/plain", "not found", 9u); return; }

        uint32_t total = g_ctrl->arg1;
        uint32_t got   = g_ctrl->data_len;
        if (got > max_blk) got = max_blk;

        uint32_t start = has_range ? range_start : 0u;
        uint32_t end   = (total > 0u) ? (total - 1u) : 0u;
        if (has_range && range_end < end) end = range_end;
        if (has_range && start >= total && total > 0u) {
            send_http_resp(cfd, "416 Range Not Satisfiable", "text/plain", "", 0u);
            return;
        }
        uint32_t send_len = (total > 0u) ? (end - start + 1u) : 0u;
        if (got > send_len) got = send_len;
        burst_copy_fast(s_io_buf, (const void *)g_data, got);

        const char *base = fpath;
        for (const char *p = fpath; *p; ++p) if (*p == '\\' || *p == '/') base = p + 1;

        char hdr[512];
        StrBuf b = { hdr, 0u, sizeof(hdr) };
        sb_puts(&b, has_range ? "HTTP/1.1 206 Partial Content\r\n" : "HTTP/1.1 200 OK\r\n");
        sb_puts(&b, "Content-Type: "); sb_puts(&b, force_dl ? "application/octet-stream" : mime_for_path(fpath)); sb_puts(&b, "\r\n");
        sb_puts(&b, "Accept-Ranges: bytes\r\n");
        if (has_range && total > 0u) {
            sb_puts(&b, "Content-Range: bytes "); sb_u32(&b, start); sb_putc(&b, '-');
            sb_u32(&b, end); sb_putc(&b, '/'); sb_u32(&b, total); sb_puts(&b, "\r\n");
        }
        if (force_dl) {
            sb_puts(&b, "Content-Disposition: attachment; filename=\""); sb_puts(&b, base); sb_puts(&b, "\"\r\n");
        }
        sb_puts(&b, "Content-Length: "); sb_u32(&b, send_len); sb_puts(&b, "\r\n");
        sb_puts(&b, "Access-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n");
        if (send_all(cfd, hdr, b.len) != 0) return;
        if (got > 0u && send_all(cfd, s_io_buf, got) != 0) return;

        uint32_t sent = got;
        while (sent < send_len) {
            uint32_t want = send_len - sent;
            if (want > max_blk) want = max_blk;
            rc = bridge_rpc(S1_BR_CMD_READ_FILE, fpath, start + sent, want, 0u);
            if (rc != S1_BR_OK) break;
            got = g_ctrl->data_len;
            if (got == 0u) break;
            if (got > want) got = want;
            burst_copy_fast(s_io_buf, (const void *)g_data, got);
            if (send_all(cfd, s_io_buf, got) != 0) break;
            sent += got;
        }
        return;
    }

    /* POST /api/file?path=... (256 KiB chunked upload) */
    if (seq(method, "POST") && seq(target, "/api/file")) {
        char fpath[128];
        if (!extract_query_param(query, "path", fpath, sizeof(fpath)) || !fpath[0]) {
            send_http_resp(cfd, "400 Bad Request", "text/plain", "missing path", 12u);
            return;
        }
        uint32_t already = hdr_len - hdr_end, rem = content_len, off = 0u;
        uint32_t max_blk = (g_data_cap <= sizeof(s_io_buf)) ? g_data_cap : (uint32_t)sizeof(s_io_buf);
        int ok = 1;
        do {
            uint32_t chunk = 0u;
            while (chunk < max_blk && rem > 0u) {
                if (already > 0u) {
                    uint32_t take = already;
                    if (take > max_blk - chunk) take = max_blk - chunk;
                    if (take > rem) take = rem;
                    for (uint32_t k = 0u; k < take; ++k) s_io_buf[chunk + k] = (uint8_t)s_req_buf[hdr_end + k];
                    hdr_end += take; already -= take; chunk += take; rem -= take;
                } else {
                    uint32_t want = max_blk - chunk;
                    if (want > rem) want = rem;
                    long n = sc4(__NR_recv, cfd, (long)(s_io_buf + chunk), (long)want, 0);
                    if (n <= 0) { ok = 0; break; }
                    chunk += (uint32_t)n; rem -= (uint32_t)n;
                }
            }
            if (!ok) break;
            burst_copy_fast((void *)g_data, s_io_buf, chunk);
            if (bridge_rpc(S1_BR_CMD_WRITE_FILE, fpath, off, 0u, chunk) != S1_BR_OK) { ok = 0; break; }
            off += chunk;
        } while (rem > 0u);

        if (ok) {
            char msg[64]; StrBuf mb = { msg, 0u, sizeof(msg) };
            sb_puts(&mb, "{\"ok\":1,\"written\":"); sb_u32(&mb, off); sb_puts(&mb, "}");
            send_http_resp(cfd, "200 OK", "application/json", msg, mb.len);
        } else {
            send_http_resp(cfd, "500 Internal Server Error", "text/plain", "upload failed (check 8.3 name)", 30u);
        }
        return;
    }

    /* DELETE /api/file?path=... */
    if (seq(method, "DELETE") && seq(target, "/api/file")) {
        char fpath[128];
        if (!extract_query_param(query, "path", fpath, sizeof(fpath)) || !fpath[0]) {
            send_http_resp(cfd, "400 Bad Request", "text/plain", "missing path", 12u);
            return;
        }
        int rc = bridge_rpc(S1_BR_CMD_DELETE_FILE, fpath, 0u, 0u, 0u);
        send_http_resp(cfd, rc == S1_BR_OK ? "200 OK" : "500 Internal Server Error",
                       "application/json", rc == S1_BR_OK ? "{\"ok\":1}" : "{\"ok\":0}", 8u);
        return;
    }

    /* POST /api/mkdir?path=... */
    if (seq(method, "POST") && seq(target, "/api/mkdir")) {
        char fpath[128];
        if (!extract_query_param(query, "path", fpath, sizeof(fpath)) || !fpath[0]) {
            send_http_resp(cfd, "400 Bad Request", "text/plain", "missing path", 12u);
            return;
        }
        int rc = bridge_rpc(S1_BR_CMD_MKDIR, fpath, 0u, 0u, 0u);
        send_http_resp(cfd, rc == S1_BR_OK ? "200 OK" : "500 Internal Server Error",
                       "application/json", rc == S1_BR_OK ? "{\"ok\":1}" : "{\"ok\":0}", 8u);
        return;
    }

    send_http_resp(cfd, "404 Not Found", "text/plain", "not found", 9u);
}

__attribute__((used))
static void server_main(void) {
    long pid = sc0(__NR_fork);
    if (pid > 0) sc1(__NR_exit, 0);
    if (pid < 0) sc1(__NR_exit, 1);
    sc0(__NR_setsid);
    sc1(__NR_close, 0); sc1(__NR_close, 1); sc1(__NR_close, 2);

    long memfd = sc3(__NR_open, (long)"/dev/mem", O_RDWR | O_SYNC, 0);
    if (memfd >= 0) {
        long mapped = sc6(__NR_mmap2, 0, S1_BRIDGE_MAP_SIZE,
                          PROT_READ | PROT_WRITE, MAP_SHARED,
                          memfd, S1_BRIDGE_CTRL_PA >> 12);
        if ((uint32_t)mapped < 0xFFFFF000u) {
            g_ctrl     = (volatile S1BridgeCtrl *)(uintptr_t)mapped;
            g_data     = (volatile uint8_t *)(uintptr_t)(mapped + (S1_BRIDGE_DATA_PA - S1_BRIDGE_CTRL_PA));
            g_data_cap = S1_BRIDGE_DATA_SIZE;

            /* Read S1ElfStageHdr @ 0x810B0000 to locate 512 KiB Normal-Non-Cacheable RAM buffer */
            long shmap = sc6(__NR_mmap2, 0, 4096, PROT_READ, MAP_SHARED, memfd, S1_ELF_STAGE_HDR_PA >> 12);
            if ((uint32_t)shmap < 0xFFFFF000u) {
                const volatile S1ElfStageHdr *sh = (const volatile S1ElfStageHdr *)(uintptr_t)shmap;
                uint32_t fpa = sh->fast_buf_pa;
                uint32_t fsz = sh->fast_buf_size;
                if (sh->magic == S1_ELF_STAGE_MAGIC && fpa >= 0x82000000u && fpa < 0x84000000u &&
                    fsz >= S1_BRIDGE_DATA_SIZE && fsz <= S1_FAST_BUF_MAX_SIZE) {
                    long fmap = sc6(__NR_mmap2, 0, fsz, PROT_READ | PROT_WRITE, MAP_SHARED, memfd, fpa >> 12);
                    if ((uint32_t)fmap < 0xFFFFF000u) {
                        g_data     = (volatile uint8_t *)(uintptr_t)fmap;
                        g_data_cap = fsz;
                        g_ctrl->fast_buf_pa   = fpa;
                        g_ctrl->fast_buf_size = fsz;
                    }
                }
            }

            uint32_t my_pid = (uint32_t)sc0(__NR_getpid);
            g_my_pid = my_pid;
            if (g_ctrl->rtos_reserved > 1u && g_ctrl->rtos_reserved != my_pid) {
                sc2(__NR_kill, (long)g_ctrl->rtos_reserved, 9 /* SIGKILL */);
                g_ctrl->rtos_reserved = 0u;
                sleep_ms(150u);
            }
            g_ctrl->linux_pid       = my_pid;
            g_ctrl->linux_port      = S1_WEB_HTTP_PORT;
            g_ctrl->linux_last_err  = 0;
            g_ctrl->linux_heartbeat = 1u;
            g_ctrl->linux_ready     = 1u;
        }
        sc1(__NR_close, memfd);
    }

    int sfd = (int)sc3(__NR_socket, AF_INET, SOCK_STREAM, 0);
    if (sfd < 0) { if (g_ctrl) g_ctrl->linux_last_err = sfd; sc1(__NR_exit, 2); }

    int one = 1;
    sc5(__NR_setsockopt, sfd, SOL_SOCKET, SO_REUSEADDR, (long)&one, sizeof(one));

    struct { uint16_t sin_family; uint16_t sin_port; uint32_t sin_addr; uint8_t sin_zero[8]; } addr;
    addr.sin_family = AF_INET;
    addr.sin_port   = (uint16_t)(((S1_WEB_HTTP_PORT & 0xFFu) << 8) | ((S1_WEB_HTTP_PORT >> 8) & 0xFFu));
    addr.sin_addr   = 0u;
    for (int k = 0; k < 8; ++k) addr.sin_zero[k] = 0u;

    long brc = sc3(__NR_bind, sfd, (long)&addr, sizeof(addr));
    if (brc < 0) { if (g_ctrl) g_ctrl->linux_last_err = (int32_t)brc; sc1(__NR_close, sfd); sc1(__NR_exit, 3); }
    long lrc = sc2(__NR_listen, sfd, 8);
    if (lrc < 0) { if (g_ctrl) g_ctrl->linux_last_err = (int32_t)lrc; sc1(__NR_close, sfd); sc1(__NR_exit, 4); }

    struct { int fd; short events; short revents; } pfd = { sfd, POLLIN, 0 };
    uint32_t loops = 0u;
    for (;;) {
        handle_wifi_control();
        pfd.revents = 0;
        long pr = sc3(__NR_poll, (long)&pfd, 1, 500);
        if (g_ctrl) g_ctrl->linux_heartbeat++;
        if ((++loops & 3u) == 0u) refresh_ip_str();
        if (pr > 0 && (pfd.revents & POLLIN)) {
            int cfd = (int)sc3(__NR_accept, sfd, 0, 0);
            if (cfd >= 0) {
                handle_client(cfd);
                sc1(__NR_close, cfd);
            }
        }
    }
}

__attribute__((naked, section(".text._start")))
void _start(void) {
    __asm__ volatile(
        "bic sp, sp, #7\n\t"
        "bl  server_main\n\t"
        "mov r0, #0\n\t"
        "mov r7, #1\n\t"
        "svc #0\n\t"
    );
}
