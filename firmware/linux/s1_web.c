/* S1_WEB.ELF: Standalone Zero-Dependency ARMv7 Linux HTTP + Shared-Memory Daemon
 * for Lutista+ (DC-S1 V2.40).
 *
 * Compiled with arm-none-eabi-gcc (-mcpu=cortex-a7 -marm -mfloat-abi=soft -nostdlib -static).
 * Runs in Linux CPU3 userspace (/tmp/s1_web), maps 0x81000000 via /dev/mem (O_SYNC),
 * listens on 0.0.0.0:8080, and proxies all SD/CFexpress file operations through RTOS
 * LINUX.S1P (s1_fs.c) so there is zero dual-core filesystem contention.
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
#define __NR_setsid      66
#define __NR_syslog      103
#define __NR_wait4       114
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

#define O_RDWR           2
#define O_SYNC           0x101000
#define PROT_READ        1
#define PROT_WRITE       2
#define MAP_SHARED       1

#define AF_INET          2
#define SOCK_STREAM      1
#define SOL_SOCKET       1
#define SO_REUSEADDR     2
#define SO_RCVTIMEO      20
#define SO_SNDTIMEO      21
#define MSG_NOSIGNAL     0x4000
#define POLLIN           0x0001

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
static uint32_t slen(const char *s) {
    uint32_t n = 0u;
    while (s[n]) n++;
    return n;
}

static int sstarts(const char *s, const char *pfx) {
    while (*pfx) {
        if (*s++ != *pfx++) return 0;
    }
    return 1;
}

static char to_lower_ch(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static int sstarts_ci(const char *s, const char *pfx) {
    while (*pfx) {
        if (to_lower_ch(*s++) != to_lower_ch(*pfx++)) return 0;
    }
    return 1;
}

static uint32_t parse_u32(const char *s) {
    uint32_t v = 0u;
    while (*s == ' ' || *s == '\t') s++;
    while (*s >= '0' && *s <= '9') {
        v = v * 10u + (uint32_t)(*s - '0');
        s++;
    }
    return v;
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
            int hi = hex_val(src[i + 1u]);
            int lo = hex_val(src[i + 2u]);
            if (hi >= 0 && lo >= 0) {
                dst[o++] = (char)((hi << 4) | lo);
                i += 2u;
                continue;
            }
        } else if (src[i] == '+') {
            dst[o++] = ' ';
            continue;
        }
        dst[o++] = src[i];
    }
    dst[o] = '\0';
}

typedef struct StrBuf {
    char    *p;
    uint32_t len;
    uint32_t cap;
} StrBuf;

static void sb_putc(StrBuf *b, char c) {
    if (b->len + 1u < b->cap) b->p[b->len++] = c;
}
static void sb_puts(StrBuf *b, const char *s) {
    while (*s) sb_putc(b, *s++);
}
static void sb_u32(StrBuf *b, uint32_t v) {
    char tmp[12];
    uint32_t n = 0u;
    if (v == 0u) { sb_putc(b, '0'); return; }
    while (v > 0u && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n > 0u) sb_putc(b, tmp[--n]);
}
static void sb_i32(StrBuf *b, int32_t v) {
    if (v < 0) { sb_putc(b, '-'); sb_u32(b, (uint32_t)(-v)); }
    else sb_u32(b, (uint32_t)v);
}

/* ---------- Shared memory bridge ---------- */
static volatile S1BridgeCtrl *g_ctrl = 0;
static volatile uint8_t      *g_data = 0;

