// VCkit Link: lets the VCkit app on a phone/tablet see this 3DS over Wi-Fi.
//
// Discovery: the app sends "VCKIT?" by UDP broadcast to port 17501; we answer "VCKIT! <http port> <api>".
// Then plain HTTP on port 17500:
//   GET /info              {"app":"VCkit Link","api":1}
//   GET /titles            installed SD titles: id, version, product code, names (from their SMDH)
//   GET /smdh/<16-hex id>  raw SMDH (icon + names) of one installed title
//   GET /save/stat?name=N  {"exists","size","mtime","crc"} of snes9x_3ds/saves/N.srm
//   GET /save?name=N       that save's bytes
//   PUT /save?name=N       replace it (old one kept as .bak, auto-resume state set aside)
#define _GNU_SOURCE // strcasestr
#include <3ds.h>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <netinet/in.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define HTTP_PORT 17500
#define DISCOVERY_PORT 17501
#define API_VERSION 2
#define SAVES_DIR "sdmc:/3ds/snes9x_3ds/saves"
#define STATES_DIR "sdmc:/3ds/snes9x_3ds/savestates"
#define MAX_SAVE (0x20000 + 1024)
#define SOC_BUFFER_SIZE 0x100000

static u32* socBuffer;
static int requests = 0;
// Shown on screen to help when something goes wrong.
static char lastPath[40] = "";
static size_t lastSent = 0, lastSize = 0;
static int lastError = 0;

// What the screen shows to help when the tablet can't connect.
static char ssid[33] = "";
static u32 netmask = 0;
static int searchesHeard = 0;          // "Find my 3DS" packets that reached us
static u32 lastSearchFrom = 0, lastRequestFrom = 0;
static int dirty = 0;                  // bump to redraw

// The 3DS's current address and network. gethostid() can keep showing the address of an
// old network, so ask the network service directly.
static u32 currentIp(void)
{
    SOCU_IPInfo info;
    socklen_t len = sizeof(info);
    if (SOCU_GetNetworkOpt(SOL_CONFIG, NETOPT_IP_INFO, &info, &len) == 0 && info.ip.s_addr) {
        netmask = info.netmask.s_addr;
        return info.ip.s_addr;
    }
    netmask = 0;
    return (u32)gethostid();
}

static void readSsid(void)
{
    char buf[33] = {0};
    u32 status = 0;
    ssid[0] = '\0';
    if (R_SUCCEEDED(ACU_GetWifiStatus(&status)) && status != 0 && R_SUCCEEDED(ACU_GetSSID(buf))) {
        buf[32] = '\0';
        snprintf(ssid, sizeof(ssid), "%s", buf);
    }
}

static const char* ipText(u32 ip)
{
    struct in_addr a = {ip};
    return inet_ntoa(a);
}

// ---- growing text buffer ----
typedef struct { char* data; size_t len, cap; } Buf;

