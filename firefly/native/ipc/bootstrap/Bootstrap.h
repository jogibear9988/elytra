/** Trusted control-plane endpoint handoff. No page/global/preload API is installed here. */
#pragma once
#include <AK/ByteBuffer.h>
#include <AK/Function.h>
#include <AK/JsonValue.h>
#include <AK/String.h>
#include <AK/Utf16String.h>
#include <LibIPC/File.h>
#include <LibIPC/TransportHandle.h>

namespace IPC {
class Stub;
}

namespace Firefly::Bytes {
struct BootstrapCookie {
    u64 high;
    u64 low;
};

using BootstrapReceiver = Function<void(IPC::TransportHandle, BootstrapCookie)>;

void set_bootstrap_receiver(BootstrapReceiver);

void accept_bootstrap(IPC::TransportHandle, u64 high, u64 low);

struct NavigationBinding {
    u64 page;
    u64 navigable_namespace;
    u64 navigable_local;
    Utf16String navigation;
    String url;
    u64 epoch;
};

using NavigationReceiver = Function<void(IPC::Stub&, IPC::TransportHandle, NavigationBinding)>;
void set_navigation_receiver(NavigationReceiver);

void accept_navigation(IPC::Stub&, IPC::TransportHandle, u64 page, u64 navigable_namespace,
    u64 navigable_local, Utf16String navigation, String url, u64 epoch);

struct DocumentBinding {
    NavigationBinding navigation;
    u64 document_namespace;
    u64 document_local;
};

using DocumentReceiver = Function<void(IPC::Stub&, IPC::TransportHandle, DocumentBinding)>;
void set_document_receiver(DocumentReceiver);

void accept_document(IPC::Stub&, IPC::TransportHandle, u64 page, u64 navigable_namespace,
    u64 navigable_local, u64 document_namespace, u64 document_local, Utf16String navigation,
    String url, u64 epoch);

// Application IPC has a separate document capability from file-resource grants.
struct IpcBinding {
    u64 page;
    u64 navigable_namespace;
    u64 navigable_local;
    u64 document_namespace;
    u64 document_local;
    String realm;
    u64 epoch;
};

using IpcReceiver = Function<void(IPC::Stub&, IPC::TransportHandle, IpcBinding)>;
void set_ipc_receiver(IpcReceiver);

void accept_ipc(IPC::Stub&, IPC::TransportHandle, u64 page, u64 navigable_namespace,
    u64 navigable_local, u64 document_namespace, u64 document_local, String realm, u64 epoch);

// Authenticated main-to-helper process policy; no page/preload registration surface.
using FilePolicyReceiver = Function<void(IPC::Stub&, u64 generation, bool active)>;
void set_file_policy_receiver(FilePolicyReceiver);

void accept_file_policy(IPC::Stub&, u64 generation, bool active);

// Exact-document permission checks use the authenticated main/helper connection.
using PermissionCheckReceiver = Function<bool(IPC::Stub&, u64 page, u64 document_namespace,
    u64 document_local, u64 epoch, String const& name)>;
void set_permission_check_receiver(PermissionCheckReceiver);

bool accept_permission_check(IPC::Stub&, u64 page, u64 document_namespace, u64 document_local,
    u64 epoch, String const& name);

using PermissionPolicyReceiver = Function<void(IPC::Stub&, u64 epoch, bool check, bool request)>;
void set_permission_policy_receiver(PermissionPolicyReceiver);

void accept_permission_policy(IPC::Stub&, u64 epoch, bool check, bool request);

struct FileAccessMessage {
    u64 page;
    u64 document_namespace;
    u64 document_local;
    u64 request;
    JsonValue metadata;
    ByteBuffer bytes;
    Optional<IPC::File> file;
};

using FileAccessReceiver = Function<void(IPC::Stub&, FileAccessMessage)>;

void set_file_access_request_receiver(FileAccessReceiver);

void set_file_access_reply_receiver(FileAccessReceiver);

void accept_file_access_request(
    IPC::Stub&, u64 page, u64 ns, u64 local, u64 request, JsonValue, ByteBuffer);

void accept_file_access_reply(IPC::Stub&, u64 page, u64 ns, u64 local, u64 request, JsonValue,
    ByteBuffer, Optional<IPC::File>);

}
