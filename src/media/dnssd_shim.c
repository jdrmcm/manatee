/* libdns_sd.so.1 for the headset bundle: the part of Apple's dns_sd API
 * that UxPlay uses (DNSServiceRegister, DNSServiceRefDeallocate and the
 * TXTRecord helpers), handing each service to the app instead of a
 * daemon. See dnssd_shim.h for why and for what goes over the socket.
 *
 * Only C and libc, so it loads in UxPlay without anything else. */
#include <errno.h>
#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "dnssd_shim.h"

#define API __attribute__((visibility("default")))

typedef uint32_t DNSServiceFlags;
typedef int32_t DNSServiceErrorType;

enum {
  kDNSServiceErr_NoError = 0,
  kDNSServiceErr_Unknown = -65537,
  kDNSServiceErr_NoMemory = -65539,
  kDNSServiceErr_BadParam = -65540,
  kDNSServiceErr_Invalid = -65549,
};

typedef struct _DNSServiceRef_t {
  int fd;
} * DNSServiceRef;

/* Apple's TXTRecordRef: 16 bytes the caller owns, ours to fill. */
typedef union _TXTRecordRef_t {
  char PrivateData[16];
  char* ForceNaturalAlignment;
} TXTRecordRef;

typedef struct {
  uint8_t* buf;
  uint16_t len, cap;
  uint8_t owned; /* buf came from malloc */
} Txt;

_Static_assert(sizeof(Txt) <= sizeof(TXTRecordRef), "Txt must fit in a TXTRecordRef");

typedef void (*DNSServiceRegisterReply)(DNSServiceRef, DNSServiceFlags, DNSServiceErrorType, const char*,
                                        const char*, const char*, void*);

static int put16(uint8_t* p, size_t at, size_t n) {
  p[at] = (uint8_t)(n >> 8);
  p[at + 1] = (uint8_t)n;
  return 2;
}

static int sendAll(int fd, const uint8_t* p, size_t n) {
  while (n > 0) {
    ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
    if (w < 0 && errno == EINTR) continue;
    if (w <= 0) return -1;
    p += w;
    n -= (size_t)w;
  }
  return 0;
}

API DNSServiceErrorType DNSServiceRegister(DNSServiceRef* sdRef, DNSServiceFlags flags, uint32_t interfaceIndex,
                                           const char* name, const char* regtype, const char* domain,
                                           const char* host, uint16_t port, uint16_t txtLen, const void* txtRecord,
                                           DNSServiceRegisterReply callBack, void* context) {
  (void)flags, (void)interfaceIndex, (void)host, (void)callBack, (void)context;
  if (!sdRef || !regtype) return kDNSServiceErr_BadParam;
  *sdRef = NULL;
  if (domain && *domain && strcmp(domain, "local") != 0 && strcmp(domain, "local.") != 0)
    return kDNSServiceErr_BadParam;
  if (!name) name = "";
  /* A type may carry subtypes after a comma; they are not announced. */
  size_t nameLen = strlen(name), typeLen = strcspn(regtype, ",");
  size_t body = 2 + nameLen + 2 + typeLen + 2 + 2 + txtLen;
  if (body + 4 > MANATEE_DNSSD_MAX_MESSAGE) return kDNSServiceErr_BadParam;

  const char* path = getenv(MANATEE_DNSSD_ENV);
  if (!path || !*path || strlen(path) >= sizeof(((struct sockaddr_un*)0)->sun_path)) return kDNSServiceErr_Unknown;
  int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) return kDNSServiceErr_Unknown;
  /* An abstract name: a zero byte, then the name, no file. */
  struct sockaddr_un a;
  memset(&a, 0, sizeof a);
  a.sun_family = AF_UNIX;
  memcpy(a.sun_path + 1, path, strlen(path));
  socklen_t alen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + strlen(path));
  if (connect(fd, (struct sockaddr*)&a, alen) != 0) {
    close(fd);
    return kDNSServiceErr_Unknown;
  }

  uint8_t msg[MANATEE_DNSSD_MAX_MESSAGE];
  size_t at = 0;
  msg[at++] = (uint8_t)(body >> 24);
  msg[at++] = (uint8_t)(body >> 16);
  msg[at++] = (uint8_t)(body >> 8);
  msg[at++] = (uint8_t)body;
  at += put16(msg, at, nameLen);
  memcpy(msg + at, name, nameLen);
  at += nameLen;
  at += put16(msg, at, typeLen);
  memcpy(msg + at, regtype, typeLen);
  at += typeLen;
  /* port is already in network order. */
  memcpy(msg + at, &port, 2);
  at += 2;
  at += put16(msg, at, txtLen);
  if (txtLen) memcpy(msg + at, txtRecord, txtLen);
  at += txtLen;

  uint8_t answer = 1;
  struct pollfd pf = {fd, POLLIN, 0};
  if (sendAll(fd, msg, at) != 0 || poll(&pf, 1, 3000) != 1 || recv(fd, &answer, 1, 0) != 1 || answer != 0) {
    close(fd);
    return kDNSServiceErr_Unknown;
  }
  DNSServiceRef ref = (DNSServiceRef)malloc(sizeof *ref);
  if (!ref) {
    close(fd);
    return kDNSServiceErr_NoMemory;
  }
  ref->fd = fd;
  *sdRef = ref;
  return kDNSServiceErr_NoError;
}

