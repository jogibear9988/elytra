/** Owned callbacks for LibWeb's inline Fetch executor. LibFetch has no LibWeb dependency. */
#pragma once

#include <LibFetch/Fetch/Fetching/PendingResponse.h>
#include <LibFetch/Fetch/Infrastructure/FetchParams.h>

namespace Firefly::FetchHooks {
using Params = Web::Fetch::Infrastructure::FetchParams;
using Pending = Web::Fetch::Fetching::PendingResponse;
using Response = Web::Fetch::Infrastructure::Response;
using Before = Function<NonnullRefPtr<Pending>()>;
using Head = Function<void(NonnullRefPtr<Response>)>;

struct Hooks {
    RefPtr<Pending> (*dispatch)(Params const&);

    RefPtr<Pending> (*dispatch_file_interception)(Params const&);

    bool (*is_cors_scheme)(StringView);

    NonnullRefPtr<Pending> (*before)(Params const&, Before);

    bool (*headers)(Params const&, NonnullRefPtr<Response>, Head&);
};

// The callback table has static lifetime. Install only where the upstream inline
// executor runs both the Fetch engine and its controller registry on the agent.
FETCH_API void bind_inline_executor(Hooks const&);

RefPtr<Pending> dispatch(Params const&);

RefPtr<Pending> dispatch_file_interception(Params const&);

bool is_cors_scheme(StringView);

NonnullRefPtr<Pending> before(Params const&, Before);

void headers(Params const&, NonnullRefPtr<Response>, Head);
}
