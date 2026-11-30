#include "FetchHooks.h"

namespace Firefly::FetchHooks {
namespace {
    thread_local Hooks const* hooks;
}

void bind_inline_executor(Hooks const& callbacks)
{
    VERIFY(!hooks || hooks == &callbacks);
    hooks = &callbacks;
}

RefPtr<Pending> dispatch(Params const& params)
{
    return hooks ? hooks->dispatch(params) : nullptr;
}

RefPtr<Pending> dispatch_file_interception(Params const& params)
{
    return hooks ? hooks->dispatch_file_interception(params) : nullptr;
}

bool is_cors_scheme(StringView scheme)
{
    return hooks && hooks->is_cors_scheme(scheme);
}

NonnullRefPtr<Pending> before(Params const& params, Before continuation)
{
    return hooks ? hooks->before(params, move(continuation)) : continuation();
}

void headers(Params const& params, NonnullRefPtr<Response> response, Head continuation)
{
    if (!hooks || !hooks->headers(params, response, continuation))
        continuation(move(response));
}
}
