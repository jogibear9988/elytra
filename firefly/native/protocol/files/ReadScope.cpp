/*
 * Directory scope rules adapted from Ladybird's former LibWebView/LocalFileRoot.cpp.
 * Copyright (c) 2026-present, the Ladybird developers.
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include "ReadScope.h"
#include <AK/AnyOf.h>
#include <AK/LexicalPath.h>
#include <AK/NeverDestroyed.h>
#include <AK/WeakPtr.h>
#include <LibCore/StandardPaths.h>
#include <LibCore/System.h>
#include <LibFileSystem/FileSystem.h>
#include <LibWebView/Application.h>
#include <LibWebView/CanonicalDocument.h>
#include <LibWebView/NavigationLoader.h>
#include <LibWebView/Utilities.h>
#include <LibWebView/WebContentPage.h>

namespace Firefly::LocalFiles {

#ifndef AK_OS_WINDOWS
namespace {
    struct Root {
        ByteString path;
        bool directory;
    };

    struct Pending {
        WeakPtr<WebView::NavigationLoader const> loader;
        WeakPtr<WebView::CanonicalDocument const> document;
        Optional<ByteString> opened_path;
    };

    struct Grant {
        WeakPtr<WebView::CanonicalDocument const> document;
        Root root;
    };

    NeverDestroyed<Vector<Pending>> pending;
    NeverDestroyed<Vector<Grant>> grants;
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
        pending->append({ loader.make_weak_ptr<WebView::NavigationLoader const>(), {}, {} });
        return pending->last();
    }

    void publish_if_ready(Pending& entry)
    {
        if (!entry.document || !entry.opened_path.has_value())
            return;
        grants->append({ move(entry.document), root_for_file(entry.opened_path.release_value()) });
    }

    bool page_covers(WebView::WebContentPage const& page, StringView path)
    {
        return any_of(*grants, [&](auto const& grant) {
            auto document = grant.document.strong_ref();
            return document && document->host() == &page && covers(grant.root, path)
                && page.hosted_document_with_id(document->id()).ptr() == document.ptr();
        });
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

ErrorOr<IPC::File> open_for_page(
    [[maybe_unused]] WebView::WebContentPage const& page, ByteString const& path)
{
#ifndef AK_OS_WINDOWS
    if (!LexicalPath::is_absolute_path(path) || path.view().contains('\0'))
        return Error::from_errno(EACCES);
    auto canonical = TRY(FileSystem::real_path(path));
    if (!page_covers(page, canonical))
        return Error::from_errno(EACCES);
    auto file = TRY(WebView::open_local_file_for_renderer(canonical));
    auto opened_path = TRY(descriptor_path(file.fd()));
    if (!page_covers(page, opened_path))
        return Error::from_errno(EACCES);
    return file;
#else
    return WebView::open_local_file_for_renderer(path);
#endif
}

}
