/** Invoke LibFetch's CORS checks from the native protocol provider. */
#pragma once

#include <LibFetch/Export.h>
#include <LibHTTP/Forward.h>

namespace Web::Fetch::Infrastructure {
class Request;
class Response;
}

namespace Firefly::ProtocolFetch {

[[nodiscard]] FETCH_API bool has_unsafe_request_headers(HTTP::HeaderList const&);

[[nodiscard]] FETCH_API bool allows_cors_response(
    Web::Fetch::Infrastructure::Request const&, Web::Fetch::Infrastructure::Response const&);

}
