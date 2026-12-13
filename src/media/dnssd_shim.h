/* What libdns_sd.so.1 (dnssd_shim.c) and the app say to each other.
 *
 * SteamOS runs avahi-daemon with publishing turned off, so the headset
 * build bundles its own libdns_sd in place of Avahi's. UxPlay calls
 * DNSServiceRegister as usual; the library hands the service to the app,
 * whose mDNS responder (mdns.h) announces it, and says it worked.
 *
 * Each DNSServiceRegister opens a connection to a unix socket in the
 * abstract namespace, named by MANATEE_DNSSD_SOCKET, and sends one message.
 * Closing the connection (DNSServiceRefDeallocate, or UxPlay exiting)
 * withdraws the service. All numbers are big-endian:
 *
 *   u32 length of what follows
 *   u16 n, then n bytes: the instance name ("Manatee", UTF-8)
 *   u16 n, then n bytes: the service type ("_airplay._tcp")
 *   u16 port
 *   u16 n, then n bytes: the TXT record, as DNS rdata
 *
 * The app answers one byte: 0 when it took the service.
 */
#ifndef MANATEE_DNSSD_SHIM_H
#define MANATEE_DNSSD_SHIM_H

#define MANATEE_DNSSD_ENV "MANATEE_DNSSD_SOCKET"
#define MANATEE_DNSSD_MAX_MESSAGE 4096

#endif
