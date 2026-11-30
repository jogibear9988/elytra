/** Adapt framed file responses to real LibWeb pending responses and bounded body streams. */
#pragma once
#include "native/protocol/files/StreamResponseHead.h"
#include <AK/Function.h>
#include <AK/ThreadID.h>
#include <AK/Weakable.h>
#include <LibFetch/Fetch/Engine/FetchBodyDeliveryGate.h>
#include <LibFetch/Fetch/Engine/FetchEngineRecord.h>
#include <LibFetch/Fetch/Fetching/PendingResponse.h>
#include <LibFetch/Fetch/Infrastructure/FetchParams.h>
#include <LibWeb/Export.h>

namespace Firefly::ProtocolFetch {
class WEB_API Response final : public RefCounted<Response>, public Weakable<Response> {
public:
    struct Callbacks {
        // Native transport grants; no JS/page setter is installed by this adapter.
        Function<void(u64)> credit;
        Function<void()> cancel;
        // A terminal packet may precede asynchronous header authorization.
        Function<void()> completed;
    };

    static ErrorOr<NonnullRefPtr<Response>> create(Web::Fetch::Infrastructure::FetchParams const&,
        u64 epoch, u32 request, Callbacks, u64 maximum_length = Protocols::file_size_limit);

    ~Response();

    // Retain the pending response before receiving frames. Terminal paths release our reference.
    NonnullRefPtr<Web::Fetch::Fetching::PendingResponse> pending() const;

    void when_loaded(Web::Fetch::Fetching::PendingResponse::Callback);

    ErrorOr<void> receive(ReadonlyBytes);

    void stop();

    bool finished() const
    {
        return m_finished;
    }

    bool headers_received() const
    {
        return m_head.has_value();
    }

private:
    class Transport;

    struct CallbackOwner : RefCounted<CallbackOwner> {
        explicit CallbackOwner(Callbacks value)
            : callbacks(move(value))
        {
        }

        Callbacks callbacks;
    };

    Response(Web::Fetch::Infrastructure::FetchParams const&, u64, u32, NonnullRefPtr<CallbackOwner>,
        u64);

    ErrorOr<void> reject();

    void finish_head(NonnullRefPtr<Web::Fetch::Infrastructure::Response>);

    void finish_complete();

    void fail();

    void release_fetch_state();

    void resume(u64);

    void pause();

    RefPtr<Web::Fetch::Fetching::PendingResponse> m_pending;
    RefPtr<Web::Fetch::Infrastructure::FetchParams const> m_params;
    RefPtr<Web::Fetch::Engine::FetchLoad> m_load;
    NonnullRefPtr<Web::Fetch::Engine::FetchBodyDeliveryGate> m_gate;
    RefPtr<Web::Fetch::Engine::FetchByteChannel> m_channel;
    WeakPtr<Web::Fetch::Infrastructure::Response> m_response;
    RefPtr<Transport> m_transport;
    Optional<Protocols::StreamResponseHead> m_head;
    RefPtr<CallbackOwner> m_callbacks;
    u64 const m_epoch;
    u32 const m_request;
    u64 const m_maximum_length;
    u64 m_received { 0 };
    u64 m_requested { 0 };
    u64 m_allowance { 0 };
    bool m_finished { false };
    bool m_head_ready { false };
    bool m_complete_received { false };
    AK::ThreadID m_thread { AK::ThreadID::current() };
};
}