API void DNSServiceRefDeallocate(DNSServiceRef sdRef) {
  if (!sdRef) return;
  close(sdRef->fd);
  free(sdRef);
}

API void TXTRecordCreate(TXTRecordRef* txtRecord, uint16_t bufferLen, void* buffer) {
  Txt* t = (Txt*)txtRecord;
  memset(txtRecord, 0, sizeof *txtRecord);
  t->buf = (uint8_t*)buffer;
  t->cap = buffer ? bufferLen : 0;
}

API void TXTRecordDeallocate(TXTRecordRef* txtRecord) {
  Txt* t = (Txt*)txtRecord;
  if (t->owned) free(t->buf);
  memset(txtRecord, 0, sizeof *txtRecord);
}

/* Where the item for `key` starts, or -1. */
static int findKey(const Txt* t, const char* key, size_t keyLen) {
  for (size_t at = 0; at < t->len; at += 1 + (size_t)t->buf[at]) {
    size_t n = t->buf[at];
    const uint8_t* item = t->buf + at + 1;
    if (n >= keyLen && (n == keyLen || item[keyLen] == '=') && strncasecmp((const char*)item, key, keyLen) == 0)
      return (int)at;
  }
  return -1;
}

API DNSServiceErrorType TXTRecordSetValue(TXTRecordRef* txtRecord, const char* key, uint8_t valueSize,
                                          const void* value) {
  Txt* t = (Txt*)txtRecord;
  if (!key) return kDNSServiceErr_Invalid;
  size_t keyLen = 0;
  for (const char* k = key; *k; ++k, ++keyLen)
    if (*k < 0x20 || *k > 0x7e || *k == '=') return kDNSServiceErr_Invalid;
  size_t item = keyLen + (value ? 1u + valueSize : 0u);
  if (keyLen == 0 || item > 255) return kDNSServiceErr_Invalid;
  int old = findKey(t, key, keyLen);
  size_t oldLen = old >= 0 ? 1 + (size_t)t->buf[old] : 0;
  /* Check the new item fits before the old one goes, so a failure keeps it. */
  size_t need = (size_t)t->len - oldLen + 1 + item;
  if (need > 0xffff) return kDNSServiceErr_NoMemory;
  if (need > t->cap) {
    if (t->buf && !t->owned) return kDNSServiceErr_NoMemory;  /* the caller's buffer is full */
    size_t cap = need < 256 ? 256 : need * 2 > 0xffff ? 0xffff : need * 2;
    uint8_t* grown = (uint8_t*)realloc(t->owned ? t->buf : NULL, cap);
    if (!grown) return kDNSServiceErr_NoMemory;
    t->buf = grown;
    t->cap = (uint16_t)cap;
    t->owned = 1;
  }
  if (old >= 0) {
    memmove(t->buf + old, t->buf + old + oldLen, t->len - old - oldLen);
    t->len = (uint16_t)(t->len - oldLen);
  }
  uint8_t* p = t->buf + t->len;
  *p++ = (uint8_t)item;
  memcpy(p, key, keyLen);
  p += keyLen;
  if (value) {
    *p++ = '=';
    if (valueSize) memcpy(p, value, valueSize);
  }
  t->len = (uint16_t)need;
  return kDNSServiceErr_NoError;
}

API uint16_t TXTRecordGetLength(const TXTRecordRef* txtRecord) { return ((const Txt*)txtRecord)->len; }

API const void* TXTRecordGetBytesPtr(const TXTRecordRef* txtRecord) { return ((const Txt*)txtRecord)->buf; }
