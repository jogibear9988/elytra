/*
 * Directory scope rules adapted from Ladybird's former LibWebView/LocalFileRoot.cpp.
 * Copyright (c) 2026-present, the Ladybird developers.
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include "ReadScope.h"
#include "Limits.h"
#include "native/protocol/FilePolicy.h"
#include <AK/AnyOf.h>
#include <AK/LexicalPath.h>
#include <AK/NeverDestroyed.h>
#include <AK/WeakPtr.h>
#include <LibCore/StandardPaths.h>
#include <LibCore/System.h>
#include <LibFileSystem/FileSystem.h>
#include <LibWebView/Application.h>
#include <LibWebView/CanonicalDocument.h>
#include <LibWebView/CanonicalEnvironmentSettingsObject.h>
#include <LibWebView/CanonicalNavigable.h>
#include <LibWebView/CanonicalTraversable.h>
#include <LibWebView/CanonicalWindow.h>
#include <LibWebView/NavigationLoader.h>
#include <LibWebView/Utilities.h>
#include <LibWebView/WebContentClient.h>
#include <LibWebView/WebContentPage.h>
#include <LibWebView/WebWorkerClient.h>

namespace Firefly::LocalFiles {

namespace {
    struct InterceptedOpen {
        WeakPtr<WebView::CanonicalNavigable const> navigable;
        Utf16String navigation_id;
        URL::URL url;
        u64 policy_generation;
        bool initiating { true };
    };

    struct InterceptedLoad {
        WeakPtr<WebView::NavigationLoader const> loader;
        URL::URL requested_url;
        u64 policy_generation;
    };

    NeverDestroyed<Vector<InterceptedOpen>> intercepted_opens;
    NeverDestroyed<Vector<InterceptedLoad>> intercepted_loads;
}

void begin_browser_navigation(
    WebView::CanonicalTraversable& traversable, Web::HTML::PreparedNavigationDescriptor navigation)
{
    auto policy = Protocols::file_policy_snapshot();
    if (!policy.active || navigation.url.scheme() != "file"sv
        || navigation.source_snapshot_params.fetch_client.has_value()
        || navigation.user_involvement != Web::HTML::UserNavigationInvolvement::BrowserUI) {
        traversable.begin_navigation(move(navigation));
        return;
    }

    intercepted_opens->remove_all_matching([](auto const& entry) {
        auto const* navigable = entry.navigable.ptr();
        return !navigable
            || (!entry.initiating && !navigable->navigation_with_id(entry.navigation_id));
    });
    auto& navigable = static_cast<WebView::CanonicalNavigable&>(traversable);
    auto weak_navigable = navigable.make_weak_ptr<WebView::CanonicalNavigable const>();
    auto id = navigation.navigation_id;
    intercepted_opens->append({ weak_navigable, id, navigation.url, policy.generation });
    traversable.begin_navigation(move(navigation));

    // Navigation callbacks may reenter. Keep each marker until its own
    // browser navigation returns, even if another navigation starts first.
    for (auto& entry : *intercepted_opens) {
        if (entry.navigable.ptr() == weak_navigable.ptr() && entry.navigation_id == id) {
            entry.initiating = false;
            break;
        }
    }
}

void bind_intercepted_navigation(
    WebView::NavigationLoader const& loader, WebView::CanonicalNavigable const& navigable)
{
    auto const& request = loader.request();
    if (request.source_snapshot_params.fetch_client.has_value())
        return;
    auto opened = intercepted_opens->find_if([&](auto const& entry) {
        return entry.navigable.ptr() == &navigable && entry.navigation_id == request.navigation_id
            && entry.url == request.history_entry.url;
    });
    if (opened.is_end())
        return;

    intercepted_loads->remove_all_matching([](auto const& entry) { return !entry.loader; });
    intercepted_loads->append({ loader.make_weak_ptr<WebView::NavigationLoader const>(),
        move(opened->url), opened->policy_generation });
    intercepted_opens->remove(opened.index());
}

Optional<bool> intercepted_body_is_valid(
    WebView::NavigationLoader const& loader, Web::HTML::NavigationPopulationResult const& result)
{
    auto intercepted = intercepted_loads->find_if(
        [&](auto const& entry) { return entry.loader.ptr() == &loader; });
    if (intercepted.is_end())
        return {};

    auto policy = Protocols::file_policy_snapshot();
    if (!policy.active || policy.generation != intercepted->policy_generation)
        return false;
    auto const* params
        = result.navigation_params.get_pointer<Web::HTML::NavigationParamsDescriptor>();
    if (!params)
        return false;
    auto const& requested_url = intercepted->requested_url;
    if (!loader.request().history_entry.url.equals(requested_url, URL::ExcludeFragment::Yes))
        return false;
    auto const& response_url
        = params->response.url_list.is_empty() ? requested_url : params->response.url_list.last();
    auto const* bytes = params->response.body.get_pointer<ByteBuffer>();
    return response_url.equals(requested_url, URL::ExcludeFragment::Yes) && bytes
        && bytes->size() <= Protocols::navigation_body_limit;
}

#ifndef AK_OS_WINDOWS
namespace {
    struct Root {
        ByteString path;
        bool directory;

        bool operator==(Root const&) const = default;
    };

    struct Pending {
        WeakPtr<WebView::NavigationLoader const> loader;
        WeakPtr<WebView::CanonicalDocument const> document;
        Optional<ByteString> opened_path;
        Optional<Root> source_root;
        bool constrained { false };
    };

    struct Grant {
        WeakPtr<WebView::CanonicalDocument const> document;
        Root root;
    };

    struct WorkerGrant {
        WeakPtr<WebView::WebWorkerClient const> worker;
        Root root;
    };

    NeverDestroyed<Vector<Pending>> pending;
    NeverDestroyed<Vector<Grant>> grants;
    NeverDestroyed<Vector<WorkerGrant>> worker_grants;
    NeverDestroyed<ByteString> instance_directory;

    bool covers(Root const& root, StringView path)
    {
        if (!LexicalPath::is_absolute_path(path))
            return false;
        return root.directory ? LexicalPath { path }.is_child_of(LexicalPath { root.path })
                              : path == root.path;
    }

    ByteString resolve_directory(ByteString const& path)
    {
        if (auto resolved = FileSystem::real_path(path); !resolved.is_error())
            return resolved.release_value();
        return LexicalPath::canonicalized_path(path);
    }

    Root root_for_file(ByteString path)
    {
        auto directory = LexicalPath::dirname(path);
        if (directory == "/"sv
            || covers(
                { directory, true }, resolve_directory(Core::StandardPaths::home_directory())))
            return { move(path), false };

        auto const& protected_paths = WebView::Application::profile().paths();
        auto const& process_directory = instance_directory.get();
        for (auto const* value :
            { &protected_paths.config, &protected_paths.data, &protected_paths.cache,
                &protected_paths.runtime, &protected_paths.identity, &process_directory }) {
            if (value->is_empty())
                continue;
            auto protected_path = resolve_directory(*value);
            if (covers({ directory, true }, protected_path)
                || covers({ move(protected_path), true }, directory))
                return { move(path), false };
        }

        return { move(directory), true };
    }

    Pending& find_or_add(WebView::NavigationLoader const& loader)
    {
        pending->remove_all_matching([](auto const& entry) { return !entry.loader; });
        grants->remove_all_matching([](auto const& entry) { return !entry.document; });
        for (auto& entry : *pending) {
            if (entry.loader.ptr() == &loader)
                return entry;
        }

        pending->append({ loader.make_weak_ptr<WebView::NavigationLoader const>(), {}, {}, {} });
        return pending->last();
    }

    void publish_if_ready(Pending& entry)
    {
        if (!entry.document || !entry.opened_path.has_value())
            return;
        auto root = root_for_file(entry.opened_path.release_value());
        if (entry.source_root.has_value() && !entry.source_root->directory)
            root = *entry.source_root;
        grants->append({ move(entry.document), move(root) });
    }

    bool page_covers(WebView::WebContentPage const& page, StringView path)
    {
        return any_of(*grants, [&](auto const& grant) {
            auto document = grant.document.strong_ref();
            return document && document->host() == &page && covers(grant.root, path)
                && page.hosted_document_with_id(document->id()).ptr() == document.ptr();
        });
    }

    Root const* worker_root(WebView::WebWorkerClient const& worker)
    {
        if (!worker.inside_settings() || !worker.may_read_local_files())
            return nullptr;
        for (auto const& grant : *worker_grants) {
            if (grant.worker.ptr() == &worker)
                return &grant.root;
        }

        return nullptr;
    }

    // outside_settings is the canonical object already verified by WorkerAgentManager.
    // A process that hosts multiple documents contributes only its actual owner's root.
    Root const* owner_root(WebView::WebWorkerClient const& child,
        WebView::CanonicalEnvironmentSettingsObject const& outside_settings)
    {
        auto session = child.session();
        if (!session)
            return nullptr;
        for (auto const& grant : *grants) {
            auto document = grant.document.strong_ref();
            if (!document
                || &document->relevant_global_object().relevant_settings_object()
                    != &outside_settings)
                continue;
            auto page = document->host();
            if (page && page->is_open() && &page->client().session() == session.ptr()
                && page->hosted_document_with_id(document->id()).ptr() == document.ptr())
                return &grant.root;
        }

        for (auto const& grant : *worker_grants) {
            auto owner = grant.worker.strong_ref();
            if (owner && owner->inside_settings() == &outside_settings
                && owner->session().ptr() == session.ptr())
                return &grant.root;
        }

        return nullptr;
    }

    template <typename Check>
    ErrorOr<IPC::File> open_scoped(ByteString const& path, Check const& allows)
    {
        if (!LexicalPath::is_absolute_path(path) || path.view().contains('\0'))
            return Error::from_errno(EACCES);
        auto canonical = TRY(FileSystem::real_path(path));
        if (!allows(canonical))
            return Error::from_errno(EACCES);
        auto file = TRY(WebView::open_local_file_for_renderer(canonical));
        auto opened_path = TRY(descriptor_path(file.fd()));
        if (!allows(opened_path))
            return Error::from_errno(EACCES);
        return file;
    }
}
#endif

void set_instance_directory([[maybe_unused]] ByteString const& path)
{
#ifndef AK_OS_WINDOWS
    instance_directory.get() = resolve_directory(path);
#endif
}

ErrorOr<ByteString> descriptor_path([[maybe_unused]] int fd)
{
#if defined(AK_OS_MACOS)
    char path[PATH_MAX] {};
    if (fcntl(fd, F_GETPATH, path) < 0)
        return Error::from_errno(errno);
    return ByteString(path, strlen(path));
#elif defined(AK_OS_LINUX)
    char path[PATH_MAX] {};
    auto link = TRY(String::formatted("/proc/self/fd/{}", fd)).to_byte_string();
    auto size = readlink(link.characters(), path, sizeof(path));
    if (size < 0)
        return Error::from_errno(errno);
    if (static_cast<size_t>(size) == sizeof(path))
        return Error::from_errno(ENAMETOOLONG);
    return ByteString(path, static_cast<size_t>(size));
#else
    return Error::from_errno(ENOTSUP);
#endif
}

void bind_document([[maybe_unused]] WebView::NavigationLoader const& loader,
    [[maybe_unused]] WebView::CanonicalDocument const& document)
{
#ifndef AK_OS_WINDOWS
    if (document.creation_url().scheme() != "file"sv)
        return;
    auto& entry = find_or_add(loader);
    entry.document = document.make_weak_ptr<WebView::CanonicalDocument const>();
    publish_if_ready(entry);
#endif
}

void record_read([[maybe_unused]] WebView::NavigationLoader const& loader,
    [[maybe_unused]] ByteString canonical_path)
{
#ifndef AK_OS_WINDOWS
    if (!LexicalPath::is_absolute_path(canonical_path))
        return;
    auto& entry = find_or_add(loader);
    entry.opened_path = move(canonical_path);
    publish_if_ready(entry);
#endif
}

void constrain_navigation([[maybe_unused]] WebView::NavigationLoader const& loader,
    [[maybe_unused]] WebView::WebContentClient const& worker,
    [[maybe_unused]] Web::HTML::NavigationSourceSnapshot const& snapshot)
{
#ifndef AK_OS_WINDOWS
    // A browser-initiated load can lack a source entirely. Renderer-originated
    // file navigation requires a source client at IPC admission.
    if (!snapshot.fetch_client.has_value())
        return;

    auto& entry = find_or_add(loader);
    entry.constrained = true;
    for (auto const& grant : *grants) {
        auto document = grant.document.strong_ref();
        if (!document)
            continue;
        auto page = document->host();
        if (!page || !page->is_open() || &page->client().session() != &worker.session()
            || page->hosted_document_with_id(document->id()).ptr() != document.ptr())
            continue;

        auto const& settings = document->relevant_global_object().relevant_settings_object();
        if (settings.id() == snapshot.fetch_client->id) {
            entry.source_root = grant.root;
            break;
        }
    }
#endif
}

Function<ErrorOr<IPC::File>(ByteString const&)> navigation_opener(
    [[maybe_unused]] WebView::NavigationLoader const& loader)
{
#ifndef AK_OS_WINDOWS
    for (auto const& entry : *pending) {
        if (entry.loader.ptr() != &loader || !entry.constrained)
            continue;

        return [root = entry.source_root](ByteString const& path) -> ErrorOr<IPC::File> {
            if (!root.has_value())
                return Error::from_errno(EACCES);
            return open_scoped(path, [&](auto candidate) { return covers(*root, candidate); });
        };
    }
#endif
    return WebView::open_local_file_for_renderer;
}

ErrorOr<IPC::File> open_for_page(
    [[maybe_unused]] WebView::WebContentPage const& page, ByteString const& path)
{
#ifndef AK_OS_WINDOWS
    return open_scoped(path, [&](auto candidate) { return page_covers(page, candidate); });
#else
    return WebView::open_local_file_for_renderer(path);
#endif
}

void bind_worker([[maybe_unused]] WebView::WebWorkerClient const& worker,
    [[maybe_unused]] WebView::CanonicalEnvironmentSettingsObject const& outside_settings)
{
#ifndef AK_OS_WINDOWS
    worker_grants->remove_all_matching(
        [&](auto const& entry) { return !entry.worker || entry.worker.ptr() == &worker; });
    if (!worker.may_read_local_files())
        return;
    if (auto const* root = owner_root(worker, outside_settings))
        worker_grants->append({ worker.make_weak_ptr<WebView::WebWorkerClient const>(), *root });
#endif
}

bool can_share_worker([[maybe_unused]] WebView::WebWorkerClient const& worker,
    [[maybe_unused]] WebView::CanonicalEnvironmentSettingsObject const& outside_settings)
{
#ifndef AK_OS_WINDOWS
    if (worker.may_read_local_files() && worker.inside_settings()) {
        auto const* current = worker_root(worker);
        auto const* requester = owner_root(worker, outside_settings);
        if (current && requester)
            return *current == *requester;
        return current == requester;
    }
#endif
    return true;
}

ErrorOr<IPC::File> open_for_worker(
    [[maybe_unused]] WebView::WebWorkerClient const& worker, ByteString const& path)
{
#ifndef AK_OS_WINDOWS
    auto const* root = worker_root(worker);
    if (!root)
        return Error::from_errno(EACCES);
    return open_scoped(path, [&](auto candidate) { return covers(*root, candidate); });
#else
    return WebView::open_local_file_for_renderer(path);
#endif
}

}
