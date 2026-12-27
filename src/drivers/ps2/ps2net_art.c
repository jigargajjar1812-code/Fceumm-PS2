#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <sys/stat.h>
#include <kernel.h>
#include <loadfile.h>
#include <netman.h>
#include <ps2ip.h>

#include "ps2fceu.h"
#include "ps2net_art.h"

extern vars Settings;

extern unsigned char netman_irx[];
extern unsigned int size_netman_irx;
extern unsigned char smap_irx[];
extern unsigned int size_smap_irx;

#define MAX_ART_BYTES     (512 * 1024)
#define HDR_BUF_SIZE      2048
#define MISS_CACHE_SIZE   64
#define MAX_REDIRECTS     3

static int g_irx_loaded = 0;
static int g_net_state = NET_ART_UNINIT;
static char g_ip_str[32] = "";

static char g_miss_cache[MISS_CACHE_SIZE][128];
static int g_miss_head = 0;

static void set_status(char *buf, size_t sz, const char *msg)
{
    if (!buf || sz == 0)
        return;
    strncpy(buf, msg, sz - 1);
    buf[sz - 1] = '\0';
}

static void miss_cache_add(const char *stem)
{
    if (!stem || !stem[0])
        return;
    strncpy(g_miss_cache[g_miss_head], stem, sizeof(g_miss_cache[0]) - 1);
    g_miss_cache[g_miss_head][sizeof(g_miss_cache[0]) - 1] = '\0';
    g_miss_head = (g_miss_head + 1) % MISS_CACHE_SIZE;
}

static int miss_cache_has(const char *stem)
{
    int i;
    if (!stem || !stem[0])
        return 0;
    for (i = 0; i < MISS_CACHE_SIZE; i++) {
        if (g_miss_cache[i][0] && strcmp(g_miss_cache[i], stem) == 0)
            return 1;
    }
    return 0;
}

void PS2NetArt_ClearMissCache(void)
{
    memset(g_miss_cache, 0, sizeof(g_miss_cache));
    g_miss_head = 0;
}

static void net_sleep_cb(s32 alarm_id, u16 time, void *common)
{
    (void)alarm_id;
    (void)time;
    iWakeupThread(*(int *)common);
}

static void net_sleep_ms(int ms)
{
    int tid = GetThreadId();
    int ticks_per_ms = (Settings.display == 2) ? 31 : 16;
    if (ms <= 0)
        return;
    SetAlarm((u16)(ms * ticks_per_ms), &net_sleep_cb, &tid);
    SleepThread();
}

static int wait_link_up(int max_ms)
{
    int elapsed = 0;
    while (elapsed < max_ms) {
        if (NetManIoctl(NETMAN_NETIF_IOCTL_GET_LINK_STATUS, NULL, 0, NULL, 0)
            == NETMAN_NETIF_ETH_LINK_STATE_UP) {
            return 1;
        }
        net_sleep_ms(250);
        elapsed += 250;
    }
    return 0;
}

static int wait_dhcp_bound(int max_ms)
{
    int elapsed = 0;
    t_ip_info ip_info;

    while (elapsed < max_ms) {
        if (ps2ip_getconfig("sm0", &ip_info) >= 0) {
            if (ip_info.dhcp_enabled && ip_info.dhcp_status == DHCP_STATE_BOUND) {
                sprintf(g_ip_str, "%d.%d.%d.%d",
                        ip4_addr1((struct ip4_addr *)&ip_info.ipaddr),
                        ip4_addr2((struct ip4_addr *)&ip_info.ipaddr),
                        ip4_addr3((struct ip4_addr *)&ip_info.ipaddr),
                        ip4_addr4((struct ip4_addr *)&ip_info.ipaddr));
                return 1;
            }
        }
        net_sleep_ms(250);
        elapsed += 250;
    }
    return 0;
}

int PS2NetArt_IsReady(void)
{
    return (g_net_state == NET_ART_READY);
}

