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
#include "s1_web_ui_gz.h"

/* ---------- ARM EABI Linux syscall numbers ---------- */
#define __NR_exit        1
#define __NR_fork        2
#define __NR_read        3
#define __NR_write       4
#define __NR_open        5
#define __NR_close       6
#define __NR_execve      11
#define __NR_getpid      20
#define __NR_access      33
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
    uint32_t max_wait = (cmd == S1_BR_CMD_UI_SET) ? 30000u : 5000u;
    for (uint32_t wait_ms = 0u; wait_ms < max_wait; ++wait_ms) {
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
    "i=0; while [ $i -lt 20 ]; do "
    "  /usr/pvc/bin/wpa_cli -iwlan0 status 2>/dev/null | grep -q 'wpa_state=COMPLETED' && break; "
    "  sleep 1; i=$((i+1)); "
    "done; "
    "sleep 1; "
    "ST=$(/usr/pvc/bin/wpa_cli -iwlan0 status 2>/dev/null | tr '\\n' ' '); "
    "echo \"[s1_sta] $ST\" > /dev/kmsg 2>/dev/null; "
    "/sbin/dhcpcd -L -t 20 wlan0 >/tmp/s1_dhcpcd.log 2>&1; "
    "if ! ifconfig wlan0 2>/dev/null | grep -q 'inet addr:'; then "
    "  sleep 1; /sbin/dhclient -1 wlan0 >/tmp/s1_dhcpcd.log 2>&1 || /sbin/dhcpcd -L -t 10 wlan0 >>/tmp/s1_dhcpcd.log 2>&1; "
    "fi; "
    "LG=$(head -n 4 /tmp/s1_wpa.log /tmp/s1_dhcpcd.log 2>/dev/null | tr '\\n' ' '); "
    "echo \"[s1_sta_log] $LG\" > /dev/kmsg 2>/dev/null";

static const char k_wifi_stop_cmd[] =
    "pkill hostapd 2>/dev/null; pkill dhcpd 2>/dev/null; "
    "pkill wpa_supplicant 2>/dev/null; pkill dhcpcd 2>/dev/null; "
    "ifconfig ap0 down 2>/dev/null; ifconfig wlan0 down 2>/dev/null; "
    "echo 0 > /dev/wmtWifi 2>/dev/null";

static int wmt_wifi_ready(void) {
    return sc2(__NR_access, (long)"/dev/wmtWifi", 0) == 0;
}

static void handle_wifi_control(void) {
    if (!g_ctrl) return;
    uint32_t want = g_ctrl->want_wifi;
    if (want == S1_WIFI_CMD_IDLE) return;
    g_ctrl->want_wifi = S1_WIFI_CMD_IDLE;

    if (want == S1_WIFI_CMD_START_AP) {
        g_ctrl->wifi_state = S1_WIFI_ST_STARTING;
        if (!wmt_wifi_ready()) {
            cstr_to_vol(g_ctrl->ip_str, sizeof(g_ctrl->ip_str), "");
            g_ctrl->linux_last_err = -19; /* -ENODEV: /dev/wmtWifi absent (camera Bluetooth OFF) */
            g_ctrl->wifi_state = S1_WIFI_ST_ERR;
            return;
        }
        g_ctrl->linux_last_err = 0;
        char ssid[32], pass[32], conf[512];
        vol_to_cstr(ssid, sizeof(ssid), g_ctrl->ap_ssid);
        vol_to_cstr(pass, sizeof(pass), g_ctrl->ap_pass);
        if (!ssid[0]) { const char *d = "S1-Lutista+"; for (int i = 0; d[i] || (ssid[i]='\0',0); ++i) ssid[i] = d[i]; }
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
        if (rc != 0) g_ctrl->linux_last_err = rc;
        g_ctrl->wifi_state = (rc == 0) ? S1_WIFI_ST_AP_UP : S1_WIFI_ST_ERR;
    } else if (want == S1_WIFI_CMD_START_STA) {
        g_ctrl->wifi_state = S1_WIFI_ST_STARTING;
        if (!wmt_wifi_ready()) {
            cstr_to_vol(g_ctrl->ip_str, sizeof(g_ctrl->ip_str), "");
            g_ctrl->linux_last_err = -19; /* -ENODEV: /dev/wmtWifi absent (camera Bluetooth OFF) */
            g_ctrl->wifi_state = S1_WIFI_ST_ERR;
            return;
        }
        g_ctrl->linux_last_err = 0;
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
        int got_ip = 0;
        for (int tries = 0; tries < 20; ++tries) {
            if (get_iface_ipv4("wlan0", ip) == 0 && ip[0]) { got_ip = 1; break; }
            sleep_ms(250u);
        }
        if (got_ip) {
            cstr_to_vol(g_ctrl->ip_str, sizeof(g_ctrl->ip_str), ip);
            g_ctrl->wifi_state = S1_WIFI_ST_STA_UP;
        } else {
            g_ctrl->wifi_state = S1_WIFI_ST_ERR;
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

static void send_http_resp_ex(int fd, const char *status_line, const char *ctype,
                              const char *extra_hdr, const void *body, uint32_t body_len) {
    char hdr[640];
    StrBuf b = { hdr, 0u, sizeof(hdr) };
    sb_puts(&b, "HTTP/1.1 "); sb_puts(&b, status_line); sb_puts(&b, "\r\n");
    sb_puts(&b, "Content-Type: "); sb_puts(&b, ctype); sb_puts(&b, "\r\n");
    sb_puts(&b, "Content-Length: "); sb_u32(&b, body_len); sb_puts(&b, "\r\n");
    sb_puts(&b, "Access-Control-Allow-Origin: *\r\n");
    sb_puts(&b, "Access-Control-Allow-Methods: GET, POST, DELETE, OPTIONS\r\n");
    sb_puts(&b, "Access-Control-Allow-Headers: Content-Type, Range\r\n");
    if (extra_hdr && extra_hdr[0]) sb_puts(&b, extra_hdr);
    else sb_puts(&b, "Cache-Control: no-cache\r\n");
    sb_puts(&b, "Connection: close\r\n\r\n");
    send_all(fd, hdr, b.len);
    if (body && body_len > 0u) send_all(fd, body, body_len);
}

static void send_http_resp(int fd, const char *status_line, const char *ctype, const void *body, uint32_t body_len) {
    send_http_resp_ex(fd, status_line, ctype, 0, body, body_len);
}

/* ---------- PWA Manifest, Service Worker & Transparent 3-Bar Brand Icon ---------- */
static const char k_icon_svg[] =
"<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 64 64\">"
"<rect x=\"8\" y=\"8\" width=\"12\" height=\"48\" rx=\"3\" fill=\"#FF4D4F\"/>"
"<rect x=\"26\" y=\"8\" width=\"12\" height=\"48\" rx=\"3\" fill=\"#2DD4BF\"/>"
"<rect x=\"44\" y=\"8\" width=\"12\" height=\"48\" rx=\"3\" fill=\"#3B82F6\"/>"
"</svg>";

static const char k_manifest_json[] =
"{\"id\":\"/\",\"name\":\"Lutista+ DC-S1 Remote\",\"short_name\":\"Lutista+\","
"\"description\":\"Lumix DC-S1 Wireless Control & Gallery\","
"\"start_url\":\"/\",\"scope\":\"/\",\"display\":\"standalone\",\"orientation\":\"any\","
"\"background_color\":\"#0B0D11\",\"theme_color\":\"#0B0D11\","
"\"icons\":["
"{\"src\":\"/icon-192.png?v=2\",\"sizes\":\"192x192\",\"type\":\"image/png\",\"purpose\":\"any\"},"
"{\"src\":\"/icon-512.png?v=2\",\"sizes\":\"512x512\",\"type\":\"image/png\",\"purpose\":\"any\"}"
"]}";

static const char k_sw_js[] =
"self.addEventListener('install',e=>{self.skipWaiting();});\n"
"self.addEventListener('activate',e=>{e.waitUntil(self.clients.claim());});\n"
"self.addEventListener('fetch',e=>{if(e.request.method==='GET')e.respondWith(fetch(e.request));});\n";

/* ---------- Request, ZIP & 512 KiB streaming buffers ---------- */
static char    s_req_buf[8192];
static uint8_t s_io_buf[S1_FAST_BUF_MAX_SIZE]; /* 512 KiB streaming chunk */
static char    s_kmsg_buf[16384];

#define S1_ZIP_MAX_FILES 128u
typedef struct ZipEntry {
    uint32_t lfh_off;
    uint32_t crc;
    uint32_t size;
    uint16_t nlen;
    char     name[48];
    char     path[96];
} ZipEntry;
static char     s_zip_body[16384];
static ZipEntry s_zip_cd[S1_ZIP_MAX_FILES];
static uint32_t s_crc_tab[256];
static int      s_crc_ready = 0;

static void crc32_init_once(void) {
    if (s_crc_ready) return;
    for (uint32_t i = 0u; i < 256u; ++i) {
        uint32_t c = i;
        for (uint32_t b = 0u; b < 8u; ++b) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        s_crc_tab[i] = c;
    }
    s_crc_ready = 1;
}
static uint32_t crc32_update(uint32_t crc, const uint8_t *buf, uint32_t len) {
    for (uint32_t i = 0u; i < len; ++i) crc = s_crc_tab[(crc ^ buf[i]) & 0xFFu] ^ (crc >> 8);
    return crc;
}
static void wr_u16_le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu); p[1] = (uint8_t)((v >> 8) & 0xFFu);
}
static void wr_u32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);         p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu); p[3] = (uint8_t)((v >> 24) & 0xFFu);
}
static int send_chunk(int fd, const void *buf, uint32_t len) {
    if (len == 0u) return send_all(fd, "0\r\n\r\n", 5u);
    static const char k_hex[] = "0123456789abcdef";
    char hdr[16];
    uint32_t n = 0u, v = len;
    char rev[10];
    while (v > 0u) { rev[n++] = k_hex[v & 0xFu]; v >>= 4; }
    uint32_t h = 0u;
    while (n > 0u) hdr[h++] = rev[--n];
    hdr[h++] = '\r'; hdr[h++] = '\n';
    if (send_all(fd, hdr, h) != 0) return -1;
    if (send_all(fd, buf, len) != 0) return -1;
    return send_all(fd, "\r\n", 2u);
}