static int bridge_rpc(uint32_t cmd, const char *path, uint32_t arg0, uint32_t arg1, uint32_t data_len) {
    if (!g_ctrl || g_ctrl->magic != S1_BRIDGE_MAGIC || !g_ctrl->rtos_ready) {
        return S1_BR_ERR_UNSUP;
    }
    for (uint32_t i = 0u; i < sizeof(g_ctrl->path); ++i) g_ctrl->path[i] = '\0';
    if (path) {
        for (uint32_t i = 0u; i + 1u < sizeof(g_ctrl->path) && path[i]; ++i) {
            g_ctrl->path[i] = path[i];
        }
    }
    g_ctrl->cmd      = cmd;
    g_ctrl->arg0     = arg0;
    g_ctrl->arg1     = arg1;
    g_ctrl->data_len = data_len;
    g_ctrl->status   = 0;
    __asm__ volatile("dmb sy" ::: "memory");

    uint32_t seq = g_ctrl->req_seq + 1u;
    g_ctrl->req_seq = seq;
    __asm__ volatile("dmb sy" ::: "memory");

    /* Wait up to 4 seconds for RTOS uiTSK scheduler to service the RPC */
    for (uint32_t wait_ms = 0u; wait_ms < 4000u; wait_ms += 10u) {
        __asm__ volatile("dmb sy" ::: "memory");
        if (g_ctrl->ack_seq == seq) {
            return g_ctrl->status;
        }
        sleep_ms(10u);
    }
    return S1_BR_ERR_IO;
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
    sb_puts(&b, "Access-Control-Allow-Headers: Content-Type\r\n");
    sb_puts(&b, "Cache-Control: no-cache\r\n");
    sb_puts(&b, "Connection: close\r\n\r\n");
    send_all(fd, hdr, b.len);
    if (body && body_len > 0u) send_all(fd, body, body_len);
}

/* ---------- Built-in Mobile Companion Web UI ---------- */
static const char k_index_html[] =
"<!doctype html><html><head><meta charset=utf-8>"
"<meta name=viewport content='width=device-width,initial-scale=1'>"
"<title>Lutista+ S1 Companion</title>"
"<style>"
"body{margin:0;font-family:-apple-system,sans-serif;background:#111;color:#eee;padding:12px}"
"h1{font-size:18px;margin:0 0 10px;color:#f5b041}"
".card{background:#1c1c1e;border-radius:10px;padding:12px;margin-bottom:12px}"
".row{display:flex;gap:8px;flex-wrap:wrap;align-items:center;margin-bottom:8px}"
"button,input{background:#2c2c2e;color:#fff;border:1px solid #444;border-radius:6px;padding:7px 10px;font-size:14px}"
"button.pri{background:#d48806;border-color:#d48806;color:#000;font-weight:600}"
"button.del{background:#7f1d1d;border-color:#991b1b}"
".item{display:flex;justify-content:space-between;align-items:center;padding:8px 0;border-bottom:1px solid #2c2c2e}"
".name{word-break:break-all;cursor:pointer;flex:1}"
".dir{color:#f5b041;font-weight:600}"
".sz{color:#999;font-size:12px;margin:0 8px}"
"pre{background:#000;color:#9f9;padding:8px;border-radius:6px;overflow:auto;max-height:260px;font-size:11px;white-space:pre-wrap}"
"</style></head><body>"
"<h1>Lumix S1 · Lutista+ Companion</h1>"
"<div class=card><div id=st>Loading...</div></div>"
"<div class=card>"
"<div class=row>"
"<button onclick=\"go('A:\\\\')\">CFexpress (A:)</button>"
"<button onclick=\"go('B:\\\\')\">SD Card (B:)</button>"
"<button onclick=\"go('A:\\\\LUT')\">A:\\LUT</button>"
"<button onclick=up()>Up</button>"
"<button onclick=ls()>Refresh</button>"
"</div>"
"<div class=row><b id=cwd>A:\\</b></div>"
"<div class=row>"
"<input type=file id=f style='flex:1'>"
"<button class=pri onclick=upload()>Upload</button>"
"</div>"
"<div id=list></div>"
"</div>"
"<div class=card>"
"<div class=row><b>Linux dmesg</b><button onclick=loadLog()>Refresh</button></div>"
"<pre id=log>(click Refresh)</pre>"
"</div>"
"<script>"
"let CWD='A:\\\\';"
"async function st(){try{let r=await fetch('/api/status');let j=await r.json();"
"document.getElementById('st').textContent=`Drive ${j.drive}: | Plugins ${j.plugins} | Hooks ${j.hooks} | RTOS HB ${j.rtos_hb} | Linux PID ${j.linux_pid} HB ${j.linux_hb} | Req ${j.req_count}`;"
"}catch(e){document.getElementById('st').textContent='Offline: '+e;}}"
"function go(p){CWD=p;ls();}"
"function up(){let p=CWD.replace(/\\\\+$/,'');let i=p.lastIndexOf('\\\\');CWD=(i>1)?p.slice(0,i+1):p.slice(0,2)+'\\\\';ls();}"
"async function ls(){document.getElementById('cwd').textContent=CWD;"
"let el=document.getElementById('list');el.textContent='Loading...';"
"try{let r=await fetch('/api/ls?path='+encodeURIComponent(CWD));let arr=await r.json();"
"if(!Array.isArray(arr)){el.textContent=JSON.stringify(arr);return;}"
"el.innerHTML='';arr.forEach(x=>{let d=document.createElement('div');d.className='item';"
"let fp=CWD.endsWith('\\\\')?CWD+x.name:CWD+'\\\\'+x.name;"
"let n=document.createElement('span');n.className='name'+(x.dir?' dir':'');"
"n.textContent=(x.dir?'[DIR] ':'')+x.name;"
"if(x.dir)n.onclick=()=>go(fp);"
"let s=document.createElement('span');s.className='sz';s.textContent=x.dir?'':x.size+' B';"
"d.append(n,s);"
"if(!x.dir){let dl=document.createElement('button');dl.textContent='DL';"
"dl.onclick=()=>location.href='/api/file?path='+encodeURIComponent(fp);"
"let rm=document.createElement('button');rm.className='del';rm.textContent='Del';"
"rm.onclick=async()=>{if(!confirm('Delete '+fp+'?'))return;await fetch('/api/file?path='+encodeURIComponent(fp),{method:'DELETE'});ls();};"
"d.append(dl,rm);}el.append(d);});}catch(e){el.textContent='Error: '+e;}}"
"async function upload(){let inp=document.getElementById('f');if(!inp.files.length)return;"
"let f=inp.files[0];let fp=CWD.endsWith('\\\\')?CWD+f.name:CWD+'\\\\'+f.name;"
"let r=await fetch('/api/file?path='+encodeURIComponent(fp),{method:'POST',body:f});"
"alert(await r.text());ls();}"
"async function loadLog(){let r=await fetch('/api/dmesg');document.getElementById('log').textContent=await r.text();}"
"st();ls();setInterval(st,2000);"
"</script></body></html>";

