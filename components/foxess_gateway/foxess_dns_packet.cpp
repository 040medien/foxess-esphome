#include "foxess_dns_packet.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <utility>

namespace esphome::foxess_gateway {
namespace {
uint16_t read16(const uint8_t *p) { return (static_cast<uint16_t>(p[0]) << 8) | p[1]; }
void write16(uint8_t *p, uint16_t v) { p[0] = v >> 8; p[1] = v & 0xFF; }
void write32(uint8_t *p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v >> 24); p[1] = static_cast<uint8_t>(v >> 16);
  p[2] = static_cast<uint8_t>(v >> 8); p[3] = static_cast<uint8_t>(v);
}

bool matches_domain(const std::string &host, const std::vector<std::string> &patterns) {
  for (const auto &pattern : patterns) {
    if (pattern == host) return true;
    if (pattern.size() > 2 && pattern.compare(0, 2, "*.") == 0) {
      const std::string suffix = pattern.substr(1);  // ".foxesscloud.com"
      if (host.size() > suffix.size() &&
          host.compare(host.size() - suffix.size(), suffix.size(), suffix) == 0) return true;
    }
  }
  return false;
}
}  // namespace

size_t FoxessDnsPacket::respond(const uint8_t *query, size_t n, uint8_t *out, size_t cap,
                                const std::vector<std::string> &domains, const uint8_t ip[4],
                                Question *question) {
  if (!query || !out || !ip || n < 17 || n > 512 || cap < 17) return 0;
  const uint16_t flags = read16(query + 2);
  // Only standard queries with one question; reject replies, truncated, and multi-question packets.
  if ((flags & 0xF800) != 0 || (flags & 0x0200) != 0 || read16(query + 4) != 1) return 0;
  std::string host;
  size_t p = 12;
  while (p < n) {
    const uint8_t label_length = query[p++];
    if (label_length == 0) break;
    // Reject compression pointers and malformed labels; one ordinary question is enough.
    if ((label_length & 0xC0) != 0 || label_length > 63 || p + label_length > n) return 0;
    if (!host.empty()) host.push_back('.');
    if (host.size() + label_length > 253) return 0;
    for (size_t i = 0; i < label_length; i++) {
      uint8_t c = query[p++];
      if (!(std::isalnum(c) || c == '-' || c == '_')) return 0;
      host.push_back(static_cast<char>(std::tolower(c)));
    }
  }
  if (p == n || host.empty() || p + 4 > n) return 0;
  const uint16_t qtype = read16(query + p);
  const uint16_t qclass = read16(query + p + 2);
  const size_t question_end = p + 4;
  // dig and most modern resolvers append an EDNS(0) OPT pseudo-record.
  // Accept one such record (including optional EDNS options), but do not
  // process arbitrary extra records or forward queries outside the AP.
  if (qclass != 1 || read16(query + 6) != 0 || read16(query + 8) != 0) return 0;
  const uint16_t additional_count = read16(query + 10);
  if (additional_count > 1) return 0;
  const bool edns = additional_count == 1;
  if (edns) {
    // OPT has a root name, type 41, 2-byte UDP size, 4-byte TTL, RDLEN.
    if (question_end + 11 > n || query[question_end] != 0 ||
        read16(query + question_end + 1) != 41 ||
        query[question_end + 6] != 0) return 0;  // EDNS version 0 only.
    const uint16_t opt_len = read16(query + question_end + 9);
    if (question_end + 11 + opt_len != n) return 0;
  } else if (question_end != n) {
    return 0;
  }
  const bool known = matches_domain(host, domains);
  const bool answer_a = known && qtype == 1;
  const size_t required = question_end + (answer_a ? 16 : 0) + (edns ? 11 : 0);
  if (required > cap) return 0;

  std::memcpy(out, query, question_end);
  // Standard authoritative reply, preserve RD bit, no recursion; NXDOMAIN for unknown names.
  write16(out + 2, static_cast<uint16_t>(0x8400 | (flags & 0x0100) | (known ? 0 : 3)));
  write16(out + 4, 1);
  write16(out + 6, answer_a ? 1 : 0);
  write16(out + 8, 0);
  write16(out + 10, edns ? 1 : 0);
  if (answer_a) {
    uint8_t *rr = out + question_end;
    write16(rr, 0xC00C);       // Pointer to original QNAME at offset 12.
    write16(rr + 2, 1);       // TYPE A.
    write16(rr + 4, 1);       // CLASS IN.
    write32(rr + 6, 60);     // TTL 60 seconds.
    write16(rr + 10, 4);     // Four-byte IPv4 address.
    std::memcpy(rr + 12, ip, 4);
  }
  if (edns) {
    // Reply with an empty OPT, advertising only the 512-byte UDP payload
    // size supported by this minimal DNS server.
    uint8_t *opt = out + question_end + (answer_a ? 16 : 0);
    std::memset(opt, 0, 11);
    write16(opt + 1, 41);
    write16(opt + 3, 512);
  }
  if (question != nullptr) {
    const char *result = !known ? "NXDOMAIN" : (answer_a ? "A" : "NODATA");
    *question = {std::move(host), qtype, result};
  }
  return required;
}

}  // namespace esphome::foxess_gateway