static void handle_zip_post(int cfd, uint32_t hdr_len, uint32_t hdr_end, uint32_t content_len) {
    uint32_t already = (hdr_len > hdr_end) ? (hdr_len - hdr_end) : 0u;
    uint32_t want = content_len;
    if (want == 0u) want = already;
    if (want >= sizeof(s_zip_body)) want = (uint32_t)sizeof(s_zip_body) - 1u;

    uint32_t blen = 0u;
    if (already > 0u) {
        uint32_t take = (already > want) ? want : already;
        for (uint32_t k = 0u; k < take; ++k) s_zip_body[blen++] = s_req_buf[hdr_end + k];
    }
    while (blen < want) {
        long n = sc4(__NR_recv, cfd, (long)(s_zip_body + blen), (long)(want - blen), 0);
        if (n <= 0) break;
        blen += (uint32_t)n;
    }
    s_zip_body[blen] = '\0';

    /* Accept form body "paths=..." (URL-encoded) or raw newline-separated paths */
    const char *src = s_zip_body;
    uint32_t src_len = blen;
    if (sstarts(src, "paths=")) { src += 6; src_len -= 6u; }
    /* Decode in-place into s_kmsg_buf (16 KiB) */
    url_decode(s_kmsg_buf, sizeof(s_kmsg_buf), src, src_len);

    uint32_t req_cnt = 0u;
    const char *p = s_kmsg_buf;
    while (*p && req_cnt < S1_ZIP_MAX_FILES) {
        while (*p == '\r' || *p == '\n' || *p == ' ' || *p == '\t') p++;
        if (!*p) break;
        uint32_t len = 0u;
        char *dst = s_zip_cd[req_cnt].path;
        while (*p && *p != '\r' && *p != '\n') {
            if (len + 1u < sizeof(s_zip_cd[req_cnt].path)) dst[len++] = *p;
            p++;
        }
        dst[len] = '\0';
        if (len >= 3u) req_cnt++;
    }
    if (req_cnt == 0u) {
        send_http_resp(cfd, "400 Bad Request", "text/plain", "no files selected", 17u);
        return;
    }

    crc32_init_once();
    static const char k_zhdr[] =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: application/zip\r\n"
        "Content-Disposition: attachment; filename=\"LUTISTA_BATCH.zip\"\r\n"
        "Transfer-Encoding: chunked\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n\r\n";
    if (send_all(cfd, k_zhdr, sizeof(k_zhdr) - 1u) != 0) return;

    uint32_t max_blk = (g_data_cap <= sizeof(s_io_buf)) ? g_data_cap : (uint32_t)sizeof(s_io_buf);
    uint32_t zip_off = 0u, cd_cnt = 0u;
    int net_err = 0;

    for (uint32_t idx = 0u; idx < req_cnt && !net_err; ++idx) {
        const char *fp = s_zip_cd[idx].path;
        int rc = bridge_rpc(S1_BR_CMD_READ_FILE, fp, 0u, max_blk, 0u);
        if (rc != S1_BR_OK) continue;
        uint32_t total = g_ctrl->arg1;
        uint32_t got   = g_ctrl->data_len;
        if (got > max_blk) got = max_blk;
        if (got > total)   got = total;

        /* Stay safely under 32-bit ZIP 4 GiB offset ceiling */
        if ((uint64_t)zip_off + 128ull + (uint64_t)total >= 0xF8000000ull) break;

        /* Extract basename */
        const char *base = fp;
        for (const char *q = fp; *q; ++q) if (*q == '\\' || *q == '/') base = q + 1;
        uint16_t nlen = 0u;
        ZipEntry *ent = &s_zip_cd[cd_cnt];
        while (base[nlen] && nlen + 1u < sizeof(ent->name)) { ent->name[nlen] = base[nlen]; nlen++; }
        ent->name[nlen] = '\0';
        ent->nlen    = nlen;
        ent->lfh_off = zip_off;

        /* 1. Local File Header (30 + nlen bytes, STORE method=0, bit 3 Data Descriptor) */
        uint8_t lfh[80];
        wr_u32_le(lfh + 0,  0x04034B50u);
        wr_u16_le(lfh + 4,  20u);
        wr_u16_le(lfh + 6,  0x0008u);
        wr_u16_le(lfh + 8,  0u);
        wr_u16_le(lfh + 10, 0x0000u);
        wr_u16_le(lfh + 12, 0x5A21u);
        wr_u32_le(lfh + 14, 0u);
        wr_u32_le(lfh + 18, 0u);
        wr_u32_le(lfh + 22, 0u);
        wr_u16_le(lfh + 26, nlen);
        wr_u16_le(lfh + 28, 0u);
        for (uint16_t k = 0u; k < nlen; ++k) lfh[30u + k] = (uint8_t)ent->name[k];
        if (send_chunk(cfd, lfh, 30u + nlen) != 0) { net_err = 1; break; }
        zip_off += 30u + nlen;

        /* 2. Stream file data in 512 KiB chunks while computing IEEE CRC-32 */
        uint32_t crc = 0xFFFFFFFFu, sent = 0u;
        if (got > 0u) {
            burst_copy_fast(s_io_buf, (const void *)g_data, got);
            crc = crc32_update(crc, s_io_buf, got);
            if (send_chunk(cfd, s_io_buf, got) != 0) { net_err = 1; break; }
            sent = got;
        }
        while (sent < total) {
            uint32_t req = total - sent;
            if (req > max_blk) req = max_blk;
            rc = bridge_rpc(S1_BR_CMD_READ_FILE, fp, sent, req, 0u);
            if (rc != S1_BR_OK) { net_err = 1; break; }
            got = g_ctrl->data_len;
            if (got == 0u) { net_err = 1; break; }
            if (got > req) got = req;
            burst_copy_fast(s_io_buf, (const void *)g_data, got);
            crc = crc32_update(crc, s_io_buf, got);
            if (send_chunk(cfd, s_io_buf, got) != 0) { net_err = 1; break; }
            sent += got;
        }
        if (net_err) break;
        crc ^= 0xFFFFFFFFu;
        ent->crc  = crc;
        ent->size = sent;
        zip_off  += sent;

        /* 3. 16-byte Data Descriptor */
        uint8_t dd[16];
        wr_u32_le(dd + 0,  0x08074B50u);
        wr_u32_le(dd + 4,  crc);
        wr_u32_le(dd + 8,  sent);
        wr_u32_le(dd + 12, sent);
        if (send_chunk(cfd, dd, 16u) != 0) { net_err = 1; break; }
        zip_off += 16u;
        cd_cnt++;
    }
    if (net_err) return;

    /* 4. Central Directory Records */
    uint32_t cd_off = zip_off, cd_size = 0u;
    for (uint32_t k = 0u; k < cd_cnt; ++k) {
        const ZipEntry *ent = &s_zip_cd[k];
        uint8_t cd[96];
        wr_u32_le(cd + 0,  0x02014B50u);
        wr_u16_le(cd + 4,  20u);
        wr_u16_le(cd + 6,  20u);
        wr_u16_le(cd + 8,  0x0008u);
        wr_u16_le(cd + 10, 0u);
        wr_u16_le(cd + 12, 0x0000u);
        wr_u16_le(cd + 14, 0x5A21u);
        wr_u32_le(cd + 16, ent->crc);
        wr_u32_le(cd + 20, ent->size);
        wr_u32_le(cd + 24, ent->size);
        wr_u16_le(cd + 28, ent->nlen);
        wr_u16_le(cd + 30, 0u);
        wr_u16_le(cd + 32, 0u);
        wr_u16_le(cd + 34, 0u);
        wr_u16_le(cd + 36, 0u);
        wr_u32_le(cd + 38, 0u);
        wr_u32_le(cd + 42, ent->lfh_off);
        for (uint16_t j = 0u; j < ent->nlen; ++j) cd[46u + j] = (uint8_t)ent->name[j];
        if (send_chunk(cfd, cd, 46u + ent->nlen) != 0) return;
        cd_size += 46u + ent->nlen;
    }

    /* 5. End of Central Directory (22 bytes) + terminal 0-length chunk */
    uint8_t eocd[22];
    wr_u32_le(eocd + 0,  0x06054B50u);
    wr_u16_le(eocd + 4,  0u);
    wr_u16_le(eocd + 6,  0u);
    wr_u16_le(eocd + 8,  (uint16_t)cd_cnt);
    wr_u16_le(eocd + 10, (uint16_t)cd_cnt);
    wr_u32_le(eocd + 12, cd_size);
    wr_u32_le(eocd + 16, cd_off);
    wr_u16_le(eocd + 20, 0u);
    if (send_chunk(cfd, eocd, 22u) != 0) return;
    (void)send_chunk(cfd, 0, 0u);
}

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