int PS2NetArt_Init(int force_retry, char *status, size_t status_sz)
{
    struct ip4_addr ip, nm, gw;
    t_ip_info ip_info;
    int ret;

    if (g_net_state == NET_ART_READY) {
        if (NetManIoctl(NETMAN_NETIF_IOCTL_GET_LINK_STATUS, NULL, 0, NULL, 0)
            == NETMAN_NETIF_ETH_LINK_STATE_UP) {
            set_status(status, status_sz, g_ip_str[0] ? g_ip_str : "Online");
            return 1;
        }
        g_net_state = NET_ART_OFFLINE;
    }

    if (g_net_state == NET_ART_OFFLINE && !force_retry) {
        set_status(status, status_sz, "Offline");
        return 0;
    }

    /* ps2dev9_irx is already loaded by InitPS2() */
    if (!g_irx_loaded) {
        int r1, r2;
        set_status(status, status_sz, "Loading Net...");
        r1 = SifExecModuleBuffer(netman_irx, size_netman_irx, 0, NULL, NULL);
        r2 = SifExecModuleBuffer(smap_irx, size_smap_irx, 0, NULL, NULL);
        if (r1 < 0 || r2 < 0) {
            g_net_state = NET_ART_OFFLINE;
            set_status(status, status_sz, "Net IRX Fail");
            return 0;
        }

        if (NetManInit() != 0) {
            g_net_state = NET_ART_OFFLINE;
            set_status(status, status_sz, "NetMan Fail");
            return 0;
        }

        NetManSetLinkMode(NETMAN_NETIF_ETH_LINK_MODE_AUTO);

        ip4_addr_set_zero(&ip);
        ip4_addr_set_zero(&nm);
        ip4_addr_set_zero(&gw);
        ps2ipSetHsyncTicksPerMSec((Settings.display == 2) ? 31 : 16);
        ps2ipInit(&ip, &nm, &gw);

        if (ps2ip_getconfig("sm0", &ip_info) >= 0) {
            ip_info.dhcp_enabled = 1;
            ps2ip_setconfig(&ip_info);
        }

        g_irx_loaded = 1;
    }

    set_status(status, status_sz, "Check Link...");
    ret = wait_link_up(3000);
    if (!ret) {
        g_net_state = NET_ART_OFFLINE;
        set_status(status, status_sz, "No Ethernet");
        return 0;
    }

    /* Ensure DHCP is bound */
    if (ps2ip_getconfig("sm0", &ip_info) >= 0 && ip_info.dhcp_status == DHCP_STATE_BOUND) {
        sprintf(g_ip_str, "%d.%d.%d.%d",
                ip4_addr1((struct ip4_addr *)&ip_info.ipaddr),
                ip4_addr2((struct ip4_addr *)&ip_info.ipaddr),
                ip4_addr3((struct ip4_addr *)&ip_info.ipaddr),
                ip4_addr4((struct ip4_addr *)&ip_info.ipaddr));
        g_net_state = NET_ART_READY;
        set_status(status, status_sz, g_ip_str);
        return 1;
    }

    set_status(status, status_sz, "DHCP Wait...");
    if (!wait_dhcp_bound(4500)) {
        g_net_state = NET_ART_OFFLINE;
        set_status(status, status_sz, "DHCP Timeout");
        return 0;
    }

    g_net_state = NET_ART_READY;
    set_status(status, status_sz, g_ip_str);
    return 1;
}

void PS2NetArt_Shutdown(void)
{
    if (g_irx_loaded) {
        ps2ipDeinit();
        NetManDeinit();
        g_irx_loaded = 0;
    }
    g_net_state = NET_ART_UNINIT;
    g_ip_str[0] = '\0';
}

/* Case-insensitive substring helper (GCC 3.2.3 / newlib safe) */
static const char *str_istr(const char *hay, const char *needle)
{
    size_t nlen;
    const char *p;

    if (!hay || !needle || !needle[0])
        return hay;
    nlen = strlen(needle);
    for (p = hay; *p; p++) {
        size_t i;
        for (i = 0; i < nlen; i++) {
            if (!p[i])
                return NULL;
            if (tolower((unsigned char)p[i]) != tolower((unsigned char)needle[i]))
                break;
        }
        if (i == nlen)
            return p;
    }
    return NULL;
}

static void url_encode(const char *src, char *dst, size_t dst_sz)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t j = 0;
    const unsigned char *p = (const unsigned char *)src;

    if (!dst || dst_sz == 0)
        return;

    while (*p && j + 1 < dst_sz) {
        unsigned char c = *p++;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            dst[j++] = (char)c;
        }
        else {
            if (j + 3 >= dst_sz)
                break;
            dst[j++] = '%';
            dst[j++] = hex[(c >> 4) & 0x0F];
            dst[j++] = hex[c & 0x0F];
        }
    }
    dst[j] = '\0';
}

