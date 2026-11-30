#include "Cors.h"
#include <LibFetch/Fetch/Fetching/Checks.h>
#include <LibFetch/Fetch/Infrastructure/HTTP/CORS.h>

namespace Firefly::ProtocolFetch {

bool has_unsafe_request_headers(HTTP::HeaderList const& headers)
{
    return !Web::Fetch::Infrastructure::get_cors_unsafe_header_names(headers).is_empty();
}

bool allows_cors_response(Web::Fetch::Infrastructure::Request const& request,
    Web::Fetch::Infrastructure::Response const& response)
{
    return Web::Fetch::Fetching::cors_check(request, response);
}

}
