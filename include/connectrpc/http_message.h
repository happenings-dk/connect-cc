// http_message.h | include/connectrpc/http_message.h | rev 0.1.0
#ifndef CONNECTCPP_INCLUDE_CONNECTRPC_HTTP_MESSAGE_H_
#define CONNECTCPP_INCLUDE_CONNECTRPC_HTTP_MESSAGE_H_

#include <stdint.h>

#include <string>
#include <utility>
#include <vector>

namespace connectrpc {
// Header names are lowercase. Repeated values retain their order.
using Metadata = std::vector<std::pair<std::string, std::string>>;
struct HttpMessage {
  int32_t stream_id = 0;
  Metadata headers;
  std::string body;
};
}  // namespace connectrpc
#endif  // CONNECTCPP_INCLUDE_CONNECTRPC_HTTP_MESSAGE_H_
