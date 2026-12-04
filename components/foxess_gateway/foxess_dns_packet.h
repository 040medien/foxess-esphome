#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace esphome::foxess_gateway {

// Pure C++ DNS encoder/decoder; no ESPHome or ESP-IDF dependencies. All packets
// fit in 512 bytes and use the client's uncompressed first-question QNAME.
class FoxessDnsPacket {
 public:
  struct Question {
    std::string hostname;
    uint16_t type;
    const char *result;
  };

  // Returns response length (0 = malformed/unsupported query, do not respond).
  // When supplied, question is populated only for a generated response.
  static size_t respond(const uint8_t *query, size_t query_length,
                        uint8_t *response, size_t response_capacity,
                        const std::vector<std::string> &domains,
                        const uint8_t answer_ipv4[4], Question *question = nullptr);
};

}  // namespace esphome::foxess_gateway
