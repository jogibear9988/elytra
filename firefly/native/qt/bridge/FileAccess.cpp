/** Dispatch browser-owned filesystem capabilities for the currently active document. */
#include "Impl.h"
#include "SessionFileStorage.h"
#include <AK/CharacterTypes.h>
#include <AK/JsonArray.h>
#include <AK/JsonObject.h>
#include <AK/NeverDestroyed.h>
#include <AK/ScopeGuard.h>
#include <LibIPC/FireflyBootstrap.h>
#include <LibWebCommon/MimeSniff/MimeType.h>
#include <LibWebCommon/SecureContexts/AbstractOperations.h>
#include <LibWebView/Application.h>
#include <LibWebView/BrowsingSession.h>
#include <LibWebView/CanonicalDocument.h>
#include <LibWebView/CanonicalEnvironmentSettingsObject.h>
#include <LibWebView/CanonicalTraversable.h>
#include <LibWebView/CanonicalWindow.h>
#include <LibWebView/Profile.h>
#include <LibWebView/StorageJar.h>
#include <LibWebView/ViewImplementation.h>
#include <LibWebView/WebContentClient.h>
#include <LibWebView/WebContentPage.h>
#include <LibWebView/WebWorkerClient.h>
#include <QDir>
#include <QFileInfo>
#include <QMimeData>
#include <QMimeDatabase>
#include <QStandardPaths>
#include <QUrl>

namespace Firefly {
namespace {
    using Kind = FileAccessGrants::Kind;
    using Document = FileAccessGrants::Document;

    JsonObject handle_info(FileAccessGrants::Handle const& handle, JsonObject result = {})
    {
        result.set("token"sv, handle.token);
        result.set("name"sv, handle.name);
        result.set("kind"sv, handle.kind == Kind::File ? "file"sv : "directory"sv);
        if (handle.private_path.has_value()) {
            JsonArray components;
            for (auto const& name : *handle.private_path)
                components.must_append(name);
            result.set("privatePath"sv, move(components));
        }

        if (handle.native_reference.has_value()) {
            JsonArray components;
            for (auto const& name : handle.native_reference->components)
                components.must_append(name);
            JsonObject reference;
            reference.set("ticket"sv, handle.native_reference->ticket);
            reference.set("components"sv, move(components));
            result.set("nativeReference"sv, move(reference));
        }

        return result;
    }

    ErrorOr<FileAccessGrants::Handle> open_storage_handle(FileAccessGrants& grants,
        Document document, StringView profile_data, StringView bucket_key, StringView operation,
        JsonObject const& options)
    {
        if (operation == "getPrivateDirectory"sv)
            return grants.admit_private(document, profile_data, bucket_key);

        auto kind = options.get_string("kind"sv);
        auto reference = options.get_object("nativeReference"sv);
        auto encoded_path = operation == "reopenNative"sv && reference.has_value()
            ? reference->get_array("components"sv)
            : options.get_array("privatePath"sv);
        if (!kind.has_value() || (*kind != "file"sv && *kind != "directory"sv)
            || !encoded_path.has_value() || encoded_path->size() > 64)
            return Error::from_errno(EINVAL);

        Vector<String> components;
        for (size_t i = 0; i < encoded_path->size(); ++i) {
            auto const& value = encoded_path->at(i);
            if (!value.is_string())
                return Error::from_errno(EINVAL);
            TRY(components.try_append(value.as_string()));
        }

        auto entry_kind = *kind == "file"sv ? Kind::File : Kind::Directory;
        if (operation == "reopenNative"sv) {
            if (!reference.has_value())
                return Error::from_errno(EINVAL);
            auto ticket = reference->get_string("ticket"sv);
            if (!ticket.has_value())
                return Error::from_errno(EINVAL);
            return grants.reopen_native(document, profile_data, bucket_key,
                { ticket.release_value(), move(components) }, entry_kind);
        }

        return grants.reopen_private(document, profile_data, bucket_key, components, entry_kind);
    }

    ErrorOr<JsonObject> permission_snapshot(
        FileAccessGrants const& grants, Document document, String const& token, bool writable)
    {
        auto read = TRY(grants.permission(document, token, false));
        auto write = TRY(grants.permission(document, token, true));
        JsonObject result;
        result.set("permission"sv, writable ? write : read);
        result.set("readPermission"sv, read);
        result.set("writePermission"sv, write);
        return result;
    }

    StringView file_access_error(Error const& error)
    {
        if (!error.is_errno())
            return "UnknownError"sv;

        switch (error.code()) {
        case EBUSY:
        case EAGAIN:
            return "InvalidStateError"sv;
        case ENOENT:
            return "NotFoundError"sv;
        case EISDIR:
        case ENOTDIR:
            return "TypeMismatchError"sv;
        case ENOTEMPTY:
        case EEXIST:
        case EXDEV:
            return "InvalidModificationError"sv;
        case EBADF:
            return "InvalidStateError"sv;
        case ENOLCK:
        case EROFS:
            return "NoModificationAllowedError"sv;
        case EACCES:
        case EPERM:
            return "NotAllowedError"sv;
        case ENOTSUP:
            return "NotSupportedError"sv;
        case EINVAL:
            return "TypeError"sv;
        case E2BIG:
        case ENOSPC:
            return "QuotaExceededError"sv;
        default:
            return "UnknownError"sv;
        }
    }

    struct Reply {
        RefPtr<WebView::WebContentPage> page;
        Document document;
        u64 request;

        void send(JsonObject metadata, ByteBuffer bytes = {}, Optional<IPC::File> file = {}) const
        {
            if (page->is_open())
                page->client().async_firefly_file_access_reply(page->id().value(),
                    document.namespace_id, document.local_id, request, move(metadata),
                    bytes.bytes(), move(file));
        }

        void fail(StringView name) const
        {
            JsonObject metadata;
            metadata.set("error"sv, name);
            send(move(metadata));
        }

        void fail(Error const& error) const
        {
            fail(file_access_error(error));
        }
    };

    bool accessible_origin(WebView::WebContentPage& page, Document id)
    {
        auto document = page.hosted_document_with_id(id);
        if (!document)
            return false;
        auto const& origin = document->origin();
        auto top = document->top_level_origin();
        return !origin.is_opaque() && top.has_value() && origin.is_same_origin(*top)
            && Web::SecureContexts::is_origin_potentially_trustworthy(origin)
            == Web::SecureContexts::Trustworthiness::PotentiallyTrustworthy;
    }