/* ---------- Request buffers (static BSS, zero malloc) ---------- */
static char    s_req_buf[8192];
static uint8_t s_io_buf[131072]; /* 128 KiB streaming chunk */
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

static void handle_client(int cfd) {
    /* Set 5s receive/send timeout so a stalled phone never hangs the loop */
    struct { long tv_sec; long tv_usec; } tv = { 5, 0 };
    sc5(__NR_setsockopt, cfd, SOL_SOCKET, SO_RCVTIMEO, (long)&tv, sizeof(tv));
    sc5(__NR_setsockopt, cfd, SOL_SOCKET, SO_SNDTIMEO, (long)&tv, sizeof(tv));

    uint32_t hdr_len = 0u;
    uint32_t hdr_end = 0u;
    while (hdr_len + 1u < sizeof(s_req_buf)) {
        long n = sc4(__NR_recv, cfd, (long)(s_req_buf + hdr_len), (long)(sizeof(s_req_buf) - 1u - hdr_len), 0);
        if (n <= 0) break;
        hdr_len += (uint32_t)n;
        s_req_buf[hdr_len] = '\0';
        for (uint32_t i = 0u; i + 3u < hdr_len; ++i) {
            if (s_req_buf[i] == '\r' && s_req_buf[i+1] == '\n' &&
                s_req_buf[i+2] == '\r' && s_req_buf[i+3] == '\n') {
                hdr_end = i + 4u;
                break;
            }
        }
        if (hdr_end) break;
    }
    if (!hdr_end) return;

    if (g_ctrl) g_ctrl->linux_req_count++;

    /* Parse request line: METHOD TARGET HTTP/1.x */
    char method[12];
    char target[256];
    uint32_t i = 0u, m = 0u, t = 0u;
    while (i < hdr_end && s_req_buf[i] != ' ' && m + 1u < sizeof(method)) method[m++] = s_req_buf[i++];
    method[m] = '\0';
    while (i < hdr_end && s_req_buf[i] == ' ') i++;
    while (i < hdr_end && s_req_buf[i] != ' ' && s_req_buf[i] != '\r' && t + 1u < sizeof(target)) target[t++] = s_req_buf[i++];
    target[t] = '\0';

    /* Split target into path and query */
    const char *query = 0;
    for (uint32_t j = 0u; target[j]; ++j) {
        if (target[j] == '?') {
            target[j] = '\0';
            query = &target[j + 1u];
            break;
        }
    }

    /* Parse Content-Length header if present */
    uint32_t content_len = 0u;
    for (uint32_t j = 0u; j < hdr_end; ++j) {
        if (s_req_buf[j] == '\n' && j + 16u < hdr_end) {
            if (sstarts_ci(&s_req_buf[j + 1u], "content-length:")) {
                content_len = parse_u32(&s_req_buf[j + 16u]);
                break;
            }
        }
    }

    if (sstarts(method, "OPTIONS")) {
        send_http_resp(cfd, "204 No Content", "text/plain", 0, 0u);
        return;
    }

    /* Route 1: GET / -> Web UI */
    if (sstarts(method, "GET") && target[0] == '/' && target[1] == '\0') {
        send_http_resp(cfd, "200 OK", "text/html; charset=utf-8", k_index_html, slen(k_index_html));
        return;
    }

    /* Route 2: GET /api/status */
    if (sstarts(method, "GET") && sstarts(target, "/api/status") && target[11] == '\0') {
        char json[384];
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
        sb_puts(&b, "}");
        send_http_resp(cfd, "200 OK", "application/json", json, b.len);
        return;
    }

    /* Route 3: GET /api/dmesg */
    if (sstarts(method, "GET") && sstarts(target, "/api/dmesg") && target[10] == '\0') {
        long n = sc3(__NR_syslog, 3 /* SYSLOG_ACTION_READ_ALL */, (long)s_kmsg_buf, sizeof(s_kmsg_buf) - 1u);
        if (n < 0) n = 0;
        send_http_resp(cfd, "200 OK", "text/plain; charset=utf-8", s_kmsg_buf, (uint32_t)n);
        return;
    }

    /* Route 4: GET /api/ls?path=... */
    if (sstarts(method, "GET") && sstarts(target, "/api/ls") && target[7] == '\0') {
        char fpath[128];
        if (!extract_query_param(query, "path", fpath, sizeof(fpath)) || !fpath[0]) {
            fpath[0] = 'A'; fpath[1] = ':'; fpath[2] = '\\'; fpath[3] = '\0';
        }
        int rc = bridge_rpc(S1_BR_CMD_LS, fpath, 0u, 0u, 0u);
        if (rc != S1_BR_OK) {
            char err[64]; StrBuf eb = { err, 0u, sizeof(err) };
            sb_puts(&eb, "{\"error\":"); sb_i32(&eb, rc); sb_puts(&eb, "}");
            send_http_resp(cfd, "500 Internal Server Error", "application/json", err, eb.len);
            return;
        }
        uint32_t dlen = g_ctrl->data_len;
        if (dlen > sizeof(s_io_buf)) dlen = sizeof(s_io_buf);
        for (uint32_t k = 0u; k < dlen; ++k) s_io_buf[k] = g_data[k];
        send_http_resp(cfd, "200 OK", "application/json", s_io_buf, dlen);
        return;
    }

    /* Route 5: GET /api/file?path=... (chunked download) */
    if (sstarts(method, "GET") && sstarts(target, "/api/file") && target[9] == '\0') {
        char fpath[128];
        if (!extract_query_param(query, "path", fpath, sizeof(fpath)) || !fpath[0]) {
            send_http_resp(cfd, "400 Bad Request", "text/plain", "missing path", 12u);
            return;
        }
        /* First chunk also returns total file size in arg1 */
        int rc = bridge_rpc(S1_BR_CMD_READ_FILE, fpath, 0u, sizeof(s_io_buf), 0u);
        if (rc != S1_BR_OK) {
            send_http_resp(cfd, "404 Not Found", "text/plain", "open/read failed", 16u);
            return;
        }
        uint32_t total = g_ctrl->arg1;
        uint32_t got   = g_ctrl->data_len;
        if (got > sizeof(s_io_buf)) got = sizeof(s_io_buf);
        for (uint32_t k = 0u; k < got; ++k) s_io_buf[k] = g_data[k];

        /* Extract basename for Content-Disposition */
        const char *base = fpath;
        for (const char *p = fpath; *p; ++p) if (*p == '\\' || *p == '/') base = p + 1;

        char hdr[512];
        StrBuf b = { hdr, 0u, sizeof(hdr) };
        sb_puts(&b, "HTTP/1.1 200 OK\r\n");
        sb_puts(&b, "Content-Type: application/octet-stream\r\n");
        sb_puts(&b, "Content-Disposition: attachment; filename=\""); sb_puts(&b, base); sb_puts(&b, "\"\r\n");
        sb_puts(&b, "Content-Length: "); sb_u32(&b, total); sb_puts(&b, "\r\n");
        sb_puts(&b, "Access-Control-Allow-Origin: *\r\n");
        sb_puts(&b, "Connection: close\r\n\r\n");
        if (send_all(cfd, hdr, b.len) != 0) return;
        if (got > 0u && send_all(cfd, s_io_buf, got) != 0) return;

        uint32_t off = got;
        while (off < total) {
            rc = bridge_rpc(S1_BR_CMD_READ_FILE, fpath, off, sizeof(s_io_buf), 0u);
            if (rc != S1_BR_OK) break;
            got = g_ctrl->data_len;
            if (got == 0u) break;
            if (got > sizeof(s_io_buf)) got = sizeof(s_io_buf);
            for (uint32_t k = 0u; k < got; ++k) s_io_buf[k] = g_data[k];
            if (send_all(cfd, s_io_buf, got) != 0) break;
            off += got;
        }
        return;
    }

    /* Route 6: POST /api/file?path=... (chunked upload) */
    if (sstarts(method, "POST") && sstarts(target, "/api/file") && target[9] == '\0') {
        char fpath[128];
        if (!extract_query_param(query, "path", fpath, sizeof(fpath)) || !fpath[0]) {
            send_http_resp(cfd, "400 Bad Request", "text/plain", "missing path", 12u);
            return;
        }
        uint32_t already = hdr_len - hdr_end;
        uint32_t rem = content_len;
        uint32_t off = 0u;
        int ok = 1;

        /* Even for 0-byte upload, issue one create call */
        do {
            uint32_t chunk = 0u;
            while (chunk < sizeof(s_io_buf) && rem > 0u) {
                if (already > 0u) {
                    uint32_t take = already;
                    if (take > sizeof(s_io_buf) - chunk) take = sizeof(s_io_buf) - chunk;
                    if (take > rem) take = rem;
                    for (uint32_t k = 0u; k < take; ++k)
                        s_io_buf[chunk + k] = (uint8_t)s_req_buf[hdr_end + k];
                    hdr_end += take;
                    already -= take;
                    chunk   += take;
                    rem     -= take;
                } else {
                    uint32_t want = sizeof(s_io_buf) - chunk;
                    if (want > rem) want = rem;
                    long n = sc4(__NR_recv, cfd, (long)(s_io_buf + chunk), (long)want, 0);
                    if (n <= 0) { ok = 0; break; }
                    chunk += (uint32_t)n;
                    rem   -= (uint32_t)n;
                }
            }
            if (!ok) break;
            for (uint32_t k = 0u; k < chunk; ++k) g_data[k] = s_io_buf[k];
            int rc = bridge_rpc(S1_BR_CMD_WRITE_FILE, fpath, off, 0u, chunk);
            if (rc != S1_BR_OK) { ok = 0; break; }
            off += chunk;
        } while (rem > 0u);

        if (ok) {
            char msg[64]; StrBuf mb = { msg, 0u, sizeof(msg) };
            sb_puts(&mb, "{\"ok\":1,\"written\":"); sb_u32(&mb, off); sb_puts(&mb, "}");
            send_http_resp(cfd, "200 OK", "application/json", msg, mb.len);
        } else {
            send_http_resp(cfd, "500 Internal Server Error", "text/plain", "upload failed", 13u);
        }
        return;
    }

    /* Route 7: DELETE /api/file?path=... */
    if (sstarts(method, "DELETE") && sstarts(target, "/api/file") && target[9] == '\0') {
        char fpath[128];
        if (!extract_query_param(query, "path", fpath, sizeof(fpath)) || !fpath[0]) {
            send_http_resp(cfd, "400 Bad Request", "text/plain", "missing path", 12u);
            return;
        }
        int rc = bridge_rpc(S1_BR_CMD_DELETE_FILE, fpath, 0u, 0u, 0u);
        if (rc == S1_BR_OK) send_http_resp(cfd, "200 OK", "application/json", "{\"ok\":1}", 8u);
        else send_http_resp(cfd, "500 Internal Server Error", "application/json", "{\"ok\":0}", 8u);
        return;
    }

    /* Route 8: POST /api/mkdir?path=... */
    if (sstarts(method, "POST") && sstarts(target, "/api/mkdir") && target[10] == '\0') {
        char fpath[128];
        if (!extract_query_param(query, "path", fpath, sizeof(fpath)) || !fpath[0]) {
            send_http_resp(cfd, "400 Bad Request", "text/plain", "missing path", 12u);
            return;
        }
        int rc = bridge_rpc(S1_BR_CMD_MKDIR, fpath, 0u, 0u, 0u);
        if (rc == S1_BR_OK) send_http_resp(cfd, "200 OK", "application/json", "{\"ok\":1}", 8u);
        else send_http_resp(cfd, "500 Internal Server Error", "application/json", "{\"ok\":0}", 8u);
        return;
    }

    send_http_resp(cfd, "404 Not Found", "text/plain", "not found", 9u);
}