/* Walk JPEG markers from `soi` (`FF D8`), skipping APPn/DQT/DHT/SOF segment lengths
 * cleanly so nested EXIF thumbnails inside APP1 never falsely trigger EOI.
 * Returns byte offset immediately after the matching EOI (`FF D9`), or 0 if incomplete. */
static uint32_t find_jpeg_end(const uint8_t *buf, uint32_t len, uint32_t soi) {
    if (soi + 4u > len || buf[soi] != 0xFFu || buf[soi + 1u] != 0xD8u) return 0u;
    uint32_t q = soi + 2u;
    int saw_sof = 0;
    while (q + 2u <= len) {
        if (buf[q] != 0xFFu) return 0u;
        while (q < len && buf[q] == 0xFFu) q++;
        if (q >= len) return 0u;
        uint8_t mk = buf[q++];
        if (mk == 0xD9u) return saw_sof ? q : 0u;
        if (mk == 0x00u || mk == 0x01u || (mk >= 0xD0u && mk <= 0xD8u)) continue;
        if (q + 2u > len) return 0u;
        uint32_t seg = ((uint32_t)buf[q] << 8) | (uint32_t)buf[q + 1u];
        if (seg < 2u || q + seg > len) return 0u;
        if ((mk >= 0xC0u && mk <= 0xC3u) || (mk >= 0xC5u && mk <= 0xC7u) ||
            (mk >= 0xC9u && mk <= 0xCBu)) saw_sof = 1;
        q += seg;
        if (mk == 0xDAu) {
            /* Entropy-coded scan: look for FF D9, ignoring FF 00 stuffing & RST0..7 */
            while (q + 1u < len) {
                if (buf[q] == 0xFFu) {
                    uint8_t n = buf[q + 1u];
                    if (n == 0xD9u) return saw_sof ? (q + 2u) : 0u;
                    if (n == 0x00u || (n >= 0xD0u && n <= 0xD7u) || n == 0xFFu) {
                        q += (n == 0xFFu) ? 1u : 2u;
                        continue;
                    }
                    break; /* another marker (e.g. progressive next scan) */
                }
                q++;
            }
        }
    }
    return 0u;
}

