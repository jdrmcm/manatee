// Network stand-ins for offline tests, loaded with LD_PRELOAD. Changes
// nothing on the system.
//
//   NETLOG=FILE         log each internet socket, connect, sendto and name
//                       lookup to FILE
//   FAKE_HOST=NAME      look NAME up as FAKE_HOST_MODE says:
//     local             127.0.0.1 (the fake server)
//     blackhole         192.0.2.1, an address that never answers
//     fail              no such name
//     stall             hang for STALL_SECONDS (default 60), then fail
//
//   cc -shared -fPIC -O2 -o netshim.so tools/netshim.c -ldl
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <dlfcn.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
static void logline(const char* what, const char* detail) {
  const char* p = getenv("NETLOG");
  if (!p) return;
  FILE* f = fopen(p, "a");
  if (!f) return;
  fprintf(f, "%s %s\n", what, detail ? detail : "");
  fclose(f);
}
int socket(int domain, int type, int protocol) {
  static int (*real)(int, int, int);
  if (!real) real = dlsym(RTLD_NEXT, "socket");
  if (domain == AF_INET || domain == AF_INET6) logline("SOCKET", domain == AF_INET ? "inet" : "inet6");
  return real(domain, type, protocol);
}
int connect(int fd, const struct sockaddr* addr, socklen_t len) {
  static int (*real)(int, const struct sockaddr*, socklen_t);
  if (!real) real = dlsym(RTLD_NEXT, "connect");
  if (addr && (addr->sa_family == AF_INET || addr->sa_family == AF_INET6)) {
    char buf[64] = "";
    if (addr->sa_family == AF_INET) inet_ntop(AF_INET, &((const struct sockaddr_in*)addr)->sin_addr, buf, sizeof buf);
    else inet_ntop(AF_INET6, &((const struct sockaddr_in6*)addr)->sin6_addr, buf, sizeof buf);
    logline("CONNECT", buf);
  }
  return real(fd, addr, len);
}
ssize_t sendto(int fd, const void* b, size_t n, int flags, const struct sockaddr* addr, socklen_t len) {
  static ssize_t (*real)(int, const void*, size_t, int, const struct sockaddr*, socklen_t);
  if (!real) real = dlsym(RTLD_NEXT, "sendto");
  if (addr && (addr->sa_family == AF_INET || addr->sa_family == AF_INET6)) logline("SENDTO", "");
  return real(fd, b, n, flags, addr, len);
}
int getaddrinfo(const char* node, const char* service, const struct addrinfo* hints, struct addrinfo** res) {
  static int (*real)(const char*, const char*, const struct addrinfo*, struct addrinfo**);
  if (!real) real = dlsym(RTLD_NEXT, "getaddrinfo");
  logline("LOOKUP", node);
  const char* host = getenv("FAKE_HOST");
  if (host && node && strcmp(host, node) == 0) {
    const char* mode = getenv("FAKE_HOST_MODE");
    if (!mode) mode = "local";
    if (!strcmp(mode, "fail")) return EAI_NONAME;
    if (!strcmp(mode, "stall")) {
      const char* s = getenv("STALL_SECONDS");
      sleep(s ? atoi(s) : 60);
      return EAI_AGAIN;
    }
    struct addrinfo h = {0};
    h.ai_family = AF_INET;
    h.ai_socktype = hints ? hints->ai_socktype : SOCK_STREAM;
    return real(!strcmp(mode, "blackhole") ? "192.0.2.1" : "127.0.0.1", service, &h, res);
  }
  return real(node, service, hints, res);
}