static const char k_ap_start_cmd[] =
    "export LD_LIBRARY_PATH=/usr/pvc/lib; "
    "[ -x /mnt/rfs2/usr/sbin/dhcpd ] || mount -t squashfs -n -r /dev/mtdblock1 /mnt/rfs2; "
    "pkill hostapd 2>/dev/null; pkill dhcpd 2>/dev/null; "
    "echo 1 > /dev/wmtWifi; sleep 1; "
    "echo AP > /dev/wmtWifi; sleep 1; "
    "ifconfig ap0 192.168.54.1 netmask 255.255.255.0 up; "
    "printf 'interface=ap0\\ndriver=nl80211\\nssid=Lumix-S1-Mod\\nhw_mode=g\\nchannel=6\\n"
    "auth_algs=1\\nwpa=2\\nwpa_passphrase=12345678\\nwpa_key_mgmt=WPA-PSK\\nrsn_pairwise=CCMP\\n' > /tmp/s1_hapd.conf; "
    "printf 'ddns-update-style none;\\ndefault-lease-time 600;\\nmax-lease-time 7200;\\n"
    "subnet 192.168.54.0 netmask 255.255.255.0 { range 192.168.54.10 192.168.54.50; option routers 192.168.54.1; }\\n' > /tmp/s1_dhcpd.conf; "
    ": > /tmp/s1_dhcpd.leases; "
    "/usr/pvc/bin/hostapd -B /tmp/s1_hapd.conf >/tmp/s1_hapd.log 2>&1; "
    "/usr/sbin/dhcpd -cf /tmp/s1_dhcpd.conf -lf /tmp/s1_dhcpd.leases -pf /tmp/s1_dhcpd.pid ap0 >/tmp/s1_dhcpd.log 2>&1";