/* Scan header buffer for Panasonic S1 XMP rating tag `<xmp:Rating>X</xmp:Rating>` (X in '0'..'5').
 * Returns 0..5 if found, or -1 if absent. */
static int extract_xmp_rating(const uint8_t *buf, uint32_t len) {
    static const char k_pfx[12] = "<xmp:Rating>";
    static const char k_sfx[13] = "</xmp:Rating>";
    for (uint32_t p = 0u; p + 26u <= len; ++p) {
        if (buf[p] == '<' && buf[p + 1u] == 'x' && buf[p + 4u] == ':' && buf[p + 5u] == 'R') {
            int ok = 1;
            for (uint32_t k = 0u; k < 12u; ++k) if (buf[p + k] != (uint8_t)k_pfx[k]) { ok = 0; break; }
            if (ok && buf[p + 12u] >= '0' && buf[p + 12u] <= '5') {
                for (uint32_t k = 0u; k < 13u; ++k) if (buf[p + 13u + k] != (uint8_t)k_sfx[k]) { ok = 0; break; }
                if (ok) return (int)(buf[p + 12u] - '0');
            }
        }
    }
    return -1;
}

static int find_embedded_jpeg(const uint8_t *buf, uint32_t len, int prefer_largest,
                              uint32_t *out_soi, uint32_t *out_eoi) {
    uint32_t best_s = 0u, best_e = 0u, best_sz = 0u;
    for (uint32_t p = 16u; p + 4u < len; ++p) {
        if (buf[p] == 0xFFu && buf[p + 1u] == 0xD8u && buf[p + 2u] == 0xFFu) {
            uint8_t m4 = buf[p + 3u];
            if (m4 >= 0xC0u && m4 <= 0xFEu && m4 != 0xD9u) {
                uint32_t e = find_jpeg_end(buf, len, p);
                if (e > p + 512u) {
                    uint32_t sz = e - p;
                    if (!prefer_largest) { *out_soi = p; *out_eoi = e; return 1; }
                    if (sz > best_sz) { best_s = p; best_e = e; best_sz = sz; }
                }
            }
        }
    }
    if (best_sz > 512u) { *out_soi = best_s; *out_eoi = best_e; return 1; }
    return 0;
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

    /* GET / -> gzipped offline modern Web UI */
    if (seq(method, "GET") && seq(target, "/")) {
        send_http_resp_ex(cfd, "200 OK", "text/html; charset=utf-8",
                          "Content-Encoding: gzip\r\nCache-Control: no-cache\r\n",
                          k_index_html_gz, (uint32_t)sizeof(k_index_html_gz));
        return;
    }

    /* GET /manifest.webmanifest, /sw.js, /icon.svg, /icon-192.png, /icon-512.png (PWA install) */
    if (seq(method, "GET") && seq(target, "/manifest.webmanifest")) {
        send_http_resp_ex(cfd, "200 OK", "application/manifest+json",
                          "Cache-Control: no-cache\r\n",
                          k_manifest_json, (uint32_t)(sizeof(k_manifest_json) - 1u));
        return;
    }
    if (seq(method, "GET") && seq(target, "/sw.js")) {
        send_http_resp_ex(cfd, "200 OK", "application/javascript; charset=utf-8",
                          "Service-Worker-Allowed: /\r\nCache-Control: no-cache\r\n",
                          k_sw_js, (uint32_t)(sizeof(k_sw_js) - 1u));
        return;
    }
    if (seq(method, "GET") && (seq(target, "/icon.svg") || seq(target, "/favicon.ico"))) {
        send_http_resp_ex(cfd, "200 OK", "image/svg+xml",
                          "Cache-Control: public, max-age=86400\r\n",
                          k_icon_svg, (uint32_t)(sizeof(k_icon_svg) - 1u));
        return;
    }
    if (seq(method, "GET") && seq(target, "/icon-192.png")) {
        send_http_resp_ex(cfd, "200 OK", "image/png",
                          "Cache-Control: public, max-age=86400\r\n",
                          k_icon_192_png, (uint32_t)sizeof(k_icon_192_png));
        return;
    }
    if (seq(method, "GET") && seq(target, "/icon-512.png")) {
        send_http_resp_ex(cfd, "200 OK", "image/png",
                          "Cache-Control: public, max-age=86400\r\n",
                          k_icon_512_png, (uint32_t)sizeof(k_icon_512_png));
        return;
    }

    /* GET /api/thumb?path=...[&hd=1] -> Fast embedded EXIF/RW2 JPEG thumbnail extractor */
    if (seq(method, "GET") && seq(target, "/api/thumb")) {
        char fpath[128], hd_s[8];
        if (!extract_query_param(query, "path", fpath, sizeof(fpath)) || !fpath[0]) {
            send_http_resp(cfd, "400 Bad Request", "text/plain", "missing path", 12u);
            return;
        }
        int want_hd = extract_query_param(query, "hd", hd_s, sizeof(hd_s)) && hd_s[0] == '1';
        int is_rw2  = sends_ci(fpath, ".rw2");
        uint32_t max_cap = g_data_cap;
        if (max_cap > sizeof(s_io_buf)) max_cap = sizeof(s_io_buf);

        /* Pass 1: 128 KiB covers Lumix S1 50+ KiB MakerNote + EXIF thumbnail in one read;
         * Pass 2: expand to full 512 KiB for both .JPG (large EXIF/MPF) and .RW2 (JpgFromRaw). */
        uint32_t probe_len = (want_hd && is_rw2) ? max_cap : 131072u;
        if (probe_len > max_cap) probe_len = max_cap;

        uint32_t soi = 0u, eoi = 0u, got = 0u;
        for (int pass = 0; pass < 2; ++pass) {
            int rc = bridge_rpc(S1_BR_CMD_READ_FILE, fpath, 0u, probe_len, 0u);
            if (rc != S1_BR_OK || g_ctrl->data_len < 64u) break;
            got = g_ctrl->data_len;
            if (got > sizeof(s_io_buf)) got = sizeof(s_io_buf);
            burst_copy_fast(s_io_buf, (const void *)g_data, got);
            if (find_embedded_jpeg(s_io_buf, got, want_hd, &soi, &eoi)) break;
            if (probe_len >= max_cap || got < probe_len) break;
            probe_len = max_cap;
        }
        int rating = (got >= 32u) ? extract_xmp_rating(s_io_buf, got) : -1;
        char thdr[128];
        StrBuf tb = { thdr, 0u, sizeof(thdr) };
        sb_puts(&tb, "Cache-Control: no-cache\r\n");
        if (rating >= 0) {
            sb_puts(&tb, "Access-Control-Expose-Headers: X-S1-Rating\r\nX-S1-Rating: ");
            sb_u32(&tb, (uint32_t)rating);
            sb_puts(&tb, "\r\n");
        }
        thdr[tb.len] = '\0';

        if (eoi > soi + 512u) {
            send_http_resp_ex(cfd, "200 OK", "image/jpeg", thdr, s_io_buf + soi, eoi - soi);
            return;
        }
        /* Small standalone JPG without EXIF thumb: serve directly if <= probe_len */
        if ((sends_ci(fpath, ".jpg") || sends_ci(fpath, ".jpeg")) &&
            got > 0u && g_ctrl->arg1 > 0u && g_ctrl->arg1 <= got &&
            s_io_buf[0] == 0xFFu && s_io_buf[1] == 0xD8u) {
            send_http_resp_ex(cfd, "200 OK", "image/jpeg", thdr, s_io_buf, got);
            return;
        }
        send_http_resp(cfd, "404 Not Found", "text/plain", "no thumb", 8u);
        return;
    }

    /* GET /api/rating?path=... -> Fast XMP rating query (0..5 or -1) */
    if (seq(method, "GET") && seq(target, "/api/rating")) {
        char fpath[128];
        if (!extract_query_param(query, "path", fpath, sizeof(fpath)) || !fpath[0]) {
            send_http_resp(cfd, "400 Bad Request", "application/json", "{\"rating\":-1}", 13u);
            return;
        }
        uint32_t probe_len = 131072u;
        if (probe_len > g_data_cap) probe_len = g_data_cap;
        if (probe_len > sizeof(s_io_buf)) probe_len = sizeof(s_io_buf);
        int rating = -1;
        if (bridge_rpc(S1_BR_CMD_READ_FILE, fpath, 0u, probe_len, 0u) == S1_BR_OK && g_ctrl->data_len >= 32u) {
            uint32_t got = g_ctrl->data_len;
            if (got > sizeof(s_io_buf)) got = sizeof(s_io_buf);
            burst_copy_fast(s_io_buf, (const void *)g_data, got);
            rating = extract_xmp_rating(s_io_buf, got);
        }
        char msg[48]; StrBuf mb = { msg, 0u, sizeof(msg) };
        sb_puts(&mb, "{\"rating\":");
        if (rating < 0) sb_puts(&mb, "-1");
        else sb_u32(&mb, (uint32_t)rating);
        sb_puts(&mb, "}");
        send_http_resp(cfd, "200 OK", "application/json", msg, mb.len);
        return;
    }

    /* POST /api/rating?path=...&v=0..5 -> In-place 1-byte XMP star rating update */
    if (seq(method, "POST") && seq(target, "/api/rating")) {
        char fpath[128], vs[8];
        if (!extract_query_param(query, "path", fpath, sizeof(fpath)) || !fpath[0] ||
            !extract_query_param(query, "v", vs, sizeof(vs))) {
            send_http_resp(cfd, "400 Bad Request", "application/json", "{\"ok\":0}", 8u);
            return;
        }
        uint32_t rv = parse_u32(vs);
        if (rv > 5u) { send_http_resp(cfd, "400 Bad Request", "application/json", "{\"ok\":0}", 8u); return; }
        int rc = bridge_rpc(S1_BR_CMD_SET_RATING, fpath, rv, 0u, 0u);
        if (rc == S1_BR_OK) {
            char msg[64]; StrBuf mb = { msg, 0u, sizeof(msg) };
            sb_puts(&mb, "{\"ok\":1,\"rating\":"); sb_u32(&mb, rv);
            sb_puts(&mb, ",\"patched\":"); sb_u32(&mb, g_ctrl->arg1); sb_puts(&mb, "}");
            send_http_resp(cfd, "200 OK", "application/json", msg, mb.len);
        } else {
            send_http_resp(cfd, "400 Bad Request", "application/json", "{\"ok\":0,\"err\":\"no_xmp\"}", 23u);
        }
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
        if (rc == S1_BR_OK) {
            uint32_t dlen = g_ctrl->data_len;
            if (dlen > 0u && dlen < sizeof(s_io_buf)) {
                for (uint32_t k = 0u; k < dlen; ++k) s_io_buf[k] = g_data[k];
                send_http_resp(cfd, "200 OK", "application/json; charset=utf-8", s_io_buf, dlen);
            } else {
                send_http_resp(cfd, "200 OK", "application/json", "{\"ok\":1}", 8u);
            }
        } else {
            send_http_resp(cfd, "400 Bad Request", "application/json", "{\"ok\":0}", 8u);
        }
        return;
    }

    /* POST /api/ui/text?ok=1&text=... (submit remote text input dialog to RTOS) */
    if (seq(method, "POST") && seq(target, "/api/ui/text")) {
        char oks[8], txt[64];
        int ok = extract_query_param(query, "ok", oks, sizeof(oks)) && oks[0] == '1';
        txt[0] = '\0';
        (void)extract_query_param(query, "text", txt, sizeof(txt));
        int rc = bridge_rpc(S1_BR_CMD_UI_TEXT, txt, (uint32_t)ok, 0u, 0u);
        if (rc == S1_BR_OK) {
            uint32_t dlen = g_ctrl->data_len;
            if (dlen > 0u && dlen < sizeof(s_io_buf)) {
                for (uint32_t k = 0u; k < dlen; ++k) s_io_buf[k] = g_data[k];
                send_http_resp(cfd, "200 OK", "application/json; charset=utf-8", s_io_buf, dlen);
            } else {
                send_http_resp(cfd, "200 OK", "application/json", "{\"ok\":1}", 8u);
            }
        } else {
            send_http_resp(cfd, "400 Bad Request", "application/json", "{\"ok\":0}", 8u);
        }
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

    /* POST /api/zip -> Streaming zero-compression STORE-mode batch ZIP download */
    if (seq(method, "POST") && seq(target, "/api/zip")) {
        handle_zip_post(cfd, hdr_len, hdr_end, content_len);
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