    QString qt_string(String const& value)
    {
        return QString::fromUtf8(
            value.bytes_as_string_view().characters_without_null_termination(), value.byte_count());
    }

    ErrorOr<void> apply_picker_options(JsonObject const& options, FilePicker::Selection& selection)
    {
        if (auto location = options.get_string("startIn"sv); location.has_value()) {
            using Location = QStandardPaths::StandardLocation;
            Location folder;
            if (*location == "desktop"sv)
                folder = Location::DesktopLocation;
            else if (*location == "documents"sv)
                folder = Location::DocumentsLocation;
            else if (*location == "downloads"sv)
                folder = Location::DownloadLocation;
            else if (*location == "music"sv)
                folder = Location::MusicLocation;
            else if (*location == "pictures"sv)
                folder = Location::PicturesLocation;
            else if (*location == "videos"sv)
                folder = Location::MoviesLocation;
            else
                return Error::from_errno(EINVAL);

            selection.initial_directory = QStandardPaths::writableLocation(folder);
        }

        auto groups = options.get_array("filterGroups"sv);
        auto exclude_all = options.get_bool("excludeAcceptAllOption"sv).value_or(false);
        if ((!groups.has_value() || groups->is_empty()) && !exclude_all)
            return {};
        if (!groups.has_value() || groups->is_empty() || groups->size() > 16
            || selection.mode == FilePicker::Mode::Directory)
            return Error::from_errno(EINVAL);

        QMimeDatabase database;
        for (size_t i = 0; i < groups->size(); ++i) {
            auto const& value = groups->at(i);
            if (!value.is_object())
                return Error::from_errno(EINVAL);

            auto const& group = value.as_object();
            auto extensions = group.get_array("extensions"sv);
            auto description = group.get_string("description"sv);
            auto mimes = group.get_array("mimes"sv);
            if (!extensions.has_value() || extensions->size() > 32 || !mimes.has_value()
                || mimes->size() > 16 || !description.has_value()
                || description->byte_count() > 256)
                return Error::from_errno(EINVAL);

            QStringList patterns;
            for (size_t index = 0; index < extensions->size(); ++index) {
                auto const& suffix = extensions->at(index);
                if (!suffix.is_string())
                    return Error::from_errno(EINVAL);
                auto extension = suffix.as_string().bytes_as_string_view();
                if (extension.length() < 2 || extension.length() > 16 || !extension.starts_with('.')
                    || extension.ends_with('.'))
                    return Error::from_errno(EINVAL);
                for (auto character : extension) {
                    if (!is_ascii_alphanumeric(character) && character != '.' && character != '+')
                        return Error::from_errno(EINVAL);
                }

                patterns.append("*" + qt_string(suffix.as_string()));
            }

            for (size_t index = 0; index < mimes->size(); ++index) {
                auto const& mime = mimes->at(index);
                if (!mime.is_string() || mime.as_string().byte_count() > 127)
                    return Error::from_errno(EINVAL);
                auto parsed
                    = Web::MimeSniff::MimeType::parse(mime.as_string().bytes_as_string_view());
                if (!parsed.has_value() || !parsed->parameters().is_empty())
                    return Error::from_errno(EINVAL);
                patterns.append(FilePicker::mime_patterns(
                    database, qt_string(parsed->essence()), parsed->subtype() == "*"sv ? 128 : 16));
            }

            if (patterns.isEmpty())
                continue;

            patterns.removeDuplicates();
            patterns = patterns.mid(0, 256);
            auto label = qt_string(*description).simplified();
            label.replace('(', '[').replace(')', ']').replace(';', ',').replace(
                QChar::Null, QChar('?'));
            if (label.isEmpty())
                label = "Accepted files";
            selection.name_filters.append(FilePicker::NameFilter { move(label), move(patterns) });
        }

        if (!exclude_all)
            selection.name_filters.append(FilePicker::NameFilter { "All files", { "*" } });
        if (selection.name_filters.isEmpty())
            return Error::from_errno(EINVAL);
        return {};
    }

    bool consume_picker_activation(WebView::WebContentPage& page)
    {
        if (!page.consume_transient_user_activation())
            return false;

        page.traversable().top_level_traversable().for_each_hosting_page([](auto& host) {
            host.async_consume_user_activation(Web::HTML::UserActivationConsumption::Transient);
        });
        return true;
    }

    template <typename Responder>
    void open_writer(Responder const& reply, FileAccessGrants& grants, String const& token,
        bool keep_existing_data, FileAccessGrants::WriterLock lock, JsonObject metadata = {})
    {
        auto writer = grants.start_write(reply.document, token, keep_existing_data, lock);
        if (writer.is_error()) {
            metadata.set("error"sv, file_access_error(writer.error()));
        } else {
            auto ready = grants.prepare_write(reply.document, writer.value());
            if (ready.is_error()) {
                metadata.set("error"sv, file_access_error(ready.error()));
            } else {
                metadata.set("writer"sv, writer.release_value());
                metadata.set("preparing"sv, !ready.value());
            }
        }

        reply.send(move(metadata));
    }

    JsonObject locator_info(FileAccessGrants& grants, Document owner,
        FileAccessGrants::Handle const& handle, JsonObject result = {})
    {
        result = handle_info(handle, move(result));
        if (handle.private_path.has_value()) {
            // An idle origin-private handle only needs its authenticated locator.
            grants.release(owner, handle.token);
            result.set("token"sv, ""sv);
        }

        return result;
    }

    bool consume_private_operation(
        FileAccessGrants& grants, Document owner, JsonObject const& options)
    {
        auto token = options.get_string("token"sv);
        auto other = options.get_string("other"sv);
        return (!token.has_value() || grants.consume_private_grant(owner, *token))
            && (!other.has_value() || grants.consume_private_grant(owner, *other));
    }