/* Returns 1 if valid http:// URL, -1 if https://, 0 if invalid */
static int parse_http_url(const char *url,
                          char *host, size_t host_sz,
                          int *port,
                          char *path, size_t path_sz)
{
    const char *p;
    const char *slash;
    const char *colon;
    size_t host_len;

    if (!url || !url[0])
        return 0;

    if (strncmp(url, "https://", 8) == 0)
        return -1;
    if (strncmp(url, "http://", 7) != 0)
        return 0;

    p = url + 7;
    slash = strchr(p, '/');
    if (slash) {
        host_len = (size_t)(slash - p);
        strncpy(path, slash, path_sz - 1);
        path[path_sz - 1] = '\0';
    }
    else {
        host_len = strlen(p);
        strncpy(path, "/", path_sz - 1);
        path[path_sz - 1] = '\0';
    }

    if (host_len == 0 || host_len >= host_sz)
        return 0;

    strncpy(host, p, host_len);
    host[host_len] = '\0';

    *port = 80;
    colon = strrchr(host, ':');
    if (colon) {
        int parsed = atoi(colon + 1);
        if (parsed > 0 && parsed <= 65535)
            *port = parsed;
        host[colon - host] = '\0';
    }

    return (host[0] != '\0') ? 1 : 0;
}

static int resolve_host(const char *host, struct ip4_addr *out_ip)
{
    struct hostent *he;
    if (!host || !host[0])
        return 0;

    if (ip4addr_aton(host, out_ip))
        return 1;

    he = lwip_gethostbyname(host);
    if (!he || !he->h_addr_list || !he->h_addr_list[0])
        return 0;

    memcpy(&out_ip->addr, he->h_addr_list[0], 4);
    return 1;
}

static int connect_with_timeout(const struct ip4_addr *ip, int port, int timeout_ms)
{
    struct sockaddr_in sin;
    fd_set wfds;
    struct timeval tv;
    int sock;
    unsigned long nonblock = 1;
    int ret;
    int so_err = 0;
    socklen_t err_len = sizeof(so_err);

    sock = lwip_socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0)
        return -1;

    memset(&sin, 0, sizeof(sin));
    sin.sin_len = sizeof(sin);
    sin.sin_family = AF_INET;
    sin.sin_port = htons((u16)port);
    sin.sin_addr.s_addr = ip->addr;

    lwip_ioctl(sock, FIONBIO, &nonblock);
    ret = lwip_connect(sock, (struct sockaddr *)&sin, sizeof(sin));
    if (ret == 0)
        return sock;

    FD_ZERO(&wfds);
    FD_SET(sock, &wfds);
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;

    ret = lwip_select(sock + 1, NULL, &wfds, NULL, &tv);
    if (ret <= 0) {
        lwip_close(sock);
        return -1;
    }

    if (lwip_getsockopt(sock, SOL_SOCKET, SO_ERROR, &so_err, &err_len) < 0 || so_err != 0) {
        lwip_close(sock);
        return -1;
    }

    return sock;
}

static int recv_with_timeout(int sock, unsigned char *buf, size_t len, int timeout_ms)
{
    fd_set rfds;
    struct timeval tv;
    int ret;

    FD_ZERO(&rfds);
    FD_SET(sock, &rfds);
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;

    ret = lwip_select(sock + 1, &rfds, NULL, NULL, &tv);
    if (ret <= 0)
        return (ret == 0) ? -2 : -1;

    return lwip_recv(sock, buf, len, 0);
}

static int send_all(int sock, const char *data, size_t len, int timeout_ms)
{
    size_t sent = 0;
    while (sent < len) {
        fd_set wfds;
        struct timeval tv;
        int ret;

        FD_ZERO(&wfds);
        FD_SET(sock, &wfds);
        tv.tv_sec = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;

        ret = lwip_select(sock + 1, NULL, &wfds, NULL, &tv);
        if (ret <= 0)
            return 0;

        ret = lwip_send(sock, data + sent, len - sent, 0);
        if (ret <= 0)
            return 0;
        sent += (size_t)ret;
    }
    return 1;
}

