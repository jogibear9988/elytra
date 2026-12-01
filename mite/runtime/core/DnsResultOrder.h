#pragma once

#include <string_view>

namespace Mite {
inline constexpr std::string_view dns_result_order_option = "--dns-result-order";

constexpr bool valid_dns_result_order(std::string_view value)
{
    return value == "verbatim" || value == "ipv4first" || value == "ipv6first";
}
}