    template <typename Responder>
    void dispatch_handle_operation(Responder const& reply, FileAccessGrants& grants,
        StringView operation, JsonObject const& options, ReadonlyBytes bytes,
        JsonObject permission = {})
    {
        auto token = options.get_string("token"sv);
        if (!token.has_value() || token->byte_count() != 36) {
            reply.fail("TypeError"sv);
            return;
        }

        if (operation == "beginWrite"sv) {
            using WriterLock = FileAccessGrants::WriterLock;
            auto lock = WriterLock::Shared;
            if (auto exclusive = options.get_bool("exclusive"sv); exclusive.has_value())
                lock = *exclusive ? WriterLock::Exclusive : WriterLock::Siloed;
            open_writer(reply, grants, *token,
                options.get_bool("keepExistingData"sv).value_or(false), lock, move(permission));
            return;
        }

        if (operation == "prepareWriter"sv) {
            auto ready = grants.prepare_write(reply.document, *token);
            if (ready.is_error()) {
                reply.fail(ready.error());
            } else {
                JsonObject metadata;
                metadata.set("preparing"sv, !ready.value());
                reply.send(move(metadata));
            }

            return;
        }

        if (operation.is_one_of("write"sv, "truncate"sv, "closeWriter"sv, "abortWriter"sv)) {
            auto result = [&]() -> ErrorOr<void> {
                if (operation == "write"sv) {
                    auto offset = options.get_u64("offset"sv);
                    if (!offset.has_value())
                        return Error::from_errno(EINVAL);
                    return grants.write(reply.document, *token, *offset, bytes);
                }

                if (operation == "truncate"sv) {
                    auto size = options.get_u64("size"sv);
                    if (!size.has_value())
                        return Error::from_errno(EINVAL);
                    return grants.truncate(reply.document, *token, *size);
                }

                return grants.finish_write(reply.document, *token, operation == "closeWriter"sv);
            }();

            if (result.is_error()) {
                if (operation.is_one_of("write"sv, "truncate"sv))
                    (void)grants.finish_write(reply.document, *token, false);
                reply.fail(result.error());
            } else {
                reply.send({});
            }

            return;
        }

        if (operation == "release"sv) {
            grants.release(reply.document, *token);
            reply.send({});
            return;
        }

        if (operation.is_one_of("queryPermission"sv, "requestPermission"sv)) {
            auto result = permission_snapshot(
                grants, reply.document, *token, options.get_bool("writable"sv).value_or(false));
            if (result.is_error()) {
                reply.fail(result.error());
                return;
            }

            if (operation == "requestPermission"sv
                && result.value().get_string("permission"sv) == "prompt"sv) {
                reply.fail("SecurityError"sv);
                return;
            }

            reply.send(result.release_value());
            return;
        }

        if (operation.is_one_of("sameEntry"sv, "resolve"sv)) {
            auto other = options.get_string("other"sv);
            if (!other.has_value() || other->byte_count() != 36) {
                reply.fail("TypeError"sv);
                return;
            }

            JsonObject metadata;
            if (operation == "sameEntry"sv) {
                auto result = grants.is_same_entry(reply.document, *token, *other);
                if (result.is_error()) {
                    reply.fail(result.error());
                    return;
                }

                metadata.set("same"sv, result.value());
            } else {
                auto result = grants.resolve(reply.document, *token, *other);
                if (result.is_error()) {
                    reply.fail(result.error());
                    return;
                }

                if (result.value().has_value()) {
                    JsonArray path;
                    for (auto const& component : *result.value())
                        MUST(path.append(component));
                    metadata.set("path"sv, move(path));
                } else {
                    metadata.set("path"sv, JsonValue {});
                }
            }

            reply.send(move(metadata));
            return;
        }

        if (operation.is_one_of("movePrivateEntry"sv, "moveNativeEntry"sv)) {
            auto directory = options.get_string("other"sv);
            auto name = options.get_string("name"sv);
            if ((options.has("other"sv)
                    && (!directory.has_value() || directory->byte_count() != 36))
                || (options.has("name"sv) && !name.has_value())) {
                reply.fail("TypeError"sv);
                return;
            }

            auto directory_token
                = directory.has_value() ? Optional<String> { *directory } : Optional<String> {};
            auto requested_name
                = name.has_value() ? Optional<String> { *name } : Optional<String> {};
            auto result = operation == "movePrivateEntry"sv
                ? grants.move_private_entry(reply.document, *token, directory_token, requested_name)
                : grants.move_native_entry(reply.document, *token, directory_token, requested_name);
            if (result.is_error()) {
                reply.fail(result.error());
                return;
            }

            reply.send(handle_info(result.value(), move(permission)));
            return;
        }

        if (operation.is_one_of("removePrivateEntry"sv, "removeNativeEntry"sv)) {
            auto recursive = options.get_bool("recursive"sv).value_or(false);
            auto result = operation == "removePrivateEntry"sv
                ? grants.remove_private_entry(reply.document, *token, recursive)
                : grants.remove_native_entry(reply.document, *token, recursive);
            if (result.is_error())
                permission.set("error"sv, file_access_error(result.error()));
            reply.send(move(permission));
            return;
        }

        if (operation == "remove"sv) {
            auto name = options.get_string("name"sv);
            if (!name.has_value()) {
                reply.fail("TypeError"sv);
                return;
            }

            auto result = grants.remove(reply.document, *token, name->bytes_as_string_view(),
                options.get_bool("recursive"sv).value_or(false));
            if (result.is_error())
                permission.set("error"sv, file_access_error(result.error()));
            reply.send(move(permission));
            return;
        }

        if (operation == "child"sv) {
            auto name = options.get_string("name"sv);
            auto kind = options.get_string("kind"sv);
            if (!name.has_value() || !kind.has_value()
                || !kind->bytes_as_string_view().is_one_of("file"sv, "directory"sv)) {
                reply.fail("TypeError"sv);
                return;
            }

            auto result = grants.child(reply.document, *token, name->bytes_as_string_view(),
                *kind == "file"sv ? Kind::File : Kind::Directory,
                options.get_bool("create"sv).value_or(false));
            if (result.is_error()) {
                permission.set("error"sv, file_access_error(result.error()));
                reply.send(move(permission));
            } else {
                reply.send(locator_info(grants, reply.document, result.value(), move(permission)));
            }

            return;
        }

        if (operation == "read"sv) {
            auto offset = options.get_u64("offset"sv);
            auto count = options.get_u64("count"sv);
            if (!offset.has_value() || !count.has_value()
                || *count > FileAccessGrants::max_read_size) {
                reply.fail("TypeError"sv);
                return;
            }

            auto before = grants.file_version(reply.document, *token);
            if (before.is_error()) {
                reply.fail(before.error());
                return;
            }

            auto result = grants.read(reply.document, *token, *offset, static_cast<size_t>(*count));
            if (result.is_error()) {
                reply.fail(result.error());
                return;
            }

            auto after = grants.file_version(reply.document, *token);
            if (after.is_error() || after.value().fingerprint != before.value().fingerprint) {
                reply.fail("NotReadableError"sv);
                return;
            }

            JsonObject metadata;
            auto revision = WebView::Profile::routing_identifier(
                after.value().fingerprint.bytes_as_string_view());
            metadata.set("revision"sv, revision.view());
            metadata.set("lastModified"sv, after.value().last_modified);
            if (*offset == 0) {
                auto name = grants.name(reply.document, *token);
                if (!name.is_error()) {
                    auto mime = QMimeDatabase().mimeTypeForFile(
                        qt_string(name.value()), QMimeDatabase::MatchExtension);
                    if (mime.isValid() && !mime.isDefault()) {
                        auto type = mime.name().toUtf8();
                        metadata.set("type"sv, StringView(type.constData(), type.size()));
                    }
                }
            }

            reply.send(move(metadata), result.release_value());
            return;
        }

        if (operation == "iterate"sv) {
            auto result = grants.begin_iteration(reply.document, *token);
            if (result.is_error()) {
                reply.fail(result.error());
                return;
            }

            JsonObject metadata;
            metadata.set("cursor"sv, result.release_value());
            reply.send(move(metadata));
            return;
        }

        if (operation == "closeIterator"sv) {
            grants.close_iteration(reply.document, *token);
            reply.send({});
            return;
        }

        if (operation == "nextEntries"sv) {
            auto result = grants.next_entries(
                reply.document, *token, FileAccessGrants::max_entries_per_page);
            if (result.is_error()) {
                reply.fail(result.error());
                return;
            }

            JsonArray entries;
            for (auto const& entry : result.value().entries) {
                JsonObject metadata;
                metadata.set("name"sv, entry.name);
                metadata.set("kind"sv, entry.kind == Kind::File ? "file"sv : "directory"sv);
                MUST(entries.append(move(metadata)));
            }

            JsonObject metadata;
            metadata.set("entries"sv, move(entries));
            metadata.set("done"sv, result.value().done);
            reply.send(move(metadata));
            return;
        }

        reply.fail("NotSupportedError"sv);
    }

