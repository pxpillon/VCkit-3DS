// VCkit Link: lets the VCkit app on a phone/tablet see this 3DS over Wi-Fi.
//
// Discovery: the app sends "VCKIT?" by UDP broadcast to port 17501; we answer "VCKIT! <http port> <api>".
// Then plain HTTP on port 17500:
//   GET /info              {"app":"VCkit Link","api":1}
//   GET /titles            installed SD titles: id, version, product code, names (from their SMDH)
//   GET /smdh/<16-hex id>  raw SMDH (icon + names) of one installed title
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
#include <unistd.h>

#define HTTP_PORT 17500
#define DISCOVERY_PORT 17501
#define API_VERSION 1
#define SOC_BUFFER_SIZE 0x100000

static u32* socBuffer;
static int requests = 0;
// Shown on screen to help when something goes wrong.
static char lastPath[40] = "";
static size_t lastSent = 0, lastSize = 0;
static int lastError = 0;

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
                     code, code == 200 ? "OK" : "Not Found", type, (unsigned)len);
    lastSize = (size_t)n + len;
    lastSent = 0;
    lastError = 0;
    if (sendAll(fd, head, (size_t)n) && len) sendAll(fd, body, len);
}

static void handleClient(int fd)
{
    // Requests are one short line; read until the end of the headers or 2 KB.
    char req[2048];
    size_t len = 0;
    u64 start = osGetTime();
    while (len < sizeof(req) - 1 && osGetTime() - start < 3000) {
        ssize_t r = recv(fd, req + len, sizeof(req) - 1 - len, 0);
        if (r > 0) {
            len += (size_t)r;
            req[len] = '\0';
            if (strstr(req, "\r\n\r\n") || strstr(req, "\n\n")) break;
        } else if (r == 0) break;
        else if (errno == EAGAIN || errno == EWOULDBLOCK) svcSleepThread(2000000);
        else break;
    }
    req[len] = '\0';

    char method[8] = "", path[128] = "";
    if (sscanf(req, "%7s %127s", method, path) != 2 || strcmp(method, "GET") != 0) {
        reply(fd, 404, "text/plain", "bad request", 11);
        return;
    }
    requests++;
    snprintf(lastPath, sizeof(lastPath), "%s", path);

    if (strcmp(path, "/info") == 0) {
        char body[96];
        int n = snprintf(body, sizeof(body), "{\"app\":\"VCkit Link\",\"api\":%d}", API_VERSION);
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
        struct in_addr a = {ip};
        printf(" Open VCkit on your tablet and\n tap \"Find my 3DS\".\n\n");
        printf(" This 3DS: \x1b[33m%s\x1b[0m\n", inet_ntoa(a));
        printf(" Requests answered: %d\n", requests);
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

    bool ok = false;
    int http = -1, udp = -1;
    socBuffer = memalign(0x1000, SOC_BUFFER_SIZE);
    if (socBuffer && R_SUCCEEDED(socInit(socBuffer, SOC_BUFFER_SIZE))) {
        http = openSocket(SOCK_STREAM, HTTP_PORT);
        udp = openSocket(SOCK_DGRAM, DISCOVERY_PORT);
        ok = http >= 0 && udp >= 0;
    }
    u32 ip = ok ? (u32)gethostid() : 0;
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
                    char ans[48];
                    int m = snprintf(ans, sizeof(ans), "VCKIT! %d %d", HTTP_PORT, API_VERSION);
                    sendto(udp, ans, (size_t)m, 0, (struct sockaddr*)&from, fromLen);
                }
            }

            // serve whatever is waiting (the tablet asks for icons in a row)
            for (int served = 0; served < 8; served++) {
            int client = accept(http, NULL, NULL);
            if (client < 0) break;
            {
                // never block the app on a slow or stuck tablet
                fcntl(client, F_SETFL, fcntl(client, F_GETFL, 0) | O_NONBLOCK);
                handleClient(client);
                closeGracefully(client);
                shown = -1; // redraw with the result
            }
            }
        }

        // Wi-Fi may connect after we start: keep asking for our address until we have one.
        static int frames = 0;
        if (ok && ip == 0 && ++frames % 60 == 0) {
            ip = (u32)gethostid();
            if (ip) shown = -1;
        }

        if (shown != requests) {
            drawStatus(ip, ok);
            shown = requests;
        }
        gspWaitForVBlank();
    }

    if (http >= 0) close(http);
    if (udp >= 0) close(udp);
    socExit();
    free(socBuffer);
    amExit();
    gfxExit();
    return 0;
}