static const char k_ap_stop_cmd[] =
    "pkill hostapd 2>/dev/null; pkill dhcpd 2>/dev/null; "
    "ifconfig ap0 down 2>/dev/null; echo 0 > /dev/wmtWifi 2>/dev/null";

static int run_sh_cmd(const char *cmd) {
    long pid = sc0(__NR_fork);
    if (pid == 0) {
        char *argv[4];
        argv[0] = (char *)"/bin/sh";
        argv[1] = (char *)"-c";
        argv[2] = (char *)cmd;
        argv[3] = 0;
        char *envp[3];
        envp[0] = (char *)"PATH=/sbin:/bin:/usr/sbin:/usr/bin:/usr/pvc/bin";
        envp[1] = (char *)"LD_LIBRARY_PATH=/usr/pvc/lib";
        envp[2] = 0;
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

static void handle_ap_control(void) {
    if (!g_ctrl) return;
    uint32_t want = g_ctrl->want_ap;
    if (want == 1u && g_ctrl->ap_state != 2u) {
        g_ctrl->ap_state = 1u;
        int rc = run_sh_cmd(k_ap_start_cmd);
        g_ctrl->ap_state = (rc == 0) ? 2u : 3u;
        g_ctrl->want_ap = 0u;
    } else if (want == 2u) {
        run_sh_cmd(k_ap_stop_cmd);
        g_ctrl->ap_state = 0u;
        g_ctrl->want_ap = 0u;
    }
}

__attribute__((used))
static void server_main(void) {
    /* Detach into background daemon so call_usermodehelper returns immediately */
    long pid = sc0(__NR_fork);
    if (pid > 0) sc1(__NR_exit, 0);
    if (pid < 0) sc1(__NR_exit, 1);
    sc0(__NR_setsid);
    sc1(__NR_close, 0);
    sc1(__NR_close, 1);
    sc1(__NR_close, 2);

    /* Map RTOS <-> Linux shared memory window @ 0x81000000 */
    long memfd = sc3(__NR_open, (long)"/dev/mem", O_RDWR | O_SYNC, 0);
    if (memfd >= 0) {
        long mapped = sc6(__NR_mmap2, 0, S1_BRIDGE_MAP_SIZE,
                          PROT_READ | PROT_WRITE, MAP_SHARED,
                          memfd, S1_BRIDGE_CTRL_PA >> 12);
        if ((uint32_t)mapped < 0xFFFFF000u) {
            g_ctrl = (volatile S1BridgeCtrl *)(uintptr_t)mapped;
            g_data = (volatile uint8_t *)(uintptr_t)(mapped + (S1_BRIDGE_DATA_PA - S1_BRIDGE_CTRL_PA));
            g_ctrl->linux_pid       = (uint32_t)sc0(__NR_getpid);
            g_ctrl->linux_port      = S1_WEB_HTTP_PORT;
            g_ctrl->linux_last_err  = 0;
            g_ctrl->linux_heartbeat = 1u;
            g_ctrl->linux_ready     = 1u;
        }
        sc1(__NR_close, memfd);
    }

    int sfd = (int)sc3(__NR_socket, AF_INET, SOCK_STREAM, 0);
    if (sfd < 0) {
        if (g_ctrl) g_ctrl->linux_last_err = sfd;
        sc1(__NR_exit, 2);
    }

    int one = 1;
    sc5(__NR_setsockopt, sfd, SOL_SOCKET, SO_REUSEADDR, (long)&one, sizeof(one));

    struct {
        uint16_t sin_family;
        uint16_t sin_port;
        uint32_t sin_addr;
        uint8_t  sin_zero[8];
    } addr;
    addr.sin_family = AF_INET;
    addr.sin_port   = (uint16_t)(((S1_WEB_HTTP_PORT & 0xFFu) << 8) | ((S1_WEB_HTTP_PORT >> 8) & 0xFFu));
    addr.sin_addr   = 0u; /* INADDR_ANY */
    for (int k = 0; k < 8; ++k) addr.sin_zero[k] = 0u;

    long brc = sc3(__NR_bind, sfd, (long)&addr, sizeof(addr));
    if (brc < 0) {
        if (g_ctrl) g_ctrl->linux_last_err = (int32_t)brc;
        sc1(__NR_close, sfd);
        sc1(__NR_exit, 3);
    }

    long lrc = sc2(__NR_listen, sfd, 8);
    if (lrc < 0) {
        if (g_ctrl) g_ctrl->linux_last_err = (int32_t)lrc;
        sc1(__NR_close, sfd);
        sc1(__NR_exit, 4);
    }

    struct { int fd; short events; short revents; } pfd;
    pfd.fd = sfd;
    pfd.events = POLLIN;

    for (;;) {
        handle_ap_control();
        pfd.revents = 0;
        long pr = sc3(__NR_poll, (long)&pfd, 1, 500);
        if (g_ctrl) g_ctrl->linux_heartbeat++;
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