    struct WorkerReply {
        static constexpr Document document { 1, 1 };
        mutable JsonObject metadata;
        mutable ByteBuffer data;
        mutable Optional<IPC::File> descriptor;

        void send(JsonObject value, ByteBuffer bytes = {}, Optional<IPC::File> file = {}) const
        {
            metadata = move(value);
            data = move(bytes);
            descriptor = move(file);
        }

        void fail(StringView error) const
        {
            metadata.set("error"sv, error);
        }

        void fail(Error const& error) const
        {
            fail(file_access_error(error));
        }

        Messages::WebWorkerClient::RequestOriginPrivateFileAccessResponse take()
        {
            return { move(metadata), move(data), move(descriptor) };
        }
    };

    NeverDestroyed<SessionFileStorage> session_file_storage;

    QByteArray canonical_profile_path()
    {
        auto const& path = WebView::Application::profile().paths().data;
        return QFileInfo(QString::fromUtf8(path.characters(), path.length()))
            .canonicalFilePath()
            .toUtf8();
    }

    template <typename Responder>
    bool dispatch_snapshot(Responder const& reply, FileAccessGrants& grants,
        WebView::BrowsingSession& session, StringView operation, JsonObject const& options)
    {
        if (!operation.is_one_of("beginSnapshot"sv, "prepareSnapshot"sv, "closeSnapshot"sv))
            return false;

        auto requested_token = options.get_string("token"sv);
        if (!requested_token.has_value() || requested_token->byte_count() != 36) {
            reply.fail("TypeError"sv);
            return true;
        }

        if (operation == "closeSnapshot"sv) {
            grants.close_snapshot(reply.document, *requested_token);
            reply.send({});
            return true;
        }

        // JsonObject::get_string borrows its value. Own the continuation token
        // after the begin result and its metadata leave this scope.
        String token = *requested_token;
        JsonObject metadata;
        if (operation == "beginSnapshot"sv) {
            auto profile = session_file_storage->profile_for(session, canonical_profile_path());
            if (profile.is_error()) {
                reply.fail(profile.error());
                return true;
            }

            auto const& path = profile.value();
            auto snapshot = grants.begin_snapshot(
                reply.document, token, StringView(path.constData(), path.size()));
            if (snapshot.is_error()) {
                reply.fail(snapshot.error());
                return true;
            }

            token = move(snapshot.value().token);
            metadata.set("size"sv, snapshot.value().version.size);
            metadata.set("lastModified"sv, snapshot.value().version.last_modified);
            auto mime = QMimeDatabase().mimeTypeForFile(
                qt_string(snapshot.value().name), QMimeDatabase::MatchExtension);
            if (mime.isValid() && !mime.isDefault()) {
                auto type = mime.name().toUtf8();
                metadata.set("type"sv, StringView(type.constData(), type.size()));
            }
        }

        auto result = grants.prepare_snapshot(reply.document, token);
        if (result.is_error()) {
            auto const& error = result.error();
            if (error.is_errno() && error.code() == EAGAIN)
                reply.fail("NotReadableError"sv);
            else
                reply.fail(error);
            return true;
        }

        Optional<IPC::File> file;
        if (result.value())
            file = IPC::File::adopt_file(result.release_value().release_nonnull());
        else
            metadata.set("snapshot"sv, token);
        reply.send(move(metadata), {}, move(file));
        return true;
    }

    ErrorOr<void> protect_profile(FileAccessGrants& grants, QByteArray const& canonical_profile)
    {
        if (canonical_profile.isEmpty())
            return Error::from_errno(ENOENT);
        // Protect the entire tree, including temporary profiles of other sessions, from pickers.
        auto path
            = QDir(QString::fromUtf8(canonical_profile)).filePath("ElytraOriginFiles").toUtf8();
        grants.set_private_area(TRY(String::from_utf8(StringView(path.constData(), path.size()))));
        return {};
    }