/* Decodes HTTP/1.1 Transfer-Encoding: chunked in-place. Returns decoded size. */
static size_t decode_chunked(unsigned char *data, size_t len)
{
    size_t r = 0, w = 0;
    while (r < len) {
        size_t chunk_sz = 0;
        int got_hex = 0;

        while (r < len && (data[r] == '\r' || data[r] == '\n' || data[r] == ' ' || data[r] == '\t'))
            r++;
        while (r < len) {
            unsigned char c = data[r];
            if (c >= '0' && c <= '9') {
                chunk_sz = (chunk_sz << 4) | (size_t)(c - '0');
                got_hex = 1;
                r++;
            }
            else if (c >= 'a' && c <= 'f') {
                chunk_sz = (chunk_sz << 4) | (size_t)(c - 'a' + 10);
                got_hex = 1;
                r++;
            }
            else if (c >= 'A' && c <= 'F') {
                chunk_sz = (chunk_sz << 4) | (size_t)(c - 'A' + 10);
                got_hex = 1;
                r++;
            }
            else {
                break;
            }
        }
        if (!got_hex)
            break;

        while (r < len && data[r] != '\n')
            r++;
        if (r < len)
            r++; /* skip '\n' */

        if (chunk_sz == 0)
            break;
        if (r + chunk_sz > len)
            chunk_sz = len - r;

        memmove(data + w, data + r, chunk_sz);
        w += chunk_sz;
        r += chunk_sz;
    }
    return w;
}

/* Detects image format by magic bytes: returns "jpg", "png", or NULL */
static const char *detect_image_ext(const unsigned char *data, size_t len)
{
    if (len >= 3 && data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF)
        return "jpg";
    if (len >= 8 &&
        data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G' &&
        data[4] == 0x0D && data[5] == 0x0A && data[6] == 0x1A && data[7] == 0x0A)
        return "png";
    return NULL;
}