static void bufAdd(Buf* b, const void* p, size_t n)
{
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 4096;
        while (b->len + n + 1 > cap) cap *= 2;
        char* d = realloc(b->data, cap);
        if (!d) return;
        b->data = d;
        b->cap = cap;
    }
    memcpy(b->data + b->len, p, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void bufPrintf(Buf* b, const char* fmt, ...)
{
    char tmp[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n > 0) bufAdd(b, tmp, (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1);
}

static void bufJsonString(Buf* b, const char* s)
{
    bufAdd(b, "\"", 1);
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { bufAdd(b, "\\", 1); bufAdd(b, s, 1); }
        else if (c < 0x20) bufPrintf(b, "\\u%04x", c);
        else bufAdd(b, s, 1);
    }
    bufAdd(b, "\"", 1);
}

// ---- titles ----
// SMDH: a title's names and icons (3dbrew "SMDH"); 0x36C0 bytes.
typedef struct {
    u16 shortDescription[0x40];
    u16 longDescription[0x80];
    u16 publisher[0x40];
} SmdhTitle;

typedef struct {
    char magic[4];
    u16 version;
    u16 reserved;
    SmdhTitle applicationTitles[16];
    u8 settings[0x30];
    u8 reserved2[8];
    u8 smallIcon[0x480];
    u8 largeIcon[0x1200];
} Smdh;
_Static_assert(sizeof(Smdh) == 0x36C0, "SMDH size");

static bool readSmdh(u64 titleId, Smdh* out)
{
    static const u32 filePath[5] = {0, 0, 2, 0x6E6F6369 /* "icon" */, 0};
    u32 archivePath[4] = {(u32)titleId, (u32)(titleId >> 32), MEDIATYPE_SD, 0};
    FS_Path arch = {PATH_BINARY, sizeof(archivePath), archivePath};
    FS_Path file = {PATH_BINARY, sizeof(filePath), filePath};
    Handle h;
    if (R_FAILED(FSUSER_OpenFileDirectly(&h, ARCHIVE_SAVEDATA_AND_CONTENT, arch, file, FS_OPEN_READ, 0)))
        return false;
    u32 read = 0;
    Result r = FSFILE_Read(h, &read, 0, out, sizeof(Smdh));
    FSFILE_Close(h);
    return R_SUCCEEDED(r) && read == sizeof(Smdh) && memcmp(out->magic, "SMDH", 4) == 0;
}

// Copy a fixed-size UTF-16 field (may lack a terminator) into UTF-8.
static void utf16ToUtf8(char* out, size_t outSize, const u16* in, size_t inLen)
{
    u16 tmp[0x81];
    size_t n = inLen < 0x80 ? inLen : 0x80;
    memcpy(tmp, in, n * 2);
    tmp[n] = 0;
    ssize_t w = utf16_to_utf8((u8*)out, tmp, outSize - 1);
    out[w < 0 ? 0 : (w >= (ssize_t)outSize ? (ssize_t)outSize - 1 : w)] = '\0';
}

static void titlesJson(Buf* b)
{
    u32 count = 0;
    bufAdd(b, "[", 1);
    if (R_FAILED(AM_GetTitleCount(MEDIATYPE_SD, &count)) || count == 0) { bufAdd(b, "]", 1); return; }
    u64* ids = calloc(count, sizeof(u64));
    Smdh* smdh = malloc(sizeof(Smdh));
    u32 got = 0;
    if (ids && smdh && R_SUCCEEDED(AM_GetTitleList(&got, MEDIATYPE_SD, count, ids))) {
        bool first = true;
        for (u32 i = 0; i < got; i++) {
            if ((ids[i] >> 32) != 0x00040000) continue; // apps only (no updates, DLC, system data)
            AM_TitleEntry entry;
            if (R_FAILED(AM_GetTitleInfo(MEDIATYPE_SD, 1, &ids[i], &entry))) continue;
            char product[16] = "";
            AM_GetTitleProductCode(MEDIATYPE_SD, ids[i], product);
            product[sizeof(product) - 1] = '\0';

            bufPrintf(b, "%s{\"id\":\"%016llX\",\"version\":%u,\"product\":", first ? "" : ",",
                      (unsigned long long)ids[i], entry.version);
            bufJsonString(b, product);
            if (readSmdh(ids[i], smdh)) {
                // English names (slot 1); fall back to Japanese (slot 0) when English is empty.
                SmdhTitle* t = smdh->applicationTitles[1].shortDescription[0] ? &smdh->applicationTitles[1]
                                                                                : &smdh->applicationTitles[0];
                char s[0x200];
                utf16ToUtf8(s, sizeof(s), t->shortDescription, 0x40);
                bufAdd(b, ",\"name\":", 8);
                bufJsonString(b, s);
                utf16ToUtf8(s, sizeof(s), t->longDescription, 0x80);
                bufAdd(b, ",\"long\":", 8);
                bufJsonString(b, s);
                utf16ToUtf8(s, sizeof(s), t->publisher, 0x40);
                bufAdd(b, ",\"publisher\":", 13);
                bufJsonString(b, s);
            }
            bufAdd(b, "}", 1);
            first = false;
        }
    }
    free(smdh);
    free(ids);
    bufAdd(b, "]", 1);
}

// ---- HTTP ----
static bool sendAll(int fd, const void* p, size_t n)
{
    const char* c = p;
    u64 start = osGetTime();
    while (n > 0) {
        // small chunks: the 3DS network buffer is small
        ssize_t w = send(fd, c, n < 0x2000 ? n : 0x2000, 0);
        if (w < 0) {
            if ((errno == EAGAIN || errno == EWOULDBLOCK) && osGetTime() - start < 20000) {
                svcSleepThread(2000000);
                continue;
            }
            lastError = errno;
            return false;
        }
        c += w;
        n -= (size_t)w;
        lastSent += (size_t)w;
    }
    return true;
}

// Close only after the other side has everything: closing straight away can drop
// data still waiting to go out.
static void closeGracefully(int fd)
{
    shutdown(fd, SHUT_WR);
    char junk[256];
    u64 start = osGetTime();
    while (osGetTime() - start < 2000) {
        ssize_t r = recv(fd, junk, sizeof(junk), 0);
        if (r == 0) break;
        if (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK) break;
        if (r < 0) svcSleepThread(5000000);
    }
    close(fd);
}

static void reply(int fd, int code, const char* type, const void* body, size_t len)
{
    char head[256];
    int n = snprintf(head, sizeof(head),
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %u\r\nConnection: close\r\n\r\n",
                     code, code == 200 ? "OK" : code == 400 ? "Bad Request" : code == 404 ? "Not Found" : "Server Error", type, (unsigned)len);
    lastSize = (size_t)n + len;
    lastSent = 0;
    lastError = 0;
    if (sendAll(fd, head, (size_t)n) && len) sendAll(fd, body, len);
}

// ---- saves ----
static u32 crc32Of(const u8* p, size_t n)
{
    static u32 table[256];
    if (!table[1])
        for (u32 i = 0; i < 256; i++) {
            u32 c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    u32 c = 0xFFFFFFFF;
    for (size_t i = 0; i < n; i++) c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFF;
}

static void urlDecode(char* s)
{
    char* o = s;
    for (; *s; s++) {
        if (*s == '%' && s[1] && s[2]) {
            char hex[3] = {s[1], s[2], 0};
            *o++ = (char)strtol(hex, NULL, 16);
            s += 2;
        } else *o++ = *s == '+' ? ' ' : *s;
    }
    *o = 0;
}

// The ?name= value, decoded. Only plain file names (a ROM name without extension).
static bool queryName(const char* path, char* out, size_t size)
{
    const char* q = strstr(path, "?name=");
    if (!q) return false;
    snprintf(out, size, "%s", q + 6);
    char* amp = strchr(out, '&');
    if (amp) *amp = 0;
    urlDecode(out);
    return out[0] && !strchr(out, '/') && !strchr(out, '\\') && !strstr(out, "..") && strlen(out) < 200;
}

static u8* readWhole(const char* path, size_t* len)
{
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    u8* data = malloc(MAX_SAVE);
    *len = data ? fread(data, 1, MAX_SAVE, f) : 0;
    fclose(f);
    return data;
}

static void saveStatJson(const char* name, char* out, size_t size)
{
    char path[320];
    snprintf(path, sizeof(path), "%s/%s.srm", SAVES_DIR, name);
    size_t len = 0;
    u8* data = readWhole(path, &len);
    if (!data) { snprintf(out, size, "{\"exists\":false}"); return; }
    u64 mtime = 0;
    if (R_FAILED(archive_getmtime(path, &mtime))) {
        struct stat st;
        if (stat(path, &st) == 0) mtime = (u64)st.st_mtime;
    }
    snprintf(out, size, "{\"exists\":true,\"size\":%u,\"mtime\":%llu,\"crc\":%lu}",
             (unsigned)len, (unsigned long long)mtime, (unsigned long)crc32Of(data, len));
    free(data);
}

static void setAside(const char* path)
{
    char bak[340];
    snprintf(bak, sizeof(bak), "%s.bak", path);
    struct stat st;
    if (stat(path, &st) != 0) return;
    remove(bak);
    rename(path, bak);
}

// Write a new save safely: temp file first, then swap it in.
static bool writeSave(const char* name, const u8* data, size_t len)
{
    char path[320], tmp[340], state[340];
    snprintf(path, sizeof(path), "%s/%s.srm", SAVES_DIR, name);
    snprintf(tmp, sizeof(tmp), "%s.vckit-new", path);
    snprintf(state, sizeof(state), "%s/%s.auto.frz", STATES_DIR, name);
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/snes9x_3ds", 0777);
    mkdir(SAVES_DIR, 0777);
    FILE* f = fopen(tmp, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, len, f) == len;
    if (fclose(f) != 0) ok = false;
    if (ok) {
        setAside(path);
        setAside(state); // an auto-resume state would bring the old save back
        ok = rename(tmp, path) == 0;
    }
    if (!ok) remove(tmp);
    return ok;
}

static void handleClient(int fd)
{
    // Read until the end of the headers (4 KB at most); a PUT body follows.
    char req[4096];
    size_t len = 0;
    u64 start = osGetTime();
    while (len < sizeof(req) - 1 && osGetTime() - start < 3000) {
        ssize_t r = recv(fd, req + len, sizeof(req) - 1 - len, 0);
        if (r > 0) {
            len += (size_t)r;
            req[len] = '\0';
            if (strstr(req, "\r\n\r\n")) break;
        } else if (r == 0) break;
        else if (errno == EAGAIN || errno == EWOULDBLOCK) svcSleepThread(2000000);
        else break;
    }
    req[len] = '\0';

    char method[8] = "", path[1024] = "";
    if (sscanf(req, "%7s %1023s", method, path) != 2 || (strcmp(method, "GET") != 0 && strcmp(method, "PUT") != 0)) {
        reply(fd, 400, "text/plain", "bad request", 11);
        return;
    }
    char* headEnd = strstr(req, "\r\n\r\n");
    size_t bodyStart = headEnd ? (size_t)(headEnd + 4 - req) : len;
    requests++;
    snprintf(lastPath, sizeof(lastPath), "%s", path);

    if (strcmp(path, "/info") == 0) {
        char body[96];
        int n = snprintf(body, sizeof(body), "{\"app\":\"VCkit Link\",\"api\":%d,\"time\":%lld}", API_VERSION,
                         (long long)time(NULL));
        reply(fd, 200, "application/json", body, (size_t)n);
    } else if (strcmp(path, "/titles") == 0) {
        Buf b = {0};
        titlesJson(&b);
        reply(fd, 200, "application/json", b.data ? b.data : "[]", b.data ? b.len : 2);
        free(b.data);
    } else if (strncmp(path, "/smdh/", 6) == 0) {
        u64 id = strtoull(path + 6, NULL, 16);
        Smdh* s = malloc(sizeof(Smdh));
        if (s && readSmdh(id, s)) reply(fd, 200, "application/octet-stream", s, sizeof(Smdh));
        else reply(fd, 404, "text/plain", "no such title", 13);
        free(s);
    } else if (strncmp(path, "/save/stat?", 11) == 0 || strncmp(path, "/save?", 6) == 0) {
        char name[256];
        if (!queryName(path, name, sizeof(name))) { reply(fd, 400, "text/plain", "bad name", 8); return; }
        bool isStat = strncmp(path, "/save/stat?", 11) == 0;
        if (isStat) {
            char body[160];
            saveStatJson(name, body, sizeof(body));
            reply(fd, 200, "application/json", body, strlen(body));
        } else if (strcmp(method, "GET") == 0) {
            char p[320];
            snprintf(p, sizeof(p), "%s/%s.srm", SAVES_DIR, name);
            size_t n = 0;
            u8* data = readWhole(p, &n);
            if (data) reply(fd, 200, "application/octet-stream", data, n);
            else reply(fd, 404, "text/plain", "no save", 7);
            free(data);
        } else {
            // PUT: read the body (Content-Length bytes), then swap it in
            const char* cl = strcasestr(req, "\r\nContent-Length:");
            long want = cl ? strtol(cl + 17, NULL, 10) : -1;
            if (want <= 0 || want > MAX_SAVE) { reply(fd, 400, "text/plain", "bad length", 10); return; }
            u8* data = malloc((size_t)want);
            if (!data) { reply(fd, 500, "text/plain", "no memory", 9); return; }
            size_t have = len - bodyStart < (size_t)want ? len - bodyStart : (size_t)want;
            memcpy(data, req + bodyStart, have);
            u64 t0 = osGetTime();
            while (have < (size_t)want && osGetTime() - t0 < 10000) {
                ssize_t r = recv(fd, data + have, (size_t)want - have, 0);
                if (r > 0) have += (size_t)r;
                else if (r == 0) break;
                else if (errno == EAGAIN || errno == EWOULDBLOCK) svcSleepThread(2000000);
                else break;
            }
            if (have != (size_t)want) reply(fd, 400, "text/plain", "short body", 10);
            else if (!writeSave(name, data, have)) reply(fd, 500, "text/plain", "write failed", 12);
            else {
                char body[160];
                saveStatJson(name, body, sizeof(body));
                reply(fd, 200, "application/json", body, strlen(body));
            }
            free(data);
        }
    } else {
        reply(fd, 404, "text/plain", "not found", 9);
    }
}

static int openSocket(int type, int port)
{
    int fd = socket(AF_INET, type, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)); // reopen right after a restart
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0 || (type == SOCK_STREAM && listen(fd, 16) < 0)) {
        close(fd);
        return -1;
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    return fd;
}

static void drawStatus(u32 ip, bool ok)
{
    printf("\x1b[1;1H\x1b[2J");
    printf("\x1b[36m VCkit Link\x1b[0m\n\n");
    if (!ok) {
        printf(" Couldn't start networking.\n Is Wi-Fi on?\n\n");
    } else {
        printf(" Open VCkit on your tablet and\n tap \"Find my 3DS\".\n\n");
        if (ip == 0) printf(" \x1b[33mWaiting for Wi-Fi...\x1b[0m\n Not connected to a network yet.\n");
        else {
            printf(" This 3DS: \x1b[33m%s\x1b[0m\n", ipText(ip));
            if (ssid[0]) printf(" Network:  %s\n", ssid);
            if (netmask) printf(" Mask:     %s\n", ipText(netmask));
        }
        printf("\n Searches heard: %d", searchesHeard);
        if (lastSearchFrom) printf(" (from %s)", ipText(lastSearchFrom));
        printf("\n Requests answered: %d", requests);
        if (lastRequestFrom) printf(" (from %s)", ipText(lastRequestFrom));
        printf("\n");
        if (ip && !searchesHeard && !requests)
            printf("\n If the tablet can't find this 3DS,\n send a photo of this screen.\n");
        if (requests)
            printf(" Last: %s\n  sent %u of %u bytes%s\n", lastPath, (unsigned)lastSent, (unsigned)lastSize,
                   lastError ? " (send error)" : "");
        if (lastError) printf("  error %d\n", lastError);
    }
    printf("\n\n Press START to exit.\n");
}

int main(void)
{
    gfxInitDefault();
    consoleInit(GFX_TOP, NULL);
    amInit();
    acInit();

    bool ok = false;
    int http = -1, udp = -1;
    socBuffer = memalign(0x1000, SOC_BUFFER_SIZE);
    if (socBuffer && R_SUCCEEDED(socInit(socBuffer, SOC_BUFFER_SIZE))) {
        http = openSocket(SOCK_STREAM, HTTP_PORT);
        udp = openSocket(SOCK_DGRAM, DISCOVERY_PORT);
        ok = true; // sockets that failed (no Wi-Fi yet) are retried in the loop
    }
    u32 ip = ok ? currentIp() : 0;
    readSsid();
    int shown = -1;

    while (aptMainLoop()) {
        hidScanInput();
        if (hidKeysDown() & KEY_START) break;

        if (ok) {
            char msg[32];
            struct sockaddr_in from;
            socklen_t fromLen = sizeof(from);
            ssize_t n = recvfrom(udp, msg, sizeof(msg) - 1, 0, (struct sockaddr*)&from, &fromLen);
            if (n > 0) {
                msg[n] = '\0';
                if (strncmp(msg, "VCKIT?", 6) == 0) {
                    searchesHeard++;
                    lastSearchFrom = from.sin_addr.s_addr;
                    dirty++;
                    char ans[48];
                    int m = snprintf(ans, sizeof(ans), "VCKIT! %d %d", HTTP_PORT, API_VERSION);
                    sendto(udp, ans, (size_t)m, 0, (struct sockaddr*)&from, fromLen);
                }
            }

            // serve whatever is waiting (the tablet asks for icons in a row)
            for (int served = 0; served < 8; served++) {
            struct sockaddr_in peer;
            socklen_t peerLen = sizeof(peer);
            int client = accept(http, (struct sockaddr*)&peer, &peerLen);
            if (client < 0) break;
            {
                // never block the app on a slow or stuck tablet
                fcntl(client, F_SETFL, fcntl(client, F_GETFL, 0) | O_NONBLOCK);
                lastRequestFrom = peer.sin_addr.s_addr;
                handleClient(client);
                closeGracefully(client);
                shown = -1; // redraw with the result
            }
            }
        }

        static int frames = 0;
        // Every 2 s: has the 3DS joined, left or changed Wi-Fi? Then reopen the sockets on the new
        // network, so nobody has to restart VCkit Link after switching networks.
        if (ok && ++frames % 120 == 0) {
            u32 now = currentIp();
            char oldSsid[33];
            snprintf(oldSsid, sizeof(oldSsid), "%s", ssid);
            readSsid();
            if (strcmp(oldSsid, ssid) != 0) dirty++;
            if (now != ip || http < 0 || udp < 0) {
                ip = now;
                if (http >= 0) close(http);
                if (udp >= 0) close(udp);
                http = openSocket(SOCK_STREAM, HTTP_PORT);
                udp = openSocket(SOCK_DGRAM, DISCOVERY_PORT);
                shown = -1;
            }
        }

        if (shown != requests + dirty * 100000) {
            drawStatus(ip, ok);
            shown = requests + dirty * 100000;
        }
        gspWaitForVBlank();
    }

    if (http >= 0) close(http);
    if (udp >= 0) close(udp);
    socExit();
    free(socBuffer);
    acExit();
    amExit();
    gfxExit();
    return 0;
}
