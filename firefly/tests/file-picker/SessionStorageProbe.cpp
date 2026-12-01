/** Verify isolation and retirement using real WebView sessions and browser-owned file grants. */
#include "native/file-access/Grants.h"
#include "native/qt/bridge/SessionFileStorage.h"
#include <LibCore/ImmutableBytes.h>
#ifndef AK_OS_WINDOWS
#include <LibCore/System.h>
#endif
#include <LibWebView/StorageJar.h>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <cstdio>
#include <cstdlib>
#include <errno.h>
#include <filesystem>

namespace {

using Grants = Firefly::FileAccessGrants;
constexpr auto origin = "test-origin"sv;

StringView view(QByteArray const& path)
{
    return { path.constData(), static_cast<size_t>(path.size()) };
}

void require(bool condition, char const* message)
{
    if (!condition) {
        std::fprintf(stderr, "FAIL %s\n", message);
        std::exit(1);
    }
}

}

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    QTemporaryDir profile;
    require(profile.isValid(), "create application profile");
    auto canonical = QFileInfo(profile.path()).canonicalFilePath().toUtf8();
    auto protected_tree = QDir(QString::fromUtf8(canonical)).filePath("ElytraOriginFiles").toUtf8();

    using WebView::BrowsingSession;
    using WebView::IsPrivate;
    Firefly::SessionFileStorage storage;
    auto ordinary = BrowsingSession::create(IsPrivate::No);
    require(MUST(storage.profile_for(*ordinary, canonical)) == canonical
            && !QFileInfo::exists(QString::fromUtf8(protected_tree)),
        "ordinary access preserves the persistent profile and does not create a directory");

    auto next_session = BrowsingSession::create(IsPrivate::Yes);
    require(!storage.existing_profile(*next_session->storage_jar).has_value(),
        "querying usage does not create a private profile");

    Grants::Document page { 1, 1 };
    Grants::Document worker { 2, 1 };
    {
        Grants grants;
        grants.set_private_area(MUST(String::from_utf8(view(protected_tree))));
        auto persistent_profile = MUST(storage.profile_for(*ordinary, canonical));
        auto root = MUST(grants.admit_private(page, view(persistent_profile), origin));
        auto directory
            = MUST(grants.child(page, root.token, "nested"sv, Grants::Kind::Directory, true));
        for (auto create : { false, true }) {
            auto mismatch = grants.child(page, root.token, "nested"sv, Grants::Kind::File, create);
            require(mismatch.is_error() && mismatch.error().code() == EISDIR,
                "opening a directory as a file reports a kind mismatch");
        }

        MUST(grants.remove_private_entry(page, directory.token, false));

        auto file = MUST(grants.child(page, root.token, "alias.txt"sv, Grants::Kind::File, true));
        auto alias = MUST(grants.child(page, root.token, "alias.txt"sv, Grants::Kind::File));
        auto writer = MUST(grants.begin_write(page, file.token, false));
        MUST(grants.write(page, writer, 0, "committed"sv.bytes()));
        MUST(grants.finish_write(page, writer, true));

        auto snapshot = MUST(grants.begin_snapshot(page, alias.token, view(persistent_profile)));
        auto descriptor = MUST(grants.prepare_snapshot(page, snapshot.token));
        require(descriptor && snapshot.version.size == 9,
            "a persistent OPFS alias snapshots the committed version");
        MUST(grants.remove_private_entry(page, file.token, false));
        auto absent_file = grants.remove(page, root.token, "alias.txt"sv, false);
        auto absent_directory = grants.remove(page, root.token, "nested"sv, true);
        require(absent_file.is_error() && absent_file.error().code() == ENOENT
                && absent_directory.is_error() && absent_directory.error().code() == ENOENT,
            "removing an absent entry reports not found with either recursive option");
        auto bytes = MUST(descriptor->read_until_eof());
        require(bytes.bytes() == "committed"sv.bytes(),
            "a persistent OPFS snapshot remains readable after removing its source");

        auto retained_root = MUST(grants.admit_private(worker, view(persistent_profile), origin));
        auto protected_root
            = MUST(grants.admit_private(page, view(persistent_profile), "other-origin"sv));
        auto protected_file = MUST(
            grants.child(page, protected_root.token, "unrelated"sv, Grants::Kind::File, true));
        auto pending = MUST(grants.child(page, root.token, "pending"sv, Grants::Kind::File, true));
        auto lock = MUST(grants.begin_write(page, pending.token, false));
        auto locked = grants.remove_private_entry(worker, retained_root.token, false);
        require(locked.is_error() && locked.error().code() == ENOLCK,
            "resetting a bucket respects active descendant writers");
        MUST(grants.finish_write(page, lock, false));

        MUST(grants.remove_private_entry(page, root.token, false));
        auto new_root = MUST(grants.admit_private(page, view(persistent_profile), origin));
        auto removed = grants.child(page, new_root.token, "pending"sv, Grants::Kind::File);
        require(removed.is_error() && removed.error().code() == ENOENT,
            "getting the origin directory after root removal opens a fresh empty bucket");
        auto stale = grants.remove_private_entry(worker, retained_root.token, false);
        require(stale.is_error() && stale.error().code() == ENOENT,
            "a retained root cannot remove a newer bucket at the same path");
        MUST(grants.remove_private_entry(page, protected_file.token, false));
    }

    {
        Grants grants;
        constexpr auto bucket = "grant-budget"sv;
        auto root = MUST(grants.admit_private(page, view(canonical), bucket));
        auto directory
            = MUST(grants.child(page, root.token, "nested"sv, Grants::Kind::Directory, true));
        auto file
            = MUST(grants.child(page, directory.token, "file.txt"sv, Grants::Kind::File, true));
        for (size_t used = 3; used + 1 < Grants::max_grants; ++used)
            (void)MUST(grants.child(page, root.token, "nested"sv, Grants::Kind::Directory));

        auto invalid = grants.reopen_private(
            worker, view(canonical), bucket, { "nested/.."_string }, Grants::Kind::Directory);
        require(invalid.is_error() && invalid.error().code() == EINVAL,
            "a serialized locator refuses a non-component name without taking a grant");
        auto restored = grants.reopen_private(worker, view(canonical), bucket,
            { "nested"_string, "file.txt"_string }, Grants::Kind::File);
        require(!restored.is_error(), "restoring a nested handle uses only the last grant slot");
        auto denied = grants.reopen_private(
            worker, view(canonical), bucket, { "nested"_string }, Grants::Kind::Directory);
        require(denied.is_error() && denied.error().code() == ENOSPC,
            "the provider still enforces the full grant limit");
        auto writer = MUST(grants.begin_write(worker, restored.value().token, false));
        MUST(grants.write(worker, writer, 0, "restored"sv.bytes()));
        MUST(grants.finish_write(worker, writer, true));
        auto bytes = MUST(grants.read(page, file.token, 0, 32));
        require(bytes.bytes() == "restored"sv.bytes(),
            "a restored handle at the grant limit retains write access");
    }

    {
        Grants grants;
        auto root = MUST(grants.admit_private(worker, view(canonical), "worker-lease-lifetime"sv));
        auto target
            = MUST(grants.child(worker, root.token, "writer.txt"sv, Grants::Kind::File, true));
        auto source
            = MUST(grants.child(worker, root.token, "reader.txt"sv, Grants::Kind::File, true));
        auto snapshot_source
            = MUST(grants.child(worker, root.token, "snapshot.txt"sv, Grants::Kind::File, true));

        auto writer = MUST(grants.begin_write(worker, target.token, false));
        auto sync = MUST(grants.begin_sync(worker, source.token, false, false));
        auto snapshot = MUST(grants.begin_snapshot(worker, snapshot_source.token, view(canonical)));
        auto cursor = MUST(grants.begin_iteration(worker, root.token));
        for (auto const* grant : { &target, &source, &snapshot_source, &root }) {
            require(grants.consume_private_grant(worker, grant->token)
                    && !grants.consume_private_grant(worker, grant->token),
                "an origin-private backing grant is consumed exactly once");
        }

        for (size_t i = 0; i < Grants::max_grants + 4; ++i) {
            auto transient = MUST(grants.reopen_private(
                worker, view(canonical), "worker-lease-lifetime"sv, {}, Grants::Kind::Directory));
            require(grants.consume_private_grant(worker, transient.token),
                "each new transient grant can be consumed");
            grants.collect_consumed_private_grants();
            require(grants.begin_iteration(worker, transient.token).is_error(),
                "an idle consumed grant no longer exposes its descriptor");
        }

        MUST(grants.write(worker, writer, 0, "leased"sv.bytes()));
        MUST(grants.finish_write(worker, writer, true));
        require(MUST(grants.sync_size(worker, sync)) == 0,
            "a live sync handle survives collection of idle grants");
        grants.close_sync(worker, sync);
        auto completed_snapshot = MUST(grants.prepare_snapshot(worker, snapshot.token));
        require(completed_snapshot.ptr() != nullptr, "a live snapshot keeps its backing grant");
        require(MUST(grants.next_entries(worker, cursor, 4)).entries.size() == 3,
            "a live cursor survives collection of idle grants");
        grants.close_iteration(worker, cursor);

        grants.collect_consumed_private_grants();
        require(grants.begin_iteration(worker, root.token).is_error()
                && grants.read(worker, target.token, 0, 3).is_error()
                && grants.read(worker, source.token, 0, 3).is_error()
                && grants.read(worker, snapshot_source.token, 0, 3).is_error(),
            "a consumed grant is reclaimed after its last operation ends");
    }

    QByteArray first_profile;
    {
        auto session = BrowsingSession::create(IsPrivate::Yes);
        first_profile = MUST(storage.profile_for(*session, canonical));
        require(MUST(storage.profile_for(*session, canonical)) == first_profile
                && storage.existing_profile(*session->storage_jar) == first_profile,
            "page and worker use the same ephemeral profile and usage lookup");

        auto next_path = MUST(storage.profile_for(*next_session, canonical));
        require(next_path != first_profile, "each private session uses a separate profile");
        storage.remember_picker_directory(*session, "https://example.test", "", "default");
        storage.remember_picker_directory(*session, "https://example.test", "project", "selected");
        require(storage.picker_directory(*session, "https://example.test", "") == "default"
                && storage.picker_directory(*session, "https://example.test", "project")
                    == "selected"
                && storage.picker_directory(*session, "https://other.test", "project").isEmpty()
                && storage.picker_directory(*next_session, "https://example.test", "project")
                    .isEmpty()
                && storage.picker_directory(*ordinary, "https://example.test", "project").isEmpty(),
            "picker history is scoped to the session, origin and picker ID");

        for (int i = 0; i < 15; ++i)
            storage.remember_picker_directory(
                *session, "https://example.test", QString::number(i), "another");
        require(storage.picker_directory(*session, "https://example.test", "").isEmpty()
                && storage.picker_directory(*session, "https://example.test", "project")
                    == "selected",
            "picker history retains sixteen recently used IDs per origin");

        Grants page_grants;
        Grants worker_grants;
        page_grants.set_private_area(MUST(String::from_utf8(view(protected_tree))));
        require(page_grants.admit(page, view(first_profile), Grants::Kind::Directory).is_error(),
            "native pickers cannot grant access to temporary profiles");

        auto save_path = QDir(QString::fromUtf8(canonical)).filePath("native-save.txt").toUtf8();
        auto save_handle = MUST(page_grants.admit_save(page, view(save_path)));
        auto other_native = MUST(worker_grants.admit_save(worker, view(save_path)));
        auto read_only = MUST(worker_grants.admit(worker, view(save_path), Grants::Kind::File));
        auto empty_version = MUST(worker_grants.file_version(worker, read_only.token)).fingerprint;
        auto external_writer = MUST(
            page_grants.begin_write(page, save_handle.token, false, Grants::WriterLock::Exclusive));
        auto other_shared = worker_grants.begin_write(worker, other_native.token, false);
        require(other_shared.is_error() && other_shared.error().code() == ENOLCK,
            "a native exclusive writer blocks a shared stream in another provider");
        MUST(page_grants.finish_write(page, external_writer, false));

        auto shared_native = MUST(worker_grants.begin_write(worker, other_native.token, false));
        auto other_exclusive = page_grants.begin_write(
            page, save_handle.token, false, Grants::WriterLock::Exclusive);
        require(other_exclusive.is_error() && other_exclusive.error().code() == ENOLCK,
            "a native shared writer blocks an exclusive stream in another provider");
        MUST(worker_grants.finish_write(worker, shared_native, false));

        external_writer = MUST(
            page_grants.begin_write(page, save_handle.token, false, Grants::WriterLock::Exclusive));
        MUST(page_grants.write(page, external_writer, 0, "native bytes"sv.bytes()));
        MUST(page_grants.finish_write(page, external_writer, true));
        auto saved_contents = MUST(page_grants.read(page, save_handle.token, 0, 32));
        require(saved_contents.bytes() == "native bytes"sv.bytes(),
            "a native exclusive writer commits after the competing stream is closed");
        auto other_contents = MUST(worker_grants.read(worker, other_native.token, 0, 32));
        require(other_contents.bytes() == "native bytes"sv.bytes(),
            "another writable grant continues to see the file after atomic save");
        auto published_version
            = MUST(worker_grants.file_version(worker, read_only.token)).fingerprint;
        require(published_version != empty_version,
            "a read-only grant reports the current published file version");
        require(worker_grants.begin_write(worker, read_only.token, false).is_error(),
            "sharing a saved file does not grant write permission");
        auto sibling_native = MUST(worker_grants.admit_save(worker, view(save_path)));
        auto first_stage = MUST(
            page_grants.begin_write(page, save_handle.token, false, Grants::WriterLock::Siloed));
        auto second_stage = MUST(worker_grants.begin_write(
            worker, sibling_native.token, false, Grants::WriterLock::Siloed));
        MUST(page_grants.write(page, first_stage, 0, "last close"sv.bytes()));
        MUST(worker_grants.write(worker, second_stage, 0, "first close"sv.bytes()));
        MUST(worker_grants.finish_write(worker, second_stage, true));
        auto intermediate = MUST(worker_grants.read(worker, sibling_native.token, 0, 32));
        require(intermediate.bytes() == "first close"sv.bytes(),
            "a siloed close publishes its own swap file immediately");
        auto during_sibling = worker_grants.begin_write(
            worker, sibling_native.token, false, Grants::WriterLock::Exclusive);
        require(during_sibling.is_error() && during_sibling.error().code() == ENOLCK,
            "a pending siloed writer keeps the native replacement locked");
        MUST(page_grants.finish_write(page, first_stage, true));
        auto completed = MUST(page_grants.read(page, save_handle.token, 0, 32));
        require(completed.bytes() == "last close"sv.bytes(),
            "siloed native writers publish in close order across providers");

        auto pending = MUST(
            page_grants.begin_write(page, save_handle.token, false, Grants::WriterLock::Siloed));
        MUST(page_grants.write(page, pending, 0, "staged data"sv.bytes()));
        QFile external_file(QString::fromUtf8(save_path));
        require(external_file.open(QIODevice::WriteOnly | QIODevice::Truncate)
                && external_file.write("outside") == 7,
            "simulate another application changing the native save destination");
        external_file.close();
        require(page_grants.finish_write(page, pending, true).is_error(),
            "a siloed writer cannot overwrite an unrelated external change");
        auto outside = MUST(page_grants.read(page, save_handle.token, 0, 32));
        require(outside.bytes() == "outside"sv.bytes(), "the external edit stays on disk");
        auto read_only_contents = MUST(worker_grants.read(worker, read_only.token, 0, 32));
        require(read_only_contents.bytes() == "outside"sv.bytes(),
            "a read-only grant follows published bytes and sees in-place edits");
        auto displaced = QDir(QString::fromUtf8(canonical)).filePath("displaced.txt");
        require(external_file.rename(displaced), "move the selected native file away");
        QFile replacement(QString::fromUtf8(save_path));
        require(replacement.open(QIODevice::WriteOnly) && replacement.write("different") == 9,
            "place a different file at the old location");
        replacement.close();

        auto new_grant = MUST(page_grants.admit(page, view(save_path), Grants::Kind::File));
        auto new_contents = MUST(page_grants.read(page, new_grant.token, 0, 32));
        read_only_contents = MUST(worker_grants.read(worker, read_only.token, 0, 32));
        require(new_contents.bytes() == "different"sv.bytes()
                && read_only_contents.bytes() == "outside"sv.bytes(),
            "an external replacement keeps separate file authorities at the same path");
        require(page_grants.begin_write(page, save_handle.token, false).is_error(),
            "an older save grant cannot write through an external replacement");
        page_grants.release(page, new_grant.token);
        worker_grants.release(worker, read_only.token);
        worker_grants.release(worker, sibling_native.token);
        page_grants.release(page, save_handle.token);
        worker_grants.release(worker, other_native.token);

        QDir fixture_directory(QString::fromUtf8(canonical));
        require(fixture_directory.mkdir("native-origin")
                && fixture_directory.mkdir("native-destination"),
            "create two native directories for the move fixture");
        auto move_destination_dir = fixture_directory.filePath("native-destination").toUtf8();
        auto move_source_path = fixture_directory.filePath("native-origin/file.txt").toUtf8();
        auto native_move = MUST(page_grants.admit_save(page, view(move_source_path)));
        auto native_move_alias
            = MUST(worker_grants.admit(worker, view(move_source_path), Grants::Kind::File));
        auto directory_read_only
            = MUST(page_grants.admit(page, view(move_destination_dir), Grants::Kind::Directory));
        require(page_grants.move_native_entry(page, native_move.token, {}, "renamed.txt"_string)
                    .is_error(),
            "a file grant alone cannot rename a native file into another name");
        require(
            page_grants.move_native_entry(page, native_move.token, directory_read_only.token, {})
                .is_error(),
            "a read-only directory grant cannot receive a native move");

        auto move_destination = MUST(
            page_grants.admit(page, view(move_destination_dir), Grants::Kind::Directory, true));
        MUST(page_grants.issue_native_reference(
            page, move_destination, view(first_profile), origin));
        MUST(page_grants.remember_permission(
            page, move_destination.token, view(first_profile), origin, false));
        auto native_move_writer = MUST(page_grants.begin_write(page, native_move.token, false));
        MUST(page_grants.write(page, native_move_writer, 0, "native move"sv.bytes()));
        auto locked_source
            = page_grants.move_native_entry(page, native_move.token, move_destination.token, {});
        require(locked_source.is_error() && locked_source.error().code() == ENOLCK,
            "a native move respects the source writer lock");
        MUST(page_grants.finish_write(page, native_move_writer, true));

        auto target_file = MUST(page_grants.child(
            page, move_destination.token, "file.txt"sv, Grants::Kind::File, true));
        auto target_writer = MUST(page_grants.begin_write(page, target_file.token, false));
        auto locked_target
            = page_grants.move_native_entry(page, native_move.token, move_destination.token, {});
        require(locked_target.is_error() && locked_target.error().code() == ENOLCK,
            "a native move respects the destination writer lock");
        MUST(page_grants.finish_write(page, target_writer, false));

        auto moved_native = MUST(
            page_grants.move_native_entry(page, native_move.token, move_destination.token, {}));
        require(moved_native.name == "file.txt"sv
                && moved_native.native_reference->components.size() == 1
                && moved_native.native_reference->ticket
                    == move_destination.native_reference->ticket,
            "a moved native handle serializes within the granted destination");
        require(!QFileInfo::exists(QString::fromUtf8(move_source_path)),
            "a native move clears the old path");
        auto renamed_native
            = MUST(page_grants.move_native_entry(page, native_move.token, {}, "final.txt"_string));
        require(renamed_native.name == "final.txt"sv
                && renamed_native.native_reference->components.last() == "final.txt"sv,
            "a native file can be renamed in a writable parent");
        auto reopened_native = MUST(worker_grants.reopen_native(worker, view(first_profile), origin,
            *renamed_native.native_reference, Grants::Kind::File));
        auto moved_native_bytes = MUST(worker_grants.read(worker, reopened_native.token, 0, 32));
        require(moved_native_bytes.bytes() == "native move"sv.bytes(),
            "serialization can reopen the moved native file");

        auto writer_after_native_move
            = MUST(page_grants.begin_write(page, native_move.token, false));
        MUST(
            page_grants.write(page, writer_after_native_move, 0, "saved in destination"sv.bytes()));
        MUST(page_grants.finish_write(page, writer_after_native_move, true));
        auto native_alias_bytes = MUST(worker_grants.read(worker, native_move_alias.token, 0, 32));
        require(native_alias_bytes.bytes() == "native move"sv.bytes(),
            "a source alias does not follow later replacements in an ungranted destination");

        auto tree_path = fixture_directory.filePath("native-origin/tree").toUtf8();
        require(
            fixture_directory.mkdir("native-origin/tree"), "create picker-granted directory tree");
        auto native_tree
            = MUST(page_grants.admit(page, view(tree_path), Grants::Kind::Directory, true));
        auto native_branch = MUST(
            page_grants.child(page, native_tree.token, "nested"sv, Grants::Kind::Directory, true));
        auto native_leaf = MUST(
            page_grants.child(page, native_branch.token, "leaf.txt"sv, Grants::Kind::File, true));

        auto tree_writer = MUST(page_grants.begin_write(page, native_leaf.token, false));
        MUST(page_grants.write(page, tree_writer, 0, "native subtree"sv.bytes()));
        auto tree_locked
            = page_grants.move_native_entry(page, native_tree.token, move_destination.token, {});
        require(tree_locked.is_error() && tree_locked.error().code() == ENOLCK,
            "a picker-granted directory move refuses a staged descendant");
        MUST(page_grants.finish_write(page, tree_writer, true));

        auto tree_read_only
            = page_grants.move_native_entry(page, native_tree.token, directory_read_only.token, {});
        require(tree_read_only.is_error(), "directory moves require a destination write grant");
        auto into_native_descendant
            = page_grants.move_native_entry(page, native_tree.token, native_branch.token, {});
        require(into_native_descendant.is_error() && into_native_descendant.error().code() == EXDEV,
            "a picker-granted directory cannot move into its own descendants");

        auto occupied_native = MUST(page_grants.child(
            page, move_destination.token, "occupied"sv, Grants::Kind::Directory, true));
        auto occupied_move = page_grants.move_native_entry(
            page, native_tree.token, move_destination.token, "occupied"_string);
        require(occupied_move.is_error() && occupied_move.error().code() == EEXIST,
            "a picker-granted directory move cannot replace an existing directory");

        QTemporaryDir separate_destination;
        require(separate_destination.isValid(), "create a destination outside the profile tree");
        auto separate_path = QFileInfo(separate_destination.path()).canonicalFilePath().toUtf8();
        auto separate
            = MUST(page_grants.admit(page, view(separate_path), Grants::Kind::Directory, true));
        auto includes_private_area
            = MUST(page_grants.admit(page, view(canonical), Grants::Kind::Directory, true));
        auto profile_move = page_grants.move_native_entry(
            page, includes_private_area.token, separate.token, "profile"_string);
        require(profile_move.is_error() && profile_move.error().code() == EACCES,
            "a containing directory cannot move protected profile data");
        require(QFileInfo::exists(QString::fromUtf8(protected_tree)),
            "refusing a protected directory move leaves profile data in place");

        auto relocated_tree = MUST(page_grants.move_native_entry(
            page, native_tree.token, move_destination.token, "relocated"_string));
        require(relocated_tree.kind == Grants::Kind::Directory
                && relocated_tree.name == "relocated"sv
                && relocated_tree.native_reference->components.last() == "relocated"sv
                && !QFileInfo::exists(QString::fromUtf8(tree_path)),
            "a moved directory updates its native reference without keeping the old path");
        auto reopened_tree = MUST(worker_grants.reopen_native(worker, view(first_profile), origin,
            *relocated_tree.native_reference, Grants::Kind::Directory));
        auto reopened_branch = MUST(
            worker_grants.child(worker, reopened_tree.token, "nested"sv, Grants::Kind::Directory));
        auto reopened_leaf = MUST(
            worker_grants.child(worker, reopened_branch.token, "leaf.txt"sv, Grants::Kind::File));
        auto reopened_leaf_bytes = MUST(worker_grants.read(worker, reopened_leaf.token, 0, 32));
        require(reopened_leaf_bytes.bytes() == "native subtree"sv.bytes(),
            "a restored moved directory resolves the original descendants");
        for (auto const* grant : { &native_tree, &native_branch, &native_leaf, &occupied_native,
                 &separate, &includes_private_area })
            page_grants.release(page, grant->token);
        for (auto const* grant : { &reopened_tree, &reopened_branch, &reopened_leaf })
            worker_grants.release(worker, grant->token);

        auto delete_tree = MUST(page_grants.child(
            page, move_destination.token, "delete-tree"sv, Grants::Kind::Directory, true));
        auto delete_file = MUST(
            page_grants.child(page, delete_tree.token, "remove.txt"sv, Grants::Kind::File, true));
        auto sibling_file = MUST(
            page_grants.child(page, delete_tree.token, "keep.txt"sv, Grants::Kind::File, true));
        auto delete_path
            = fixture_directory.filePath("native-destination/delete-tree/remove.txt").toUtf8();
        auto delete_alias
            = MUST(worker_grants.admit(worker, view(delete_path), Grants::Kind::File));
        require(worker_grants.remove_native_entry(worker, delete_alias.token, false).is_error(),
            "a read-only picker grant cannot remove a native file");
        require(page_grants.remove_native_entry(worker, delete_file.token, false).is_error(),
            "another document cannot remove a native grant by token");

        auto delete_writer = MUST(page_grants.begin_write(page, delete_file.token, false));
        auto locked_file_remove = page_grants.remove_native_entry(page, delete_file.token, false);
        require(locked_file_remove.is_error() && locked_file_remove.error().code() == ENOLCK,
            "a native file handle cannot remove a live writer's destination");
        auto locked_tree_remove = page_grants.remove_native_entry(page, delete_tree.token, true);
        require(locked_tree_remove.is_error() && locked_tree_remove.error().code() == ENOLCK
                && !page_grants.read(page, sibling_file.token, 0, 1).is_error(),
            "a recursive native remove checks locks before deleting any siblings");
        MUST(page_grants.finish_write(page, delete_writer, false));

        MUST(page_grants.remove_native_entry(page, delete_file.token, false));
        auto missing_file = worker_grants.read(worker, delete_alias.token, 0, 1);
        require(missing_file.is_error() && missing_file.error().code() == ENOENT
                && !QFileInfo::exists(QString::fromUtf8(delete_path))
                && !page_grants.read(page, sibling_file.token, 0, 1).is_error(),
            "removing a native file retires its aliases and leaves neighboring entries alone");

        auto nonrecursive = page_grants.remove_native_entry(page, delete_tree.token, false);
        require(nonrecursive.is_error() && nonrecursive.error().code() == ENOTEMPTY,
            "removing a populated native directory requires recursive mode");
        MUST(page_grants.remove_native_entry(page, delete_tree.token, true));
        auto missing_child = page_grants.read(page, sibling_file.token, 0, 1);
        require(missing_child.is_error() && missing_child.error().code() == ENOENT,
            "removing a native directory retires its descendants' file grants");

        auto named_tree = MUST(page_grants.child(
            page, move_destination.token, "named-remove"sv, Grants::Kind::Directory, true));
        auto named_file = MUST(
            page_grants.child(page, named_tree.token, "locked.txt"sv, Grants::Kind::File, true));
        auto named_neighbor = MUST(
            page_grants.child(page, named_tree.token, "neighbor.txt"sv, Grants::Kind::File, true));
        auto named_writer = MUST(page_grants.begin_write(page, named_file.token, false));
        auto locked_named = page_grants.remove(page, named_tree.token, "locked.txt"sv, false);
        require(locked_named.is_error() && locked_named.error().code() == ENOLCK,
            "named removal respects a writer on a native file");
        auto locked_named_tree
            = page_grants.remove(page, move_destination.token, "named-remove"sv, true);
        require(locked_named_tree.is_error() && locked_named_tree.error().code() == ENOLCK
                && QFileInfo::exists(
                    fixture_directory.filePath("native-destination/named-remove/neighbor.txt")),
            "named recursive native removal checks locks before unlinking siblings");
        MUST(page_grants.finish_write(page, named_writer, false));
        MUST(page_grants.remove(page, named_tree.token, "locked.txt"sv, false));
        auto removed_named = page_grants.read(page, named_file.token, 0, 1);
        require(removed_named.is_error() && removed_named.error().code() == ENOENT,
            "named native removal retires an outstanding file grant");
        auto named_neighbor_path
            = fixture_directory.filePath("native-destination/named-remove/neighbor.txt");
        auto linked_neighbor_path
            = fixture_directory.filePath("native-destination/named-remove/hard-link.txt");
        std::error_code link_error;
        std::filesystem::create_hard_link(named_neighbor_path.toStdU16String(),
            linked_neighbor_path.toStdU16String(), link_error);
        require(!link_error, "create a second link to the same file within the picked tree");
        auto moved_out = MUST(
            page_grants.child(page, named_tree.token, "move-out.txt"sv, Grants::Kind::File, true));
        auto moved_out_path
            = fixture_directory.filePath("native-destination/named-remove/move-out.txt").toUtf8();
        auto retained_alias
            = MUST(worker_grants.admit(worker, view(moved_out_path), Grants::Kind::File));
        MUST(page_grants.move_native_entry(page, moved_out.token, move_destination.token, {}));
        MUST(page_grants.remove(page, move_destination.token, "named-remove"sv, true));
        require(!worker_grants.read(worker, retained_alias.token, 0, 1).is_error(),
            "a file moved out of a removed subtree retains its existing read grant");
        worker_grants.release(worker, retained_alias.token);
        require(!QFileInfo::exists(linked_neighbor_path),
            "recursive removal can remove multiple links to the same file");
        auto removed_named_neighbor = page_grants.read(page, named_neighbor.token, 0, 1);
        require(
            removed_named_neighbor.is_error() && removed_named_neighbor.error().code() == ENOENT,
            "named native subtree removal retires descendant file grants");

        auto copy_file = MUST(page_grants.child(
            page, move_destination.token, "prepare-large.txt"sv, Grants::Kind::File, true));
        constexpr u64 tail_offset = 17 * 1024 * 1024;
        constexpr u64 copy_size = tail_offset + 2 * 1024 * 1024 + 4;
        auto initial_writer = MUST(page_grants.begin_write(page, copy_file.token, false));
        MUST(page_grants.write(page, initial_writer, tail_offset, "tail"sv.bytes()));
        MUST(page_grants.truncate(page, initial_writer, copy_size));
        MUST(page_grants.finish_write(page, initial_writer, true));
#ifndef AK_OS_WINDOWS
        auto source_path
            = fixture_directory.filePath("native-destination/prepare-large.txt").toUtf8();
        constexpr u64 half_logical_blocks = copy_size / 512 / 2;
        auto initial_blocks = MUST(Core::System::stat(view(source_path))).st_blocks;
        bool sparse_source = static_cast<u64>(initial_blocks) < half_logical_blocks;
#endif

        auto preparation = MUST(
            page_grants.start_write(page, copy_file.token, true, Grants::WriterLock::Siloed));
        require(page_grants.prepare_write(worker, preparation).is_error(),
            "another document cannot prepare a writable stage");
        require(!MUST(page_grants.prepare_write(page, preparation)),
            "a large original needs more than one bounded preparation step");
        auto early_write = page_grants.write(page, preparation, 0, "early"sv.bytes());
        require(early_write.is_error() && early_write.error().code() == EBUSY,
            "a stream cannot write before its original bytes are copied");

        size_t steps = 1;
        while (!MUST(page_grants.prepare_write(page, preparation)))
            ++steps;
        require(steps == 19, "each preparation step copies at most one MiB");
        MUST(page_grants.write(page, preparation, 0, "head"sv.bytes()));
        MUST(page_grants.finish_write(page, preparation, true));
        auto copied_head = MUST(page_grants.read(page, copy_file.token, 0, 4));
        auto copied_tail = MUST(page_grants.read(page, copy_file.token, tail_offset, 4));
        require(copied_head.bytes() == "head"sv.bytes() && copied_tail.bytes() == "tail"sv.bytes(),
            "keepExistingData retains bytes beyond the former native copy limit");

        auto copied_end = MUST(page_grants.read(page, copy_file.token, copy_size - 4, 5));
        require(copied_end.bytes() == "\0\0\0\0"sv.bytes(),
            "keepExistingData retains the trailing zero range and logical end of file");
#ifndef AK_OS_WINDOWS
        auto copied_blocks = MUST(Core::System::stat(view(source_path))).st_blocks;
        if (sparse_source)
            require(static_cast<u64>(copied_blocks) < half_logical_blocks,
                "large zero-filled ranges do not allocate writable stage blocks");
#endif

        auto copy_snapshot = MUST(page_grants.begin_snapshot(
            page, copy_file.token, view(first_profile), Grants::SnapshotMode::Copy));
        require(copy_snapshot.name == "prepare-large.txt"sv
                && copy_snapshot.version.size == copy_size
                && page_grants.prepare_snapshot(worker, copy_snapshot.token).is_error(),
            "a snapshot exposes metadata and its token belongs to the requesting document");
        OwnPtr<Core::File> snapshot_file;
        size_t snapshot_steps = 0;
        do {
            snapshot_file = MUST(page_grants.prepare_snapshot(page, copy_snapshot.token));
            ++snapshot_steps;
        } while (!snapshot_file);
        require(snapshot_steps == 20 && snapshot_file->write_some("x"sv.bytes()).is_error(),
            "a large snapshot completes in bounded steps and returns a read-only descriptor");
#ifndef AK_OS_WINDOWS
        auto snapshot_stat = MUST(Core::System::fstat(snapshot_file->fd()));
        require(static_cast<u64>(snapshot_stat.st_size) == copy_size,
            "a trailing zero range extends the snapshot to its full logical size");
        if (sparse_source)
            require(static_cast<u64>(snapshot_stat.st_blocks) < half_logical_blocks,
                "large zero-filled ranges do not allocate snapshot blocks");
#endif
        auto immutable_snapshot = MUST(Core::ImmutableBytes::map_from_fd_range_and_close(
            snapshot_file->leak_fd(), "file access snapshot fixture"sv, 0,
            static_cast<size_t>(copy_snapshot.version.size)));

        auto preferred
            = MUST(page_grants.begin_snapshot(page, copy_file.token, view(first_profile)));
        OwnPtr<Core::File> preferred_file;
        size_t preferred_steps = 0;
        do {
            preferred_file = MUST(page_grants.prepare_snapshot(page, preferred.token));
            ++preferred_steps;
        } while (!preferred_file);
        require(preferred_steps == (preferred.cloned ? 1u : snapshot_steps)
                && preferred_file->write_some("x"sv.bytes()).is_error(),
            "a preferred snapshot clones or uses the same bounded read-only fallback");
        auto preferred_bytes
            = MUST(Core::ImmutableBytes::map_from_fd_range_and_close(preferred_file->leak_fd(),
                "preferred snapshot fixture"sv, 0, static_cast<size_t>(preferred.version.size)));
        QFile in_place(fixture_directory.filePath("native-destination/prepare-large.txt"));
        require(in_place.open(QIODevice::ReadWrite) && in_place.seek(6)
                && in_place.write("changed", 7) == 7 && in_place.flush(),
            "change the original inode after snapshot completion");
        in_place.close();
        auto changed_bytes = MUST(page_grants.read(page, copy_file.token, 6, 7));
        require(preferred_bytes.bytes().slice(0, 4) == "head"sv.bytes()
                && preferred_bytes.bytes().slice(tail_offset, 4) == "tail"sv.bytes()
                && preferred_bytes.bytes().slice(6, 7) == "\0\0\0\0\0\0\0"sv.bytes()
                && changed_bytes.bytes() == "changed"sv.bytes(),
            "the preferred snapshot remains independent of in-place changes");
        std::puts(preferred.cloned ? "PASS preferred native file snapshot via copy-on-write clone"
                                   : "PASS preferred native file snapshot via bounded fallback");

        auto pending_snapshot = MUST(page_grants.begin_snapshot(
            page, copy_file.token, view(first_profile), Grants::SnapshotMode::Copy));
        require(!MUST(page_grants.prepare_snapshot(page, pending_snapshot.token)),
            "capture starts before the selected file changes");
        auto cancelled = MUST(page_grants.begin_snapshot(
            page, copy_file.token, view(first_profile), Grants::SnapshotMode::Copy));
        page_grants.close_snapshot(worker, cancelled.token);
        require(!MUST(page_grants.prepare_snapshot(page, cancelled.token)),
            "a different document cannot cancel the owner's snapshot");
        page_grants.close_snapshot(page, cancelled.token);
        require(page_grants.prepare_snapshot(page, cancelled.token).is_error(),
            "cancelling retires both backing descriptors");

        auto changing = MUST(
            page_grants.start_write(page, copy_file.token, true, Grants::WriterLock::Siloed));
        require(!MUST(page_grants.prepare_write(page, changing)), "start copying the old version");
        auto newer = MUST(
            page_grants.begin_write(page, copy_file.token, false, Grants::WriterLock::Siloed));
        MUST(page_grants.write(page, newer, 0, "new"sv.bytes()));
        MUST(page_grants.finish_write(page, newer, true));
        auto stale_copy = page_grants.prepare_write(page, changing);
        auto newer_bytes = MUST(page_grants.read(page, copy_file.token, 0, 4));
        require(stale_copy.is_error() && stale_copy.error().code() == EAGAIN
                && page_grants.finish_write(page, changing, true).is_error()
                && newer_bytes.bytes() == "new"sv.bytes(),
            "preparation drops its stage when a sibling publishes a different source");
        auto changed_snapshot = page_grants.prepare_snapshot(page, pending_snapshot.token);
        require(changed_snapshot.is_error() && changed_snapshot.error().code() == EAGAIN
                && page_grants.prepare_snapshot(page, pending_snapshot.token).is_error(),
            "a source replacement retires the incomplete snapshot");
        require(immutable_snapshot.is_file_backed()
                && immutable_snapshot.bytes().slice(0, 4) == "head"sv.bytes()
                && immutable_snapshot.bytes().slice(tail_offset, 4) == "tail"sv.bytes()
                && immutable_snapshot.bytes().slice(copy_size - 4, 4) == "\0\0\0\0"sv.bytes(),
            "a completed file-backed snapshot survives a replacement at the selected path");
        MUST(page_grants.remove(page, move_destination.token, "prepare-large.txt"sv, false));
        page_grants.release(page, copy_file.token);

        auto old_native_path
            = fixture_directory.filePath("native-destination/stale-unlink.txt").toUtf8();
        auto old_native_grant = MUST(page_grants.admit_save(page, view(old_native_path)));
        QFile displaced_native(QString::fromUtf8(old_native_path));
        require(displaced_native.rename(
                    fixture_directory.filePath("native-destination/displaced-unlink.txt")),
            "move the selected file away before testing replacement removal");
        QFile replacement_native(QString::fromUtf8(old_native_path));
        require(replacement_native.open(QIODevice::WriteOnly)
                && replacement_native.write("replacement") == 11,
            "create a different file at the old selected path");
        replacement_native.close();
        auto refused_old = page_grants.remove_native_entry(page, old_native_grant.token, false);
        require(refused_old.is_error() && refused_old.error().code() == ENOENT
                && QFileInfo::exists(QString::fromUtf8(old_native_path)),
            "a stale selected handle cannot delete an unrelated replacement");

        auto protected_root
            = MUST(page_grants.admit(page, view(canonical), Grants::Kind::Directory, true));
        auto protected_remove = page_grants.remove_native_entry(page, protected_root.token, true);
        require(protected_remove.is_error() && protected_remove.error().code() == EACCES
                && QFileInfo::exists(QString::fromUtf8(protected_tree))
                && QFileInfo::exists(QString::fromUtf8(old_native_path)),
            "recursive removal refuses protected profile data before mutating neighboring files");

        auto root = MUST(page_grants.admit_private(page, view(first_profile), origin));
        auto file
            = MUST(page_grants.child(page, root.token, "private.txt"sv, Grants::Kind::File, true));
        auto writer = MUST(page_grants.begin_write(page, file.token, false));
        MUST(page_grants.write(page, writer, 0, "session bytes"sv.bytes()));
        MUST(page_grants.finish_write(page, writer, true));
        auto copied = MUST(worker_grants.reopen_private(
            worker, view(first_profile), origin, { "private.txt"_string }, Grants::Kind::File));
        auto contents = MUST(worker_grants.read(worker, copied.token, 0, 32));
        require(contents.bytes() == "session bytes"sv.bytes(),
            "private OPFS handles reopen within the session");
        require(MUST(Grants::private_usage(view(first_profile), origin)) == 13
                && MUST(Grants::private_usage(view(next_path), origin)) == 0
                && MUST(Grants::private_usage(view(canonical), origin)) == 0,
            "private filesystem bytes count only in the owning storage jar");

        auto exclusive
            = MUST(page_grants.begin_write(page, file.token, false, Grants::WriterLock::Exclusive));
        auto same_handle_write = page_grants.begin_write(page, file.token, false);
        require(same_handle_write.is_error() && same_handle_write.error().code() == ENOLCK,
            "an exclusive writer rejects a second stream from the same handle");
        auto copied_handle_write = worker_grants.begin_write(worker, copied.token, false);
        require(copied_handle_write.is_error() && copied_handle_write.error().code() == ENOLCK,
            "an exclusive writer rejects a shared stream from a different owner");
        auto copied_handle_read = worker_grants.begin_sync(worker, copied.token, false, false);
        require(copied_handle_read.is_error() && copied_handle_read.error().code() == ENOLCK,
            "an exclusive writer rejects a synchronous read lock");
        MUST(page_grants.finish_write(page, exclusive, false));

        auto page_read = MUST(page_grants.begin_sync(page, file.token, false, false));
        auto worker_read = MUST(worker_grants.begin_sync(worker, copied.token, false, false));
        auto mixing_unsafe = worker_grants.begin_sync(worker, copied.token, true, false);
        require(mixing_unsafe.is_error() && mixing_unsafe.error().code() == ENOLCK,
            "read-only handles can share a file and reject unsafe mode across providers");
        auto during_read
            = worker_grants.begin_write(worker, copied.token, false, Grants::WriterLock::Siloed);
        require(during_read.is_error() && during_read.error().code() == ENOLCK,
            "a synchronous reader blocks a siloed writer");
        page_grants.close_sync(page, page_read);
        worker_grants.close_sync(worker, worker_read);

        auto page_unsafe = MUST(page_grants.begin_sync(page, file.token, true, false));
        auto worker_unsafe = MUST(worker_grants.begin_sync(worker, copied.token, true, false));
        auto mixing_read = page_grants.begin_sync(page, file.token, false, false);
        require(mixing_read.is_error() && mixing_read.error().code() == ENOLCK,
            "unsafe handles can share a file and reject read-only mode");
        page_grants.close_sync(page, page_unsafe);
        worker_grants.close_sync(worker, worker_unsafe);

        auto private_first
            = MUST(page_grants.begin_write(page, file.token, false, Grants::WriterLock::Siloed));
        auto private_second
            = MUST(page_grants.begin_write(page, file.token, false, Grants::WriterLock::Siloed));
        MUST(page_grants.write(page, private_first, 0, "draft first"sv.bytes()));
        MUST(page_grants.write(page, private_second, 0, "draft second"sv.bytes()));
        MUST(page_grants.finish_write(page, private_first, true));
        auto read_during_stream = worker_grants.begin_sync(worker, copied.token, false, false);
        require(read_during_stream.is_error() && read_during_stream.error().code() == ENOLCK,
            "a remaining siloed stream blocks synchronous readers after a sibling commits");
        auto during_sync = worker_grants.begin_sync(worker, copied.token, true, true);
        require(during_sync.is_error() && during_sync.error().code() == ENOLCK,
            "a siloed private stream keeps synchronous writers out after a sibling commits");
        MUST(page_grants.truncate(page, private_second, 0));
        MUST(page_grants.write(page, private_second, 0, "session bytes"sv.bytes()));
        MUST(page_grants.finish_write(page, private_second, true));
        auto private_saved = MUST(worker_grants.read(worker, copied.token, 0, 32));
        require(private_saved.bytes() == "session bytes"sv.bytes(),
            "two siloed streams from one private handle publish their separate stages");

        auto moving
            = MUST(page_grants.child(page, root.token, "moving.txt"sv, Grants::Kind::File, true));
        auto destination = MUST(
            page_grants.child(page, root.token, "destination"sv, Grants::Kind::Directory, true));
        auto old_destination = MUST(
            page_grants.child(page, destination.token, "moving.txt"sv, Grants::Kind::File, true));
        auto foreign_root
            = MUST(page_grants.admit_private(page, view(first_profile), "other-origin"sv));
        auto source_writer = MUST(page_grants.begin_write(page, moving.token, false));
        MUST(page_grants.write(page, source_writer, 0, "contents"sv.bytes()));
        require(
            page_grants.move_private_entry(page, moving.token, destination.token, {}).is_error(),
            "a staged source cannot be moved");
        MUST(page_grants.finish_write(page, source_writer, true));
        require(
            page_grants.move_private_entry(page, moving.token, foreign_root.token, {}).is_error(),
            "an origin-private move cannot cross a bucket");
        require(page_grants.move_private_entry(worker, moving.token, {}, "renamed.txt"_string)
                    .is_error(),
            "a different document cannot move a file by token");
        require(page_grants.move_private_entry(page, moving.token, {}, ".."_string).is_error(),
            "a move accepts a single filename component");

        auto destination_lock
            = MUST(page_grants.begin_sync(page, old_destination.token, false, false));
        auto during_move
            = page_grants.move_private_entry(page, moving.token, destination.token, {});
        require(during_move.is_error() && during_move.error().code() == ENOLCK,
            "a move cannot replace a locked destination");
        page_grants.close_sync(page, destination_lock);

        auto moved
            = MUST(page_grants.move_private_entry(page, moving.token, destination.token, {}));
        require(moved.token == moving.token && moved.name == "moving.txt"sv
                && moved.private_path->size() == 2
                && moved.private_path->first() == "destination"sv,
            "a move keeps the grant token and returns the new locator");
        auto moved_bytes = MUST(page_grants.read(page, moving.token, 0, 32));
        require(moved_bytes.bytes() == "contents"sv.bytes()
                && page_grants.child(page, root.token, "moving.txt"sv, Grants::Kind::File)
                    .is_error(),
            "moving replaces the destination and clears the old name");
        auto renamed
            = MUST(page_grants.move_private_entry(page, moving.token, {}, "renamed.txt"_string));
        require(renamed.name == "renamed.txt"sv && renamed.private_path->last() == "renamed.txt"sv,
            "renaming updates the path within the current parent");
        auto after_move = MUST(page_grants.begin_write(page, moving.token, true));
        MUST(page_grants.write(page, after_move, 8, "!"sv.bytes()));
        MUST(page_grants.finish_write(page, after_move, true));
        auto saved_after_move = MUST(page_grants.read(page, moving.token, 0, 32));
        require(saved_after_move.bytes() == "contents!"sv.bytes(),
            "a stream opened after a move writes to the new location");
        MUST(page_grants.remove_private_entry(page, moving.token, false));
        MUST(page_grants.remove_private_entry(page, destination.token, false));
        page_grants.release(page, moving.token);
        page_grants.release(page, destination.token);
        page_grants.release(page, old_destination.token);
        page_grants.release(page, foreign_root.token);

        auto tree
            = MUST(page_grants.child(page, root.token, "tree"sv, Grants::Kind::Directory, true));
        auto branch
            = MUST(page_grants.child(page, tree.token, "branch"sv, Grants::Kind::Directory, true));
        auto leaf
            = MUST(page_grants.child(page, branch.token, "leaf.txt"sv, Grants::Kind::File, true));
        auto target_folder
            = MUST(page_grants.child(page, root.token, "target"sv, Grants::Kind::Directory, true));
        auto occupied = MUST(page_grants.child(
            page, target_folder.token, "occupied"sv, Grants::Kind::Directory, true));
        auto worker_leaf = MUST(worker_grants.reopen_private(worker, view(first_profile), origin,
            { "tree"_string, "branch"_string, "leaf.txt"_string }, Grants::Kind::File));

        auto leaf_writer = MUST(worker_grants.begin_write(worker, worker_leaf.token, false));
        MUST(worker_grants.write(worker, leaf_writer, 0, "nested bytes"sv.bytes()));
        auto while_staging
            = page_grants.move_private_entry(page, tree.token, target_folder.token, {});
        require(while_staging.is_error() && while_staging.error().code() == ENOLCK,
            "a directory move refuses a descendant's staged write");
        MUST(worker_grants.finish_write(worker, leaf_writer, true));

        auto leaf_lock = MUST(worker_grants.begin_sync(worker, worker_leaf.token, false, false));
        auto while_reading
            = page_grants.move_private_entry(page, tree.token, target_folder.token, {});
        require(while_reading.is_error() && while_reading.error().code() == ENOLCK,
            "a directory move refuses a descendant's sync read lock");
        auto private_neighbor
            = MUST(page_grants.child(page, tree.token, "neighbor.txt"sv, Grants::Kind::File, true));
        auto removing_locked_tree = page_grants.remove(page, root.token, "tree"sv, true);
        require(removing_locked_tree.is_error() && removing_locked_tree.error().code() == ENOLCK
                && !page_grants.child(page, tree.token, "neighbor.txt"sv, Grants::Kind::File)
                    .is_error(),
            "private recursive removal checks sync locks before unlinking siblings");
        auto removing_locked_handle = page_grants.remove_private_entry(page, tree.token, true);
        require(
            removing_locked_handle.is_error() && removing_locked_handle.error().code() == ENOLCK,
            "direct private subtree removal uses the same lock preflight");
        worker_grants.close_sync(worker, leaf_lock);
        page_grants.release(page, private_neighbor.token);

        auto into_child = page_grants.move_private_entry(page, tree.token, branch.token, {});
        require(into_child.is_error() && into_child.error().code() == EXDEV,
            "a directory cannot move into its own descendant");
        auto root_move = page_grants.move_private_entry(page, root.token, target_folder.token, {});
        require(root_move.is_error() && root_move.error().code() == EXDEV,
            "the private bucket root cannot move");
        auto collision = page_grants.move_private_entry(
            page, tree.token, target_folder.token, "occupied"_string);
        require(collision.is_error() && collision.error().code() == EEXIST,
            "a directory move cannot replace an existing empty directory");

        auto moved_tree = MUST(
            page_grants.move_private_entry(page, tree.token, target_folder.token, "moved"_string));
        require(moved_tree.kind == Grants::Kind::Directory && moved_tree.private_path->size() == 2
                && moved_tree.private_path->first() == "target"sv
                && moved_tree.private_path->last() == "moved"sv,
            "a directory move updates the moving handle and keeps its kind");
        auto moved_branch
            = MUST(page_grants.child(page, tree.token, "branch"sv, Grants::Kind::Directory));
        auto moved_leaf
            = MUST(page_grants.child(page, moved_branch.token, "leaf.txt"sv, Grants::Kind::File));
        auto moved_leaf_bytes = MUST(page_grants.read(page, moved_leaf.token, 0, 32));
        require(moved_leaf_bytes.bytes() == "nested bytes"sv.bytes()
                && page_grants.child(page, root.token, "tree"sv, Grants::Kind::Directory)
                    .is_error(),
            "a directory move keeps the entire subtree and clears the previous name");

        MUST(page_grants.remove_private_entry(page, target_folder.token, true));
        worker_grants.release(worker, worker_leaf.token);
        for (auto const* handle :
            { &tree, &branch, &leaf, &target_folder, &occupied, &moved_branch, &moved_leaf })
            page_grants.release(page, handle->token);

        auto sync = MUST(worker_grants.begin_sync(worker, copied.token, true, true));
        constexpr u64 private_quota = 64 * 1024 * 1024;
        auto oversized_write = worker_grants.sync_write(
            worker, sync, private_quota - 2, "X"sv.bytes(), private_quota + 1);
        require(oversized_write.is_error() && oversized_write.error().code() == ENOSPC
                && MUST(worker_grants.sync_size(worker, sync)) == 13,
            "the first sync write chunk checks the full operation before changing the file");
        require(worker_grants.sync_write(worker, sync, 0, "XX"sv.bytes(), 1).is_error(),
            "a declared write extent cannot be smaller than its first chunk");
        require(MUST(worker_grants.sync_write(worker, sync, 0, "session"sv.bytes(), 13)) == 7,
            "sync write returns the native byte count");
        constexpr u64 first_unsupported_offset = u64 { 1 } << 63;
        require(MUST(worker_grants.sync_read(worker, sync, first_unsupported_offset - 1, 16))
                    .is_empty(),
            "sync read returns EOF when the requested range crosses the native offset limit");
        require(
            MUST(worker_grants.sync_read(worker, sync, first_unsupported_offset - 1, 0)).is_empty(),
            "empty sync reads at a valid starting offset do not need to seek");
        auto invalid_read = worker_grants.sync_read(worker, sync, first_unsupported_offset, 1);
        require(invalid_read.is_error() && invalid_read.error().code() == EINVAL,
            "sync read rejects a starting offset outside the native range");
        worker_grants.close_sync(worker, sync);

        constexpr u64 last_byte = 16 * 1024 * 1024;
        auto large
            = MUST(page_grants.child(page, root.token, "large.bin"sv, Grants::Kind::File, true));
        writer = MUST(page_grants.begin_write(page, large.token, false));
        MUST(page_grants.write(page, writer, last_byte, "A"sv.bytes()));
        MUST(page_grants.finish_write(page, writer, true));
        writer = MUST(page_grants.begin_write(page, large.token, true));
        MUST(page_grants.write(page, writer, last_byte - 1, "B"sv.bytes()));
        MUST(page_grants.finish_write(page, writer, true));
        auto last_bytes = MUST(page_grants.read(page, large.token, last_byte - 1, 2));
        require(last_bytes.bytes() == "BA"sv.bytes(),
            "staged private copies preserve data above the native copy limit");

        writer = MUST(page_grants.begin_write(page, large.token, false));
        MUST(page_grants.truncate(page, writer, 33 * 1024 * 1024));
        MUST(page_grants.finish_write(page, writer, true));
        auto oversized_copy = page_grants.begin_write(page, large.token, true);
        require(oversized_copy.is_error() && oversized_copy.error().code() == ENOSPC,
            "private copies still count both the original and staged file against quota");
        auto held = MUST(page_grants.begin_sync(page, large.token, false, false));
        require(page_grants.remove_private_entry(page, large.token, false).is_error(),
            "private handle removal respects a live read lock");
        page_grants.close_sync(page, held);
        require(page_grants.remove_private_entry(worker, large.token, false).is_error(),
            "private handle removal rejects another document's token");
        MUST(page_grants.remove_private_entry(page, large.token, false));
        require(page_grants.child(page, root.token, "large.bin"sv, Grants::Kind::File).is_error(),
            "private handle removal unlinks the entry from its parent");

        auto native_path = QDir(profile.path()).filePath("selected.txt");
        QFile native_file(native_path);
        require(native_file.open(QIODevice::WriteOnly) && native_file.write("picked") == 6,
            "write native picker fixture");
        native_file.close();
        auto native_utf8 = QFileInfo(native_path).canonicalFilePath().toUtf8();
        auto native = MUST(page_grants.admit(page, view(native_utf8), Grants::Kind::File));
        MUST(page_grants.issue_native_reference(page, native, view(first_profile), origin));
        auto const& reference = *native.native_reference;
        auto unapproved = MUST(page_grants.reopen_native(
            page, view(first_profile), origin, reference, Grants::Kind::File));
        require(page_grants.directory_hint(page, unapproved.token).is_error(),
            "an unapproved reference cannot supply a native chooser hint");
        page_grants.release(page, unapproved.token);
        MUST(page_grants.remember_permission(
            page, native.token, view(first_profile), origin, false));
        auto restored = MUST(worker_grants.reopen_native(
            worker, view(first_profile), origin, reference, Grants::Kind::File));
        auto hint = MUST(worker_grants.directory_hint(worker, restored.token)).to_byte_string();
        require(QDir(QString::fromUtf8(hint.characters())).canonicalPath()
                == QDir(profile.path()).canonicalPath(),
            "a readable restored file supplies its canonical parent as the native chooser hint");
        require(MUST(worker_grants.permission(worker, restored.token, false)) == "granted"sv
                && worker_grants
                    .reopen_native(worker, view(next_path), origin, reference, Grants::Kind::File)
                    .is_error()
                && worker_grants
                    .reopen_native(worker, view(canonical), origin, reference, Grants::Kind::File)
                    .is_error(),
            "native picker references and remembered decisions stay within the session");

        storage.sweep();
        require(
            QDir(QString::fromUtf8(first_profile)).exists(), "live private sessions are retained");
    }

    storage.sweep();
    auto live_profile = storage.existing_profile(*next_session->storage_jar);
    require(!QFileInfo::exists(QString::fromUtf8(first_profile)) && live_profile.has_value()
            && QDir(QString::fromUtf8(*live_profile)).exists(),
        "retirement deletes the closed session and preserves other sessions");

    {
        Grants grants;
        auto root = MUST(grants.admit_private(page, view(*live_profile), origin));
        MUST(grants.child(page, root.token, "retained.txt"sv, Grants::Kind::File, true));
    }

    storage.clear();
    require(!storage.existing_profile(*next_session->storage_jar).has_value()
            && !QFileInfo::exists(QString::fromUtf8(*live_profile)),
        "browser shutdown removes temporary profiles even while sessions are retained");
    std::puts(
        "PASS private session OPFS, picker history, isolated native references, usage and cleanup");
    return 0;
}