static int http_get_image(const char *start_url,
                          unsigned char **out_buf,
                          size_t *out_len,
                          const char **out_ext,
                          int *out_http_status,
                          char *status,
                          size_t status_sz)
{
    char cur_url[512];
    int hop;

    *out_buf = NULL;
    *out_len = 0;
    *out_ext = NULL;
    if (out_http_status)
        *out_http_status = 0;

    strncpy(cur_url, start_url, sizeof(cur_url) - 1);
    cur_url[sizeof(cur_url) - 1] = '\0';

    for (hop = 0; hop <= MAX_REDIRECTS; hop++) {
        char host[128];
        char path[384];
        char req[640];
        char hdr[HDR_BUF_SIZE + 1];
        size_t hdr_len = 0;
        const char *hdr_end = NULL;
        struct ip4_addr ip;
        int port = 80;
        int sock;
        int parse_rc;
        int http_code = 0;
        int content_len = -1;
        int is_chunked = 0;
        unsigned char *body = NULL;
        size_t body_cap = 0;
        size_t body_len = 0;
        const char *ext;

        parse_rc = parse_http_url(cur_url, host, sizeof(host), &port, path, sizeof(path));
        if (parse_rc == -1) {
            set_status(status, status_sz, "Use HTTP Proxy");
            return 0;
        }
        if (parse_rc == 0) {
            set_status(status, status_sz, "Bad Art URL");
            return 0;
        }

        if (!resolve_host(host, &ip)) {
            set_status(status, status_sz, "DNS Failed");
            return 0;
        }

        sock = connect_with_timeout(&ip, port, 3000);
        if (sock < 0) {
            set_status(status, status_sz, "Conn Failed");
            return 0;
        }

        if (port == 80) {
            snprintf(req, sizeof(req),
                     "GET %s HTTP/1.1\r\n"
                     "Host: %s\r\n"
                     "User-Agent: FCEUmm-PS2/1.0\r\n"
                     "Connection: close\r\n\r\n",
                     path, host);
        }
        else {
            snprintf(req, sizeof(req),
                     "GET %s HTTP/1.1\r\n"
                     "Host: %s:%d\r\n"
                     "User-Agent: FCEUmm-PS2/1.0\r\n"
                     "Connection: close\r\n\r\n",
                     path, host, port);
        }

        if (!send_all(sock, req, strlen(req), 3000)) {
            lwip_close(sock);
            set_status(status, status_sz, "Send Failed");
            return 0;
        }

        /* Read headers */
        while (hdr_len < HDR_BUF_SIZE) {
            int n = recv_with_timeout(sock, (unsigned char *)hdr + hdr_len,
                                      HDR_BUF_SIZE - hdr_len, 4000);
            if (n <= 0)
                break;
            hdr_len += (size_t)n;
            hdr[hdr_len] = '\0';
            hdr_end = strstr(hdr, "\r\n\r\n");
            if (hdr_end)
                break;
        }

        if (!hdr_end) {
            lwip_close(sock);
            set_status(status, status_sz, "Bad Response");
            return 0;
        }

        /* Parse status code */
        {
            const char *sp = strchr(hdr, ' ');
            if (sp)
                http_code = atoi(sp + 1);
        }
        if (out_http_status)
            *out_http_status = http_code;

        /* Handle redirects */
        if (http_code == 301 || http_code == 302 || http_code == 303 ||
            http_code == 307 || http_code == 308) {
            const char *loc = str_istr(hdr, "\r\nLocation:");
            lwip_close(sock);
            if (!loc || loc > hdr_end) {
                set_status(status, status_sz, "Bad Redirect");
                return 0;
            }
            loc += 11;
            while (*loc == ' ' || *loc == '\t')
                loc++;
            {
                const char *eol = strstr(loc, "\r\n");
                size_t l = eol ? (size_t)(eol - loc) : strlen(loc);
                if (l == 0 || l >= sizeof(cur_url)) {
                    set_status(status, status_sz, "Bad Redirect");
                    return 0;
                }
                strncpy(cur_url, loc, l);
                cur_url[l] = '\0';
            }
            continue;
        }

        if (http_code != 200) {
            lwip_close(sock);
            if (http_code == 404)
                set_status(status, status_sz, "Not Found");
            else
                snprintf(status, status_sz, "HTTP %d", http_code);
            return 0;
        }

        /* Inspect headers */
        {
            const char *cl = str_istr(hdr, "\r\nContent-Length:");
            if (cl && cl < hdr_end) {
                content_len = atoi(cl + 17);
                if (content_len > MAX_ART_BYTES) {
                    lwip_close(sock);
                    set_status(status, status_sz, "Art Too Big");
                    return 0;
                }
            }
            if (str_istr(hdr, "Transfer-Encoding: chunked") &&
                str_istr(hdr, "Transfer-Encoding: chunked") < hdr_end) {
                is_chunked = 1;
            }
        }

        /* Allocate body buffer */
        body_cap = (content_len > 0) ? (size_t)content_len : (128 * 1024);
        body = (unsigned char *)malloc(body_cap);
        if (!body) {
            lwip_close(sock);
            set_status(status, status_sz, "Low Memory");
            return 0;
        }

        /* Copy any body bytes already read with headers */
        {
            const char *bstart = hdr_end + 4;
            size_t already = hdr_len - (size_t)(bstart - hdr);
            if (already > 0) {
                if (already > MAX_ART_BYTES) {
                    free(body);
                    lwip_close(sock);
                    set_status(status, status_sz, "Art Too Big");
                    return 0;
                }
                if (already > body_cap) {
                    unsigned char *nb = (unsigned char *)realloc(body, already);
                    if (!nb) {
                        free(body);
                        lwip_close(sock);
                        set_status(status, status_sz, "Low Memory");
                        return 0;
                    }
                    body = nb;
                    body_cap = already;
                }
                memcpy(body, bstart, already);
                body_len = already;
            }
        }

        /* Read remaining body */
        while (content_len < 0 || body_len < (size_t)content_len) {
            size_t want;
            int n;
            if (body_len >= body_cap) {
                size_t new_cap;
                unsigned char *nb;
                if (body_cap >= MAX_ART_BYTES) {
                    free(body);
                    lwip_close(sock);
                    set_status(status, status_sz, "Art Too Big");
                    return 0;
                }
                new_cap = body_cap * 2;
                if (new_cap > MAX_ART_BYTES)
                    new_cap = MAX_ART_BYTES;
                nb = (unsigned char *)realloc(body, new_cap);
                if (!nb) {
                    free(body);
                    lwip_close(sock);
                    set_status(status, status_sz, "Low Memory");
                    return 0;
                }
                body = nb;
                body_cap = new_cap;
            }
            want = body_cap - body_len;
            if (want > 4096)
                want = 4096;
            n = recv_with_timeout(sock, body + body_len, want, 4000);
            if (n <= 0)
                break;
            body_len += (size_t)n;
        }
        lwip_close(sock);

        if (is_chunked && body_len > 0)
            body_len = decode_chunked(body, body_len);

        if (content_len > 0 && body_len < (size_t)content_len) {
            free(body);
            set_status(status, status_sz, "Incomplete");
            return 0;
        }

        ext = detect_image_ext(body, body_len);
        if (!ext) {
            free(body);
            set_status(status, status_sz, "Invalid Img");
            return 0;
        }

        *out_buf = body;
        *out_len = body_len;
        *out_ext = ext;
        return 1;
    }

    set_status(status, status_sz, "TooManyRedir");
    return 0;
}