    u64 profile_private_usage(WebView::StorageJar const& jar, String const& storage_key)
    {
        auto profile = &jar == WebView::Application::default_session().storage_jar.ptr()
            ? Optional<QByteArray> { canonical_profile_path() }
            : session_file_storage->existing_profile(jar);
        if (!profile.has_value() || profile->isEmpty())
            return 0;

        auto key = WebView::Profile::routing_identifier(storage_key.bytes_as_string_view());
        auto usage = FileAccessGrants::private_usage(
            StringView(profile->constData(), profile->size()), key.view());
        return usage.is_error() ? 0 : usage.value();
    }

    struct PickerReferenceProfile {
        QByteArray path;
        ByteString origin_key;
    };

    Optional<PickerReferenceProfile> picker_reference_profile(
        WebView::WebContentPage& page, Document document_id, QByteArray const& canonical_profile)
    {
        auto document = page.hosted_document_with_id(document_id);
        if (!document)
            return {};
        auto const& settings = document->relevant_global_object().relevant_settings_object();
        auto key = WebView::obtain_a_storage_key(settings);
        if (!key.has_value())
            return {};
        auto profile
            = session_file_storage->profile_for(page.client().session(), canonical_profile);
        if (profile.is_error())
            return {};
        auto serialized = key->to_string();
        return PickerReferenceProfile { profile.release_value(),
            WebView::Profile::routing_identifier(serialized.bytes_as_string_view()) };
    }

    // The worker connection has its own authenticated environment and token namespace.
    // Restoring a reference binds a new grant under that environment's origin key.
    struct WorkerGrants {
        WeakPtr<WebView::BrowsingSession> session;
        std::unique_ptr<FileAccessGrants> grants;
    };

    NeverDestroyed<std::unordered_map<WebView::WebWorkerClient*, WorkerGrants>> worker_grants;

    void dispatch_sync_operation(WorkerReply const& reply, FileAccessGrants& grants,
        StringView operation, JsonObject const& options, ReadonlyBytes bytes)
    {
        auto token = options.get_string("token"sv);
        if (!token.has_value() || token->byte_count() != 36) {
            reply.fail("TypeError"sv);
            return;
        }

        if (operation == "syncOpen"sv) {
            auto mode = options.get_string("mode"sv);
            if (!mode.has_value()
                || !mode->bytes_as_string_view().is_one_of(
                    "read-only"sv, "readwrite"sv, "readwrite-unsafe"sv)) {
                reply.fail("TypeError"sv);
                return;
            }

            auto opened = grants.begin_sync(
                reply.document, *token, *mode != "read-only"sv, *mode == "readwrite"sv);
            if (opened.is_error()) {
                reply.fail(opened.error());
                return;
            }

            JsonObject result;
            result.set("sync"sv, opened.release_value());
            reply.send(move(result));
            return;
        }

        if (operation == "syncSize"sv) {
            auto size = grants.sync_size(reply.document, *token);
            if (size.is_error()) {
                reply.fail(size.error());
                return;
            }

            JsonObject result;
            result.set("size"sv, size.value());
            reply.send(move(result));
            return;
        }

        if (operation == "syncRead"sv) {
            auto offset = options.get_u64("offset"sv);
            auto count = options.get_u64("count"sv);
            if (!offset.has_value() || !count.has_value()
                || *count > FileAccessGrants::max_read_size) {
                reply.fail("TypeError"sv);
                return;
            }

            auto result = grants.sync_read(reply.document, *token, *offset, *count);
            if (result.is_error())
                reply.fail(result.error());
            else
                reply.send({}, result.release_value());
            return;
        }

        if (operation == "syncWrite"sv) {
            auto offset = options.get_u64("offset"sv);
            auto write_end = options.get_u64("writeEnd"sv);
            if (!offset.has_value() || (options.has("writeEnd"sv) && !write_end.has_value())) {
                reply.fail("TypeError"sv);
                return;
            }

            auto written = grants.sync_write(reply.document, *token, *offset, bytes, write_end);
            if (written.is_error()) {
                reply.fail(written.error());
                return;
            }

            JsonObject result;
            result.set("written"sv, static_cast<u64>(written.value()));
            reply.send(move(result));
            return;
        }

        auto mutate = [&]() -> ErrorOr<void> {
            if (operation == "syncTruncate"sv) {
                auto size = options.get_u64("size"sv);
                if (!size.has_value())
                    return Error::from_errno(EINVAL);
                return grants.sync_truncate(reply.document, *token, *size);
            }

            if (operation == "syncFlush"sv)
                return grants.sync_flush(reply.document, *token);
            if (operation == "syncClose"sv) {
                grants.close_sync(reply.document, *token);
                return {};
            }

            return Error::from_errno(ENOTSUP);
        };

        auto result = mutate();
        if (result.is_error())
            reply.fail(result.error());
        else
            reply.send({});
    }