static void build_art_dir(const char *save_dir, char *art_dir, size_t art_dir_sz)
{
    size_t len;
    if (!save_dir || !save_dir[0]) {
        strncpy(art_dir, "mc0:/FCEUMM/art", art_dir_sz - 1);
        art_dir[art_dir_sz - 1] = '\0';
        return;
    }
    strncpy(art_dir, save_dir, art_dir_sz - 1);
    art_dir[art_dir_sz - 1] = '\0';
    len = strlen(art_dir);
    while (len > 0 && (art_dir[len - 1] == '/' || art_dir[len - 1] == '\\')) {
        art_dir[--len] = '\0';
    }
    if (len + 4 < art_dir_sz) {
        strcat(art_dir, "/art");
    }
}

int PS2NetArt_FetchArt(const char *rom_stem,
                       const char *save_dir,
                       char *out_path,
                       size_t out_sz,
                       char *status,
                       size_t status_sz,
                       int force_retry)
{
    static const char *exts[2] = { "jpg", "png" };
    char encoded[256];
    char base[256];
    char url[560];
    char art_dir[1024];
    char save_file[1280];
    size_t blen;
    int i;
    int got_http_code = 0;

    if (!rom_stem || !rom_stem[0])
        return 0;

    if (!Settings.art_server_url[0]) {
        set_status(status, status_sz, "No ServerURL");
        return 0;
    }

    if (strncmp(Settings.art_server_url, "https://", 8) == 0) {
        set_status(status, status_sz, "Use HTTP Proxy");
        return 0;
    }

    if (!force_retry && miss_cache_has(rom_stem)) {
        set_status(status, status_sz, "Not Found");
        return 0;
    }

    if (!PS2NetArt_Init(force_retry, status, status_sz))
        return 0;

    strncpy(base, Settings.art_server_url, sizeof(base) - 1);
    base[sizeof(base) - 1] = '\0';
    blen = strlen(base);
    while (blen > 0 && base[blen - 1] == '/') {
        base[--blen] = '\0';
    }

    url_encode(rom_stem, encoded, sizeof(encoded));

    for (i = 0; i < 2; i++) {
        unsigned char *img_buf = NULL;
        size_t img_len = 0;
        const char *img_ext = NULL;
        int http_code = 0;
        FILE *fp;

        set_status(status, status_sz, (i == 0) ? "Fetch JPG..." : "Fetch PNG...");
        snprintf(url, sizeof(url), "%s/%s.%s", base, encoded, exts[i]);

        if (http_get_image(url, &img_buf, &img_len, &img_ext, &http_code, status, status_sz)) {
            build_art_dir(save_dir, art_dir, sizeof(art_dir));
            mkdir(art_dir); /* PS2SDK mkdir takes 1 argument */

            snprintf(save_file, sizeof(save_file), "%s/%s.%s", art_dir, rom_stem, img_ext);
            fp = fopen(save_file, "wb");
            if (!fp) {
                /* Try creating parent save_dir then art_dir once */
                if (save_dir && save_dir[0]) {
                    char pdir[1024];
                    size_t plen;
                    strncpy(pdir, save_dir, sizeof(pdir) - 1);
                    pdir[sizeof(pdir) - 1] = '\0';
                    plen = strlen(pdir);
                    while (plen > 0 && (pdir[plen - 1] == '/' || pdir[plen - 1] == '\\'))
                        pdir[--plen] = '\0';
                    mkdir(pdir);
                }
                mkdir(art_dir);
                fp = fopen(save_file, "wb");
            }
            if (!fp) {
                free(img_buf);
                set_status(status, status_sz, "Save Error");
                return 0;
            }
            if (fwrite(img_buf, 1, img_len, fp) != img_len) {
                fclose(fp);
                free(img_buf);
                set_status(status, status_sz, "Write Error");
                return 0;
            }
            fclose(fp);
            free(img_buf);

            if (out_path && out_sz > 0) {
                strncpy(out_path, save_file, out_sz - 1);
                out_path[out_sz - 1] = '\0';
            }
            set_status(status, status_sz, "Saved");
            return 1;
        }

        got_http_code = http_code;
        /* Only fall back from .jpg to .png on 404 or invalid image; stop on network errors */
        if (http_code != 404 && http_code != 415 && http_code != 0)
            break;
        if (http_code == 0)
            break;
    }

    if (got_http_code == 404) {
        miss_cache_add(rom_stem);
        set_status(status, status_sz, "Not Found");
    }
    return 0;
}