    Messages::WebWorkerClient::RequestOriginPrivateFileAccessResponse receive_worker_request(
        WebView::WebWorkerClient& worker, Web::HTML::EnvironmentId const& environment,
        JsonValue metadata, ByteBuffer bytes)
    {
        WorkerReply reply;
        auto settings = worker.hosted_environment(environment);
        auto session = worker.session();
        auto top = settings.has_value() ? settings->top_level_origin() : Optional<URL::Origin> {};
        if (!session || !settings.has_value()
            || (top.has_value() && !settings->origin().is_same_origin(*top))
            || settings->origin().is_opaque()
            || Web::SecureContexts::is_origin_potentially_trustworthy(settings->origin())
                != Web::SecureContexts::Trustworthiness::PotentiallyTrustworthy) {
            reply.fail("SecurityError"sv);
            return reply.take();
        }

        if (!metadata.is_object() || bytes.size() > FileAccessGrants::max_read_size) {
            reply.fail("TypeError"sv);
            return reply.take();
        }

        auto options = move(metadata.as_object());
        auto operation = options.get_string("operation"sv);
        if (!operation.has_value()
            || (!operation->bytes_as_string_view().is_one_of("write"sv, "syncWrite"sv)
                && !bytes.is_empty())) {
            reply.fail("TypeError"sv);
            return reply.take();
        }

        if (*operation == "getStorageUsage"sv) {
            auto key = WebView::obtain_a_storage_key(*settings);
            if (!key.has_value()) {
                reply.fail("SecurityError"sv);
                return reply.take();
            }

            JsonObject result;
            result.set("usage"sv, session->storage_jar->usage(key->to_string()));
            reply.send(move(result));
            return reply.take();
        }

        if (!FileAccessGrants::supported()) {
            reply.fail("NotSupportedError"sv);
            return reply.take();
        }

        auto position = worker_grants->find(&worker);
        if (operation->bytes_as_string_view().is_one_of(
                "getPrivateDirectory"sv, "reopenPrivate"sv, "reopenNative"sv)) {
            auto storage_key = WebView::obtain_a_storage_key(*settings);
            if (!storage_key.has_value()) {
                reply.fail("SecurityError"sv);
                return reply.take();
            }

            auto canonical_profile = canonical_profile_path();
            if (canonical_profile.isEmpty()) {
                reply.fail("InvalidStateError"sv);
                return reply.take();
            }

            auto profile = session_file_storage->profile_for(*session, canonical_profile);
            if (profile.is_error()) {
                reply.fail(profile.error());
                return reply.take();
            }

            if (position == worker_grants->end()) {
                if (worker_grants->size() >= 128) {
                    reply.fail("QuotaExceededError"sv);
                    return reply.take();
                }

                auto grants = std::make_unique<FileAccessGrants>();
                if (auto protected_area = protect_profile(*grants, canonical_profile);
                    protected_area.is_error()) {
                    reply.fail(protected_area.error());
                    return reply.take();
                }

                position = worker_grants
                               ->emplace(
                                   &worker, WorkerGrants { session->make_weak_ptr(), move(grants) })
                               .first;
            }

            auto canonical_key = storage_key->to_string();
            auto key = WebView::Profile::routing_identifier(canonical_key.bytes_as_string_view());
            auto const& path = profile.value();
            auto directory = open_storage_handle(*position->second.grants, WorkerReply::document,
                StringView(path.constData(), path.size()), key.view(),
                operation->bytes_as_string_view(), options);
            if (directory.is_error())
                reply.fail(directory.error());
            else if (*operation == "getPrivateDirectory"sv)
                reply.send(
                    locator_info(*position->second.grants, reply.document, directory.value()));
            else
                reply.send(handle_info(directory.value()));

            return reply.take();
        }

        if (position == worker_grants->end()) {
            reply.fail("NotAllowedError"sv);
            return reply.take();
        }

        auto& grants = *position->second.grants;
        ScopeGuard collect_grants = [&] { grants.collect_consumed_private_grants(); };
        if (!consume_private_operation(grants, reply.document, options)) {
            reply.fail("NotAllowedError"sv);
            return reply.take();
        }

        auto name = operation->bytes_as_string_view();
        if (dispatch_snapshot(reply, grants, *session, name, options))
            return reply.take();
        if (name.starts_with("sync"sv))
            dispatch_sync_operation(reply, grants, name, options, bytes.bytes());
        else
            dispatch_handle_operation(reply, grants, name, options, bytes.bytes());
        return reply.take();
    }

}

void Bridge::Impl::initialize_file_access()
{
    HubFrontend::set_native_drop_capture(
        [this](Ladybird::RemoteView const& remote, QMimeData const& mime,
            bool dropping) -> Optional<Vector<Web::HTML::SelectedFile>> {
            if (!FileAccessGrants::supported() || !mime.hasUrls())
                return {};
            auto view = HubFrontend::canonical_view(remote);
            if (!view.has_value() || !view->has_traversable())
                return {};
            auto const& active = view->traversable().active_document();
            auto page = active.host();
            if (!page || !accessible_origin(*page, active.id()))
                return {};
            auto id = permission_contents(*page, active.id());
            if (!id)
                return {};

            auto& state = windows.at(id);
            if (!state.file_picker
                || (state.kind == State::Kind::ChildView && !state.owner_id.has_value()))
                return {};

            QStringList paths;
            for (auto const& url : mime.urls()) {
                if (url.isLocalFile())
                    paths.append(url.toLocalFile());
            }

            if (!dropping) {
                Vector<Web::HTML::SelectedFile> descriptions;
                if (paths.size() <= static_cast<qsizetype>(FilePicker::max_files)) {
                    for (auto const& path : paths) {
                        QFileInfo info(path);
                        auto name = info.fileName().toUtf8();
                        Web::HTML::SelectedFile item { Utf16String::from_utf8(StringView(
                                                           name.constData(), name.size())),
                            ByteBuffer {} };
                        item.set_drop_ticket({}, info.isDir(), false);
                        descriptions.append(move(item));
                    }
                }

                return descriptions;
            }

            auto& picker = *state.file_picker;
            if (protect_profile(picker.grants(), canonical_profile_path()).is_error())
                return {};
            return picker.capture_drop(active.id(), paths);
        });
    WebView::StorageJar::set_additional_usage_provider(profile_private_usage);
    WebView::WebWorkerClient::set_file_access_provider(
        receive_worker_request, [](auto& worker) { worker_grants->erase(&worker); });
    Bytes::set_file_access_request_receiver([this](
                                                IPC::Stub& stub, Bytes::FileAccessMessage message) {
        auto& client
            = static_cast<WebView::WebContentClient&>(static_cast<WebContentClientStub&>(stub));
        auto* page = client.page(Web::PageId { message.page });
        if (!page || !page->is_open())
            return;

        Reply reply { page, { message.document_namespace, message.document_local },
            message.request };
        auto id = permission_contents(*page, reply.document);
        if (!id || !accessible_origin(*page, reply.document)) {
            reply.fail("SecurityError"sv);
            return;
        }

        auto& state = windows.at(id);
        if (!state.file_picker || !FileAccessGrants::supported()) {
            reply.fail("NotSupportedError"sv);
            return;
        }

        if (!message.metadata.is_object()
            || message.bytes.size() > FileAccessGrants::max_read_size) {
            reply.fail("TypeError"sv);
            return;
        }

        auto const& options = message.metadata.as_object();
        auto operation = options.get_string("operation"sv);
        if (!operation.has_value() || (*operation != "write"sv && !message.bytes.is_empty())) {
            reply.fail("TypeError"sv);
            return;
        }

        if (operation->starts_with_bytes("sync"sv)) {
            reply.fail("NotSupportedError"sv);
            return;
        }

        auto& picker = *state.file_picker;
        auto canonical_profile = canonical_profile_path();
        if (canonical_profile.isEmpty()) {
            reply.fail("InvalidStateError"sv);
            return;
        }

        if (auto protected_area = protect_profile(picker.grants(), canonical_profile);
            protected_area.is_error()) {
            reply.fail(protected_area.error());
            return;
        }

        if (operation->bytes_as_string_view().is_one_of(
                "getPrivateDirectory"sv, "reopenPrivate"sv, "reopenNative"sv)) {
            auto document = page->hosted_document_with_id(reply.document);
            auto const& settings = document->relevant_global_object().relevant_settings_object();
            auto storage_key = WebView::obtain_a_storage_key(settings);
            if (!storage_key.has_value()) {
                reply.fail("SecurityError"sv);
                return;
            }

            auto canonical_key = storage_key->to_string();
            auto key = WebView::Profile::routing_identifier(canonical_key.bytes_as_string_view());
            auto profile
                = session_file_storage->profile_for(page->client().session(), canonical_profile);
            if (profile.is_error()) {
                reply.fail(profile.error());
                return;
            }

            auto const& path = profile.value();
            auto root = open_storage_handle(picker.grants(), reply.document,
                StringView(path.constData(), path.size()), key.view(),
                operation->bytes_as_string_view(), options);
            if (root.is_error())
                reply.fail(root.error());
            else if (*operation == "getPrivateDirectory"sv)
                reply.send(locator_info(picker.grants(), reply.document, root.value()));
            else
                reply.send(handle_info(root.value()));
            return;
        }

        if (*operation == "redeemDrop"sv) {
            auto ticket = options.get_string("token"sv);
            if (!ticket.has_value() || ticket->byte_count() != 36) {
                reply.fail("TypeError"sv);
                return;
            }

            auto reference = picker_reference_profile(*page, reply.document, canonical_profile);
            auto handle = picker.redeem_drop(reply.document, *ticket,
                reference.has_value()
                    ? StringView(reference->path.constData(), reference->path.size())
                    : StringView {},
                reference.has_value() ? Optional<StringView> { reference->origin_key.view() }
                                      : Optional<StringView> {});
            if (handle.is_error()) {
                reply.fail(handle.error());
                return;
            }

            reply.send(handle_info(handle.value()));
            return;
        }

        auto& grants = picker.grants();
        ScopeGuard collect_grants = [&] { grants.collect_consumed_private_grants(); };
        if (!consume_private_operation(grants, reply.document, options)) {
            reply.fail("NotAllowedError"sv);
            return;
        }

        bool creates_child
            = *operation == "child"sv && options.get_bool("create"sv).value_or(false);
        bool directory_mutation = creates_child || *operation == "remove"sv;
        bool write_operation = directory_mutation
            || operation->bytes_as_string_view().is_one_of("beginWrite"sv, "removeNativeEntry"sv);
        if (write_operation || *operation == "requestPermission"sv) {
            auto token = options.get_string("token"sv);
            if (!token.has_value() || token->byte_count() != 36) {
                reply.fail("TypeError"sv);
                return;
            }

            auto writable = write_operation || options.get_bool("writable"sv).value_or(false);
            auto status = permission_snapshot(picker.grants(), reply.document, *token, writable);
            if (status.is_error()) {
                reply.fail(status.error());
                return;
            }

            auto permission = status.value().get_string("permission"sv);
            if (permission != "prompt"sv) {
                if (write_operation)
                    dispatch_handle_operation(reply, picker.grants(), *operation, options, {});
                else
                    reply.send(status.release_value());
                return;
            }

            if (directory_mutation) {
                auto name = options.get_string("name"sv);
                auto kind = options.get_string("kind"sv);
                auto component = name.has_value() ? name->bytes_as_string_view() : StringView {};
                if (component.is_empty() || component.is_one_of("."sv, ".."sv)
                    || component.contains('/') || component.contains('\\')
                    || component.contains('\0')
                    || (creates_child
                        && (!kind.has_value()
                            || !kind->bytes_as_string_view().is_one_of("file"sv, "directory"sv)))) {
                    reply.fail("TypeError"sv);
                    return;
                }
            }

            if (!consume_picker_activation(*page)) {
                reply.fail(write_operation ? "NotAllowedError"sv : "SecurityError"sv);
                return;
            }

            auto document = page->hosted_document_with_id(reply.document);
            auto origin = document->origin().serialize();
            auto name = picker.grants().name(reply.document, *token);
            if (name.is_error()) {
                reply.fail(name.error());
                return;
            }

            auto reference = picker.grants().has_native_reference(reply.document, *token)
                ? picker_reference_profile(*page, reply.document, canonical_profile)
                : Optional<PickerReferenceProfile> {};
            auto can_remember = reference.has_value();
            bool shown = picker.request_permission(qt_string(origin), qt_string(name.value()),
                writable, can_remember,
                [this, reply, token = *token, writable, write_operation, operation = *operation,
                    options = write_operation ? options : JsonObject {},
                    reference = move(reference),
                    picker = QPointer<FilePicker> { &picker }](bool granted, bool remember) {
                    if (!picker || !permission_contents(*reply.page, reply.document)) {
                        reply.fail("AbortError"sv);
                        return;
                    }

                    auto stored = writable
                        ? picker->grants().set_write_permission(reply.document, token, granted)
                        : picker->grants().set_read_permission(reply.document, token, granted);
                    if (stored.is_error()) {
                        reply.fail(stored.error());
                        return;
                    }

                    auto result
                        = permission_snapshot(picker->grants(), reply.document, token, writable);
                    if (result.is_error()) {
                        reply.fail(result.error());
                        return;
                    }

                    if (remember && reference.has_value()) {
                        auto const& path = reference->path;
                        auto persisted = picker->grants().remember_permission(reply.document, token,
                            StringView(path.constData(), path.size()), reference->origin_key.view(),
                            writable);
                        if (persisted.is_error()) {
                            result.value().set("error"sv, file_access_error(persisted.error()));
                            reply.send(result.release_value());
                            return;
                        }
                    }

                    if (write_operation && granted) {
                        dispatch_handle_operation(reply, picker->grants(), operation, options, {},
                            result.release_value());
                        return;
                    }

                    if (write_operation)
                        result.value().set("error"sv, "NotAllowedError"sv);
                    reply.send(result.release_value());
                });
            if (!shown)
                reply.fail("InvalidStateError"sv);
            return;
        }

        if (dispatch_snapshot(reply, picker.grants(), page->client().session(),
                operation->bytes_as_string_view(), options))
            return;

        if (!operation->bytes_as_string_view().is_one_of("open"sv, "directory"sv, "save"sv)) {
            dispatch_handle_operation(reply, state.file_picker->grants(),
                operation->bytes_as_string_view(), options, message.bytes.bytes());
            return;
        }

        FilePicker::Selection selection {};
        if (*operation == "directory"sv) {
            selection.mode = FilePicker::Mode::Directory;
            selection.writable_directory = options.get_bool("writable"sv).value_or(false);
        } else if (*operation == "save"sv) {
            selection.mode = FilePicker::Mode::SaveFile;
            if (auto suggested = options.get_string("suggestedName"sv); suggested.has_value()) {
                if (suggested->byte_count() > 255) {
                    reply.fail("TypeError"sv);
                    return;
                }

                selection.suggested_name = qt_string(*suggested);
            }
        } else if (options.get_bool("multiple"sv).value_or(false)) {
            selection.mode = FilePicker::Mode::OpenFiles;
        }

        auto configured = apply_picker_options(options, selection);
        if (configured.is_error()) {
            reply.fail(configured.error());
            return;
        }

        auto location_id = options.get_string("id"sv);
        if (location_id.has_value()) {
            auto identifier = location_id->bytes_as_string_view();
            if (identifier.length() > 32) {
                reply.fail("TypeError"sv);
                return;
            }

            for (auto character : identifier) {
                if (!is_ascii_alphanumeric(character) && character != '_' && character != '-') {
                    reply.fail("TypeError"sv);
                    return;
                }
            }
        }

        auto origin
            = qt_string(page->hosted_document_with_id(reply.document)->origin().serialize());
        auto picker_id = location_id.has_value() ? qt_string(*location_id) : QString {};
        auto& session = page->client().session();
        if (!picker_id.isEmpty() || selection.initial_directory.isEmpty()) {
            auto remembered = session_file_storage->picker_directory(session, origin, picker_id);
            if (!remembered.isEmpty())
                selection.initial_directory = move(remembered);
        }

        if (!consume_picker_activation(*page)) {
            reply.fail("SecurityError"sv);
            return;
        }

        if (auto start = options.get_string("startHandle"sv); start.has_value()) {
            auto directory = picker.grants().directory_hint(reply.document, *start);
            // A handle to origin-private storage has no native chooser location.
            if (!directory.is_error())
                selection.initial_directory = qt_string(directory.value());
        } else if (auto start = options.get_object("startReference"sv); start.has_value()) {
            auto profile = picker_reference_profile(*page, reply.document, canonical_profile);
            if (profile.has_value()) {
                auto const& path = profile->path;
                auto& grants = picker.grants();
                auto restored = open_storage_handle(grants, reply.document,
                    StringView(path.constData(), path.size()), profile->origin_key.view(),
                    "reopenNative"sv, *start);
                if (!restored.is_error()) {
                    auto const& token = restored.value().token;
                    auto directory = grants.directory_hint(reply.document, token);
                    grants.release(reply.document, token);
                    if (!directory.is_error())
                        selection.initial_directory = qt_string(directory.value());
                }
            }
        }

        // Qt's last-used directory is process-wide, even across separate sessions.
        if (selection.initial_directory.isEmpty()
            || !QFileInfo(selection.initial_directory).isDir())
            selection.initial_directory = QDir::homePath();

        auto started = state.file_picker->request_grants(reply.document, selection,
            [this, reply, origin = move(origin), picker_id = move(picker_id),
                canonical_profile = move(canonical_profile),
                picker = QPointer<FilePicker> { &picker }](
                ErrorOr<Vector<FileAccessGrants::Handle>> result) {
                if (!picker || !permission_contents(*reply.page, reply.document)) {
                    reply.fail("AbortError"sv);
                    return;
                }

                if (result.is_error()) {
                    reply.fail(result.error());
                    return;
                }

                if (result.value().is_empty()) {
                    reply.fail("AbortError"sv);
                    return;
                }

                auto directory
                    = picker->grants().directory_hint(reply.document, result.value().first().token);
                if (!directory.is_error())
                    session_file_storage->remember_picker_directory(reply.page->client().session(),
                        origin, picker_id, qt_string(directory.value()));

                auto reference
                    = picker_reference_profile(*reply.page, reply.document, canonical_profile);
                JsonArray handles;
                for (auto& handle : result.value()) {
                    if (reference.has_value()) {
                        // A full disk or unavailable profile must not invalidate the user's live
                        // selection.
                        auto const& path = reference->path;
                        (void)picker->grants().issue_native_reference(reply.document, handle,
                            StringView(path.constData(), path.size()),
                            reference->origin_key.view());
                    }

                    MUST(handles.append(handle_info(handle)));
                }

                JsonObject metadata;
                metadata.set("handles"sv, move(handles));
                // This success is backed by the native dialog. Renew the browser-side
                // gesture before the helper resolves the picker promise.
                reply.page->give_user_activation();
                reply.send(move(metadata));
            });
        if (started.is_error())
            reply.fail(started.error());
    });
}

void Bridge::Impl::sweep_file_access()
{
    // A worker connection holds the session weakly. Retire its descriptors before deleting
    // the session profile, since Windows may still have files open in that directory.
    std::erase_if(*worker_grants, [](auto const& worker) { return !worker.second.session.ptr(); });
    session_file_storage->sweep();
}

void Bridge::Impl::stop_file_access()
{
    HubFrontend::set_native_drop_capture({});
    WebView::StorageJar::set_additional_usage_provider({});
    WebView::WebWorkerClient::set_file_access_provider({}, {});
    worker_grants->clear();
    for (auto& [id, state] : windows) {
        if (state.file_picker)
            state.file_picker->grants().revoke_all();
    }

    session_file_storage->clear();
    Bytes::set_file_access_request_receiver({});
}

}
