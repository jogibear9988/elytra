/** Hidden Qt dialog acceptance plus real bounded regular-file snapshots, with no desktop
 * automation. */
#include "native/file-picker/Picker.h"
#include <AK/MemoryStream.h>
#include <LibIPC/Decoder.h>
#include <LibIPC/Encoder.h>
#include <LibIPC/Message.h>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QTemporaryDir>
#include <QWidget>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <errno.h>
#include <sys/stat.h>

#ifdef AK_OS_WINDOWS
#include <windows.h>
#endif

static void require(bool condition, char const* message)
{
    if (!condition) {
        std::fprintf(stderr, "FAIL %s\n", message);
        std::exit(1);
    }
}

static ErrorOr<Web::HTML::SelectedFile> round_trip_drop(Web::HTML::SelectedFile const& item)
{
    IPC::MessageBuffer message;
    IPC::Encoder encoder { message };
    TRY(encoder.encode(item));
    auto wire = message.take_data();
    FixedMemoryStream stream { wire.span() };
    Queue<IPC::Attachment> attachments;
    IPC::Decoder decoder { stream, attachments };
    return decoder.decode<Web::HTML::SelectedFile>();
}

static void check_private_entry_quota()
{
    using Grants = Firefly::FileAccessGrants;
    using Kind = Grants::Kind;
    constexpr Grants::Document owner { 1, 1 };
    QTemporaryDir profile;
    require(profile.isValid(), "prepare an entry-quota profile");
    auto profile_bytes = QFileInfo(profile.path()).canonicalFilePath().toUtf8();
    StringView profile_path { profile_bytes.constData(),
        static_cast<size_t>(profile_bytes.size()) };
    Grants grants;
    auto root = MUST(grants.admit_private(owner, profile_path, "entry-budget"sv));
    QDir backing(profile.filePath("ElytraOriginFiles/entry-budget"));
    for (int index = 0; index < 4094; ++index) {
        QFile file(backing.filePath(QString::number(index)));
        require(
            file.open(QIODevice::WriteOnly | QIODevice::NewOnly), "seed the bucket entry limit");
    }

    auto file = MUST(grants.child(owner, root.token, "last"sv, Kind::File, true));
    auto reopened = MUST(grants.child(owner, root.token, "last"sv, Kind::File, true));
    require(MUST(grants.is_same_entry(owner, file.token, reopened.token)),
        "create can reopen an existing file in a full bucket");
    auto refuse = [](auto result) {
        require(result.is_error() && result.error().is_errno() && result.error().code() == E2BIG,
            "a full bucket refuses new physical entries");
    };

    refuse(grants.child(owner, root.token, "overflow-file"sv, Kind::File, true));
    refuse(grants.child(owner, root.token, "overflow-dir"sv, Kind::Directory, true));
    refuse(grants.begin_write(owner, file.token, false));
    require(!backing.exists("overflow-file") && !backing.exists("overflow-dir")
            && MUST(Grants::private_usage(profile_path, "entry-budget"sv)) == 0,
        "refused entry growth leaves the bucket measurable");

    MUST(grants.remove(owner, root.token, "0"sv, false));
    auto stage = MUST(grants.begin_write(owner, file.token, false));
    refuse(grants.child(owner, root.token, "while-writing"sv, Kind::File, true));
    MUST(grants.finish_write(owner, stage, false));
    auto directory = MUST(grants.child(owner, root.token, "last-dir"sv, Kind::Directory, true));
    auto directory_alias
        = MUST(grants.child(owner, root.token, "last-dir"sv, Kind::Directory, true));
    require(MUST(grants.is_same_entry(owner, directory.token, directory_alias.token)),
        "aborting a stage frees its entry slot and existing directories still open");
}

static void check_private_depth_limit()
{
    using Grants = Firefly::FileAccessGrants;
    using Kind = Grants::Kind;
    constexpr Grants::Document owner { 1, 1 };
    QTemporaryDir profile;
    require(profile.isValid(), "prepare a depth-limit profile");
    auto profile_bytes = QFileInfo(profile.path()).canonicalFilePath().toUtf8();
    StringView profile_path { profile_bytes.constData(),
        static_cast<size_t>(profile_bytes.size()) };
    Grants grants;
    auto root = MUST(grants.admit_private(owner, profile_path, "depth-budget"sv));
    auto parent = root.token;
    String shallower_parent;
    Vector<String> deepest_path;
    for (size_t depth = 1; depth <= 63; ++depth) {
        parent = MUST(grants.child(owner, parent, "d"sv, Kind::Directory, true)).token;
        deepest_path.append("d"_string);
        if (depth == 62)
            shallower_parent = parent;
    }

    auto deepest = MUST(grants.child(owner, parent, "d"sv, Kind::Directory, true));
    deepest_path.append("d"_string);
    auto reopened = MUST(grants.reopen_private(
        owner, profile_path, "depth-budget"sv, deepest_path, Kind::Directory));
    require(MUST(grants.is_same_entry(owner, deepest.token, reopened.token)),
        "a directory with 64 components can be reopened");
    require(grants.child(owner, reopened.token, "too-far"sv, Kind::File, true).is_error(),
        "creation beyond 64 components is refused");

    auto file = MUST(grants.child(owner, parent, "data"sv, Kind::File, true));
    auto writer = MUST(grants.begin_write(owner, file.token, false));
    MUST(grants.write(owner, writer, 0, "depth"sv.bytes()));
    MUST(grants.finish_write(owner, writer, true));
    require(MUST(Grants::private_usage(profile_path, "depth-budget"sv)) == 5,
        "an empty directory at the maximum depth does not break usage or writers");

    auto subtree = MUST(grants.child(owner, root.token, "subtree"sv, Kind::Directory, true));
    MUST(grants.child(owner, subtree.token, "nested"sv, Kind::Directory, true));
    require(grants.move_private_entry(owner, subtree.token, parent, "moved"_string).is_error()
            && !grants.child(owner, subtree.token, "nested"sv, Kind::Directory).is_error()
            && grants.child(owner, parent, "moved"sv, Kind::Directory).is_error(),
        "a move exceeding the depth limit leaves both directories intact");
    auto moved
        = MUST(grants.move_private_entry(owner, subtree.token, shallower_parent, "moved"_string));
    require(!grants.child(owner, moved.token, "nested"sv, Kind::Directory).is_error()
            && MUST(Grants::private_usage(profile_path, "depth-budget"sv)) == 5,
        "a subtree moved to the maximum depth remains measurable");
    MUST(grants.remove_private_entry(owner, root.token, true));
    require(MUST(Grants::private_usage(profile_path, "depth-budget"sv)) == 0,
        "clearing the bucket removes all 64-component entries");
}

int main(int argc, char** argv)
{
    QApplication application(argc, argv);
    check_private_entry_quota();
    check_private_depth_limit();
    QMimeDatabase mime_database;
    VERIFY(
        Firefly::FilePicker::mime_patterns(mime_database, "image/*", 1) == QStringList { "*.png" });
    VERIFY(
        Firefly::FilePicker::mime_patterns(mime_database, "audio/*", 1) == QStringList { "*.mp3" });
    VERIFY(Firefly::FilePicker::mime_patterns(mime_database, "video/*", 0).isEmpty());
    QTemporaryDir directory;
    require(directory.isValid(), "temporary files");
    auto path = directory.filePath("ä selected.txt");
    QFile output(path);
    require(output.open(QIODevice::WriteOnly) && output.write("hello\0file", 10) == 10,
        "write fixture");
    output.close();
    auto check = Firefly::FilePicker::snapshot({ path }, false);
    require(!check.is_error() && check.value().size() == 1, "regular snapshot");
    require(check.value()[0].name() == Utf16String::from_utf8("ä selected.txt"sv), "basename only");
    auto bytes = check.value()[0].take_contents();
    require(bytes.size() == 10 && memcmp(bytes.data(), "hello\0file", 10) == 0,
        "exact binary contents");
    auto empty = directory.filePath("empty.txt");
    QFile empty_file(empty);
    require(empty_file.open(QIODevice::WriteOnly), "empty fixture");
    empty_file.close();
    QStringList exact_count;
    for (int i = 0; i < 16; ++i)
        exact_count.append(empty);
    require(!Firefly::FilePicker::snapshot(exact_count, true).is_error(),
        "exact count and empty files");
    QString nul = path + QChar::Null + "suffix";
    require(Firefly::FilePicker::snapshot({ nul }, false).is_error(), "NUL path refusal");
    require(
        Firefly::FilePicker::snapshot({ path, path }, false).is_error(), "single selection count");
    require(!Firefly::FilePicker::snapshot({ path, path }, true).is_error(), "multiple selection");
    require(
        Firefly::FilePicker::snapshot({ directory.path() }, false).is_error(), "directory refusal");
    require(Firefly::FilePicker::snapshot({ directory.filePath("missing.txt") }, false).is_error(),
        "missing file refusal");
    require(Firefly::FilePicker::snapshot({ "relative.txt" }, false).is_error(),
        "relative path refusal");
    QStringList count;
    for (int i = 0; i < 17; ++i)
        count.append(path);
    require(Firefly::FilePicker::snapshot(count, true).is_error(), "count budget");
    auto large = directory.filePath("large.bin");
    QFile oversized(large);
    require(oversized.open(QIODevice::WriteOnly)
            && oversized.resize(Firefly::FilePicker::max_file_bytes),
        "large fixture");
    oversized.close();
    require(!Firefly::FilePicker::snapshot({ large }, false).is_error(), "exact file budget");
    require(!Firefly::FilePicker::snapshot({ large, large, large, large }, true).is_error(),
        "exact aggregate budget");
    require(Firefly::FilePicker::snapshot({ large, large, large, large, large }, true).is_error(),
        "aggregate overflow");
    require(oversized.open(QIODevice::WriteOnly)
            && oversized.resize(Firefly::FilePicker::max_file_bytes + 1),
        "oversize fixture");
    oversized.close();
    require(Firefly::FilePicker::snapshot({ path, large }, true).is_error(),
        "all-or-nothing byte refusal");
#ifndef _WIN32
    auto fifo = directory.filePath("pipe").toUtf8();
    require(mkfifo(fifo.constData(), 0600) == 0, "FIFO fixture");
    require(Firefly::FilePicker::snapshot({ QString::fromUtf8(fifo) }, false).is_error(),
        "nonblocking FIFO refusal");
#endif
    QWidget parent;
    unsigned callbacks = 0;
    size_t files = 0;
    QPointer<QFileDialog> dialog;
    auto factory = [&](QWidget* owner) {
        auto* result = new QFileDialog(owner);
        result->setOption(QFileDialog::DontUseNativeDialog);
        result->setAttribute(Qt::WA_DontShowOnScreen);
        dialog = result;
        return result;
    };

    Firefly::FilePicker picker(
        parent,
        [&](auto selected) {
            ++callbacks;
            files = selected.size();
        },
        [&](QWidget* owner) { return factory(owner); });
    picker.request({}, Web::HTML::AllowMultipleFiles::No);
    require(dialog && dialog->fileMode() == QFileDialog::ExistingFile, "real Qt single mode");
    dialog->selectFile(path);
    require(QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection), "Qt accept");
    require(callbacks == 1 && files == 1, "accepted chooser snapshots");
    picker.request({}, Web::HTML::AllowMultipleFiles::Yes);
    require(dialog && dialog->fileMode() == QFileDialog::ExistingFiles, "real Qt multiple mode");
    auto stale = dialog;
    picker.cancel();
    require(callbacks == 2 && files == 0, "cancel once");
    picker.cancel();
    require(callbacks == 2, "idempotent cancel");
    if (stale)
        QMetaObject::invokeMethod(stale, "accept", Qt::DirectConnection);
    require(callbacks == 2, "stale finish cannot deliver files");
    picker.request({}, Web::HTML::AllowMultipleFiles::No);
    picker.request({}, Web::HTML::AllowMultipleFiles::No);
    require(callbacks == 3 && files == 0, "duplicate request cancels without data");
    auto* owned = new Firefly::FilePicker(
        parent, [&](auto) { ++callbacks; }, [&](QWidget* owner) { return factory(owner); });
    owned->request({}, Web::HTML::AllowMultipleFiles::No);
    delete owned;
    application.processEvents();
    require(callbacks == 3, "destruction cannot invoke dead view");
    using Picker = Firefly::FilePicker;
    unsigned path_callbacks = 0;
    QStringList chosen_paths;
    auto receive = [&]() -> Picker::PathCompletion {
        return [&](QStringList paths) {
            ++path_callbacks;
            chosen_paths = move(paths);
        };
    };

    auto select_folder = Picker::Selection {
        .mode = Picker::Mode::Directory,
        .accepted_types = {},
        .initial_directory = directory.path(),
        .suggested_name = {},
    };

    require(picker.request_selection(select_folder, receive()), "folder selection admitted");
    require(dialog && dialog->fileMode() == QFileDialog::Directory
            && dialog->testOption(QFileDialog::ShowDirsOnly),
        "folder chooser mode");
    require(!picker.request_selection(select_folder, receive()), "second path request refused");
    require(QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection), "folder accept");
    require(path_callbacks == 1 && chosen_paths == QStringList { directory.path() },
        "folder path stays in the native completion");
    auto save_file = Picker::Selection {
        .mode = Picker::Mode::SaveFile,
        .accepted_types = {},
        .initial_directory = directory.path(),
        .suggested_name = "../outside.txt",
    };

    require(!picker.request_selection(save_file, receive()), "path-like suggested name refused");
    save_file.suggested_name = "new.txt";
    require(picker.request_selection(save_file, receive()), "save selection admitted");
    require(dialog && dialog->acceptMode() == QFileDialog::AcceptSave
            && dialog->fileMode() == QFileDialog::AnyFile,
        "save chooser mode");
    require(QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection), "save accept");
    require(path_callbacks == 2 && chosen_paths == QStringList { directory.filePath("new.txt") },
        "save chooser resolves the suggested file");
    require(!QFile::exists(chosen_paths.front()), "save chooser does not write file bytes");
    require(callbacks == 3, "path selections bypass HTML input snapshot completion");

    save_file.name_filters = {
        { "Text", { "*.txt" } },
        { "Archive", { "*.tar.gz", "*.zip" } },
        { "All files", { "*" } },
    };

    save_file.suggested_name = "bundle.TAR.GZ";
    require(picker.request_selection(save_file, receive()), "filtered save selection admitted");
    require(dialog && dialog->selectedNameFilter() == "Archive (*.tar.gz *.zip)"
            && dialog->defaultSuffix() == "tar.gz",
        "save chooser selects the filter matching a compound suffix");
    require(
        QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection), "archive save accept");
    require(
        path_callbacks == 3 && chosen_paths == QStringList { directory.filePath("bundle.TAR.GZ") },
        "existing suggested suffix is preserved");

    save_file.suggested_name = "report";
    require(
        picker.request_selection(save_file, receive()), "extensionless save selection admitted");
    require(dialog && dialog->defaultSuffix() == "txt", "selected type suggests its suffix");
    require(QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection), "text save accept");
    require(path_callbacks == 4 && chosen_paths == QStringList { directory.filePath("report.txt") },
        "typed save gains a suffix");
    require(!QFile::exists(chosen_paths.front()), "filter inference does not create a file");

    // The test chooses the other filter through the same Qt selection signal used by native
    // dialogs.
    save_file.suggested_name = "no-extension";
    require(picker.request_selection(save_file, receive()), "unfiltered save selection admitted");
    dialog->selectNameFilter("All files (*)");
    require(QMetaObject::invokeMethod(dialog, "filterSelected", Qt::DirectConnection,
                Q_ARG(QString, QString("All files (*)")))
            && dialog->defaultSuffix().isEmpty(),
        "selecting All files clears the suggested suffix");
    require(QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection), "unfiltered accept");
    require(
        path_callbacks == 5 && chosen_paths == QStringList { directory.filePath("no-extension") },
        "unfiltered selection keeps the filename extensionless");

    save_file.name_filters = { { "Shortcuts", { "*.lnk", "*.local" } } };
    require(picker.request_selection(save_file, receive()), "shortcut filters remain available");
    require(dialog->defaultSuffix().isEmpty(), "shortcut suffixes are never auto-appended");
    picker.cancel();
#ifdef AK_OS_WINDOWS
    {
        using Grants = Firefly::FileAccessGrants;
        Grants::Document owner { 1, 1 };
        Grants::Document foreign { 1, 2 };
        auto select_file = select_folder;
        select_file.mode = Picker::Mode::OpenFile;
        Vector<Grants::Handle> selected;
        auto open = picker.request_grants(owner, select_file, [&](auto result) {
            require(!result.is_error(), "native Windows open-file grant");
            selected = result.release_value();
        });
        require(!open.is_error(), "admit the Windows file chooser");
        dialog->selectFile(path);
        require(QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection)
                && selected.size() == 1 && selected[0].kind == Grants::Kind::File,
            "native Windows file chooser returns one file grant");

        Vector<Grants::Handle> folders;
        auto request = picker.request_grants(owner, select_folder, [&](auto result) {
            require(!result.is_error(), "native Windows folder grant");
            folders = result.release_value();
        });
        require(!request.is_error()
                && QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection),
            "accept native Windows folder");
        require(folders.size() == 1 && folders[0].kind == Grants::Kind::Directory,
            "folder selection remains a directory handle");

        auto& grants = picker.grants();
        auto const& root = folders.first().token;
        require(grants.child(owner, root, "forbidden.txt"sv, Grants::Kind::File, true).is_error()
                && grants.remove(owner, root, "empty.txt"sv, false).is_error(),
            "Windows read-only directory grants refuse mutations");

        auto writable_selection = select_folder;
        writable_selection.writable_directory = true;
        Vector<Grants::Handle> writable_folders;
        auto writable_request = picker.request_grants(owner, writable_selection, [&](auto result) {
            require(!result.is_error(), "native Windows writable folder grant");
            writable_folders = result.release_value();
        });
        require(!writable_request.is_error()
                && QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection)
                && writable_folders.size() == 1,
            "accept native Windows writable folder");
        auto const& writable_root = writable_folders.first().token;
        require(MUST(grants.permission(owner, writable_root, true)) == "granted"sv,
            "writable Windows folder exposes write permission");

        auto file = MUST(grants.child(owner, root, "ä selected.txt"sv, Grants::Kind::File));
        require(MUST(grants.is_same_entry(owner, selected[0].token, file.token)),
            "Windows directory and open picker grants identify the same file");
        auto slice = MUST(grants.read(owner, file.token, 6, 64));
        require(slice.bytes() == "file"sv.bytes(), "Windows handle reads at an offset");
        require(grants.read(foreign, file.token, 0, 1).is_error()
                && grants.child(foreign, root, "empty.txt"sv, Grants::Kind::File).is_error(),
            "Windows grants refuse a different document");
        auto version = MUST(grants.file_version(owner, file.token));
        require(!version.fingerprint.is_empty() && version.last_modified > 0,
            "Windows fingerprint comes from the actual opened file");
        auto duplicate = MUST(grants.duplicate_read_grant(owner, file.token));
        require(MUST(grants.is_same_entry(owner, file.token, duplicate.token)),
            "Windows file ID survives a duplicated handle");
        auto relative = MUST(grants.resolve(owner, root, file.token));
        require(relative.has_value() && relative->size() == 1
                && relative->first() == "ä selected.txt"sv,
            "Windows resolve checks directory-relative entry identity");

        auto cursors = MUST(grants.begin_iteration(owner, root));
        auto another = MUST(grants.begin_iteration(owner, root));
        auto first = MUST(grants.next_entries(owner, cursors, 1));
        auto again = MUST(grants.next_entries(owner, another, 1));
        require(first.entries.size() == 1 && again.entries.size() == 1
                && first.entries[0].name == again.entries[0].name,
            "Windows directory cursors have independent positions");
        bool found_file = first.entries[0].name == "ä selected.txt"sv;
        for (auto const& entry :
            MUST(grants.next_entries(owner, cursors, Grants::max_entries_per_page)).entries)
            found_file |= entry.name == "ä selected.txt"sv;
        require(found_file, "Windows native enumeration finds the Unicode basename");
        grants.close_iteration(owner, another);

        require(grants.child(owner, root, ".."sv, Grants::Kind::Directory).is_error()
                && grants.child(owner, root, "empty.txt:stream"sv, Grants::Kind::File).is_error(),
            "Windows rejects parent traversal and alternate streams");
        require(grants.admit(owner, "//./pipe/test"sv, Grants::Kind::File).is_error(),
            "Windows device paths stay outside file admission");
        auto protected_bytes = path.toUtf8();
        grants.set_private_area(MUST(
            String::from_utf8(StringView(protected_bytes.constData(), protected_bytes.size()))));
        require(grants.child(owner, root, "Ä SELECTED.TXT"sv, Grants::Kind::File).is_error(),
            "Windows protected profile paths compare without case");
        grants.set_private_area({});

        auto subtree
            = MUST(grants.child(owner, writable_root, "subtree"sv, Grants::Kind::Directory, true));
        auto nested
            = MUST(grants.child(owner, subtree.token, "nested"sv, Grants::Kind::Directory, true));
        auto new_file
            = MUST(grants.child(owner, nested.token, "child.txt"sv, Grants::Kind::File, true));
        auto child_writer = MUST(grants.begin_write(owner, new_file.token, false));
        MUST(grants.write(owner, child_writer, 0, "child bytes"sv.bytes()));
        MUST(grants.finish_write(owner, child_writer, true));
        auto reopened_child
            = MUST(grants.child(owner, nested.token, "child.txt"sv, Grants::Kind::File));
        auto child_bytes = MUST(grants.read(owner, reopened_child.token, 0, 32));
        require(child_bytes.bytes() == "child bytes"sv.bytes(),
            "created children inherit the writable directory grant");
        require(grants.child(owner, nested.token, "child.txt"sv, Grants::Kind::Directory, true)
                    .is_error(),
            "Windows refuses to create a directory over a file");
        auto sibling
            = MUST(grants.child(owner, subtree.token, "sibling.txt"sv, Grants::Kind::File, true));
        require(grants.remove(owner, writable_root, "subtree"sv, false).is_error(),
            "Windows nonrecursive removal refuses a nonempty directory");

        auto protected_path = directory.filePath("subtree/nested").toUtf8();
        grants.set_private_area(
            MUST(String::from_utf8(StringView(protected_path.constData(), protected_path.size()))));
        require(grants.remove(owner, subtree.token, "nested"sv, true).is_error()
                && QFile::exists(directory.filePath("subtree/nested/child.txt")),
            "Windows recursive removal leaves the protected profile subtree intact");
        auto future_private = directory.filePath("future-private");
        auto future_bytes = future_private.toUtf8();
        StringView future_path { future_bytes.constData(), future_bytes.size() };
        grants.set_private_area(MUST(String::from_utf8(future_path)));
        require(
            grants.child(owner, writable_root, "FUTURE-PRIVATE"sv, Grants::Kind::Directory, true)
                    .is_error()
                && grants.admit_save(owner, future_path).is_error()
                && !QFileInfo::exists(future_private),
            "Windows refuses to create the future protected profile root");
        grants.set_private_area({});

        MUST(grants.remove(owner, writable_root, "subtree"sv, true));
        require(!QFileInfo::exists(directory.filePath("subtree"))
                && grants.child(owner, writable_root, "subtree"sv, Grants::Kind::Directory)
                    .is_error(),
            "Windows recursive removal unlinks nested directories and sibling files");
        MUST(grants.remove(owner, writable_root, "subtree"sv, true));
        grants.release(owner, sibling.token);

        auto alias = directory.filePath("alias");
        constexpr DWORD flags
            = SYMBOLIC_LINK_FLAG_DIRECTORY | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE;
        auto alias_name = alias.toStdWString();
        auto target_name = directory.path().toStdWString();
        if (CreateSymbolicLinkW(alias_name.c_str(), target_name.c_str(), flags)) {
            require(grants.child(owner, root, "alias"sv, Grants::Kind::Directory).is_error(),
                "Windows refuses a child reparse point");
            auto reparse_path = (alias + "/empty.txt").toUtf8();
            require(grants
                        .admit(owner, StringView(reparse_path.constData(), reparse_path.size()),
                            Grants::Kind::File)
                        .is_error(),
                "Windows refuses an intermediate reparse point during admission");
            require(grants.remove(owner, writable_root, "alias"sv, true).is_error()
                    && QFile::exists(directory.filePath("empty.txt")),
                "Windows recursive removal refuses a reparse point without touching its target");
            require(RemoveDirectoryW(alias_name.c_str()), "remove Windows symlink fixture");
        } else {
            std::puts("SKIP Windows reparse fixture: symbolic-link creation unavailable");
        }

        require(MUST(grants.permission(owner, file.token, true)) == "prompt"sv
                && grants.begin_write(owner, file.token, false).is_error(),
            "Windows read grants require approval before writing");
        MUST(grants.set_write_permission(owner, file.token, true));
        require(MUST(grants.permission(owner, file.token, true)) == "granted"sv,
            "Windows file permission escalation validates the opened target");

        auto windows_save = save_file;
        windows_save.suggested_name = "windows-save.txt";
        Vector<Grants::Handle> saved;
        auto save = picker.request_grants(owner, windows_save, [&](auto result) {
            require(!result.is_error(), "native Windows save grant");
            saved = result.release_value();
        });
        require(!save.is_error()
                && QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection)
                && saved.size() == 1,
            "native Windows save picker grants a writable destination");
        auto const& save_token = saved.first().token;
        auto writer = MUST(grants.begin_write(owner, save_token, false));
        require(grants.begin_write(owner, save_token, false).is_error()
                && grants.finish_write(foreign, writer, true).is_error(),
            "Windows writer refuses concurrent admission and foreign commit");
        MUST(grants.write(owner, writer, 0, "hello world"sv.bytes()));
        MUST(grants.write(owner, writer, 6, "Elytra"sv.bytes()));
        MUST(grants.truncate(owner, writer, 9));
        require(MUST(grants.read(owner, save_token, 0, 64)).is_empty(),
            "staged bytes stay hidden until close");
        MUST(grants.finish_write(owner, writer, true));
        auto finished = MUST(grants.read(owner, save_token, 0, 64));
        require(finished.bytes() == "hello Ely"sv.bytes(), "Windows close publishes staged bytes");

        writer = MUST(grants.begin_write(owner, save_token, true));
        MUST(grants.write(owner, writer, 12, {}));
        MUST(grants.finish_write(owner, writer, true));
        auto sparse = MUST(grants.read(owner, save_token, 0, 64));
        require(sparse.size() == 12 && sparse.bytes().slice(0, 9) == "hello Ely"sv.bytes()
                && sparse.data()[9] == 0 && sparse.data()[10] == 0 && sparse.data()[11] == 0,
            "Windows keepExistingData and zero-filled empty positioned writes");
        writer = MUST(grants.begin_write(owner, save_token, false));
        MUST(grants.write(owner, writer, 0, "discard"sv.bytes()));
        MUST(grants.finish_write(owner, writer, false));
        auto after_abort = MUST(grants.read(owner, save_token, 0, 64));
        require(
            after_abort.bytes() == sparse.bytes(), "Windows abort leaves committed bytes intact");

        writer = MUST(grants.begin_write(owner, save_token, true));
        MUST(grants.write(owner, writer, 0, "stale"sv.bytes()));
        QFile edited(directory.filePath(windows_save.suggested_name));
        require(edited.open(QIODevice::WriteOnly) && edited.write("edited in place") == 15,
            "edit the destination in place while a Windows writer is pending");
        edited.close();
        require(grants.finish_write(owner, writer, true).is_error(),
            "Windows rejects publication over a newer version of the same file");
        require(edited.open(QIODevice::ReadOnly) && edited.readAll() == "edited in place",
            "Windows conflict preserves the external edit");
        edited.close();
        writer = MUST(grants.begin_write(owner, save_token, true));
        MUST(grants.finish_write(owner, writer, false));

        writer = MUST(grants.begin_write(owner, file.token, false));
        MUST(grants.write(owner, writer, 0, "stale"sv.bytes()));
        require(QFile::rename(path, directory.filePath("moved.txt")),
            "move the original after staging starts");
        QFile replacement(path);
        require(replacement.open(QIODevice::WriteOnly) && replacement.write("replacement") == 11,
            "replace the original destination");
        replacement.close();
        require(grants.finish_write(owner, writer, true).is_error(),
            "Windows refuses to commit over a replaced file");
        require(replacement.open(QIODevice::ReadOnly) && replacement.readAll() == "replacement",
            "a refused close preserves the new destination");
        replacement.close();

        auto with_stream = (directory.filePath("windows-save.txt") + ":fixture").toStdWString();
        auto metadata_stream = CreateFileW(with_stream.c_str(), GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        require(metadata_stream != INVALID_HANDLE_VALUE,
            "create an alternate stream on the Windows fixture");
        require(
            CloseHandle(metadata_stream) && grants.begin_write(owner, save_token, false).is_error(),
            "Windows staged writers refuse to erase an alternate data stream");
        require(DeleteFileW(with_stream.c_str()), "remove the alternate stream fixture");

        writer = MUST(grants.begin_write(owner, save_token, true));
        picker.retire_document();
        require(grants.finish_write(owner, writer, true).is_error()
                && QDir(directory.path())
                    .entryList({ ".elytra-file-*" }, QDir::Files | QDir::Hidden)
                    .isEmpty(),
            "Windows navigation discards the temporary file and revokes its writer");
        require(grants.read(owner, file.token, 0, 1).is_error(),
            "Windows navigation revokes file grants");
        QTemporaryDir profile;
        QTemporaryDir unsafe_profile;
        require(
            profile.isValid() && unsafe_profile.isValid(), "Windows private filesystem profiles");
        auto profile_utf8 = QFileInfo(profile.path()).canonicalFilePath().toUtf8();
        StringView profile_path { profile_utf8.constData(), profile_utf8.size() };
        auto private_area = QDir(profile.path()).filePath("ElytraOriginFiles").toUtf8();
        grants.set_private_area(
            MUST(String::from_utf8(StringView(private_area.constData(), private_area.size()))));

        require(QDir(unsafe_profile.path()).mkdir("ElytraOriginFiles"),
            "create a private-area fixture with inherited permissions");
        auto unsafe_utf8 = QFileInfo(unsafe_profile.path()).canonicalFilePath().toUtf8();
        require(grants
                    .admit_private(
                        owner, StringView(unsafe_utf8.constData(), unsafe_utf8.size()), "bucket"sv)
                    .is_error(),
            "Windows refuses a preexisting unprotected private area");
        require(MUST(Grants::private_usage(profile_path, "unused"sv)) == 0
                && !QFileInfo::exists(QString::fromUtf8(private_area)),
            "Windows usage of an unused bucket does not create the backing area");

        auto bucket = MUST(grants.admit_private(owner, profile_path, "bucket"sv));
        auto private_file
            = MUST(grants.child(owner, bucket.token, "private.txt"sv, Grants::Kind::File, true));
        require(grants
                    .admit(owner, StringView(private_area.constData(), private_area.size()),
                        Grants::Kind::Directory)
                    .is_error(),
            "Windows native picker grants cannot enter private storage");

        Grants worker;
        auto same_location = MUST(worker.reopen_private(
            foreign, profile_path, "bucket"sv, { "private.txt"_string }, Grants::Kind::File));
        require(worker
                    .reopen_private(foreign, profile_path, "other-bucket"sv,
                        { "private.txt"_string }, Grants::Kind::File)
                    .is_error(),
            "Windows origin-private locators stay in their authenticated bucket");
        auto sync = MUST(grants.begin_sync(owner, private_file.token, true, true));
        require(worker.begin_write(foreign, same_location.token, false).is_error()
                && worker.begin_sync(foreign, same_location.token, false, false).is_error()
                && grants.remove(owner, bucket.token, "private.txt"sv, false).is_error(),
            "Windows exclusive sync access coordinates other brokers, streams and removal");
        require(grants.sync_write(foreign, sync, 0, "denied"sv.bytes()).is_error(),
            "Windows sync token is bound to the requesting document");
        MUST(grants.sync_write(owner, sync, 0, "private"sv.bytes()));
        MUST(grants.sync_write(owner, sync, 8, {}));
        MUST(grants.sync_flush(owner, sync));
        require(MUST(grants.sync_size(owner, sync)) == 8,
            "Windows empty positioned sync writes extend the file");
        auto sync_bytes = MUST(grants.sync_read(owner, sync, 0, 8));
        require(sync_bytes.bytes().slice(0, 7) == "private"sv.bytes() && sync_bytes[7] == 0,
            "Windows sync reads see writes and zero padding");
        require(grants.sync_write(owner, sync, 65 * 1024 * 1024, {}).is_error()
                && MUST(grants.sync_size(owner, sync)) == 8,
            "Windows empty positioned sync writes obey the quota and preserve the file on error");
        grants.close_sync(owner, sync);
        auto read_only_sync = MUST(worker.begin_sync(foreign, same_location.token, false, false));
        require(worker.sync_write(foreign, read_only_sync, 0, "denied"sv.bytes()).is_error(),
            "Windows read-only sync access refuses writes");
        worker.close_sync(foreign, read_only_sync);

        auto private_writer = MUST(worker.begin_write(foreign, same_location.token, false));
        require(worker.truncate(foreign, private_writer, 65 * 1024 * 1024).is_error(),
            "Windows rejects origin-private staged growth beyond the quota");
        MUST(worker.write(foreign, private_writer, 0, "modified"sv.bytes()));
        require(MUST(Grants::private_usage(profile_path, "bucket"sv)) == 16,
            "Windows usage includes staged and committed file bytes");
        MUST(worker.finish_write(foreign, private_writer, true));
        auto current = MUST(grants.read(owner, private_file.token, 0, 8));
        require(current.bytes() == "modified"sv.bytes()
                && MUST(Grants::private_usage(profile_path, "bucket"sv)) == 8,
            "Windows retained locators read the current entry and quota drops after close");
        MUST(grants.remove(owner, bucket.token, "private.txt"sv, false));
        require(worker.read(foreign, same_location.token, 0, 8).is_error(),
            "Windows retained locators detect deletion across brokers");

        QTemporaryDir saved_selection;
        require(saved_selection.isValid(), "create a directory for saved Windows handles");
        auto saved_root = QDir(saved_selection.path());
        require(saved_root.mkdir("selected"), "create the selected Windows directory");
        auto selected_path = saved_root.filePath("selected");
        auto selected_utf8 = selected_path.toUtf8();
        auto selected
            = MUST(grants.admit(owner, StringView(selected_utf8.constData(), selected_utf8.size()),
                Grants::Kind::Directory, true));
        auto selected_file
            = MUST(grants.child(owner, selected.token, "picked.txt"sv, Grants::Kind::File, true));
        MUST(grants.issue_native_reference(owner, selected_file, profile_path, "bucket"sv));
        auto file_reference = *selected_file.native_reference;
        require(file_reference.components.is_empty()
                && !file_reference.ticket.bytes_as_string_view().contains('/'),
            "saved Windows file handles carry an opaque ticket");
        require(worker
                    .reopen_native(
                        foreign, profile_path, "other-bucket"sv, file_reference, Grants::Kind::File)
                    .is_error(),
            "another origin cannot restore a Windows picker ticket");
        auto restored = MUST(worker.reopen_native(
            foreign, profile_path, "bucket"sv, file_reference, Grants::Kind::File));
        require(MUST(worker.permission(foreign, restored.token, false)) == "prompt"sv
                && worker.read(foreign, restored.token, 0, 1).is_error(),
            "restoring a Windows picker ticket alone grants no access");
        MUST(worker.set_read_permission(foreign, restored.token, true));
        MUST(worker.remember_permission(foreign, restored.token, profile_path, "bucket"sv, false));
        MUST(worker.remember_permission(foreign, restored.token, profile_path, "bucket"sv, false));

        Grants restarted;
        auto after_read = MUST(restarted.reopen_native(
            foreign, profile_path, "bucket"sv, file_reference, Grants::Kind::File));
        require(MUST(restarted.permission(foreign, after_read.token, false)) == "granted"sv
                && MUST(restarted.permission(foreign, after_read.token, true)) == "prompt"sv
                && restarted.begin_write(foreign, after_read.token, false).is_error(),
            "Windows read approval survives a broker restart independently of write approval");
        MUST(restarted.set_write_permission(foreign, after_read.token, true));
        MUST(restarted.remember_permission(
            foreign, after_read.token, profile_path, "bucket"sv, true));
        auto after_write = MUST(worker.reopen_native(
            foreign, profile_path, "bucket"sv, file_reference, Grants::Kind::File));
        auto saved_writer = MUST(worker.begin_write(foreign, after_write.token, false));
        MUST(worker.write(foreign, saved_writer, 0, "saved"sv.bytes()));
        MUST(worker.finish_write(foreign, saved_writer, true));
        auto after_save = MUST(restarted.reopen_native(
            foreign, profile_path, "bucket"sv, file_reference, Grants::Kind::File));
        require(MUST(restarted.read(foreign, after_save.token, 0, 5)).bytes() == "saved"sv.bytes(),
            "Windows picker tickets survive a staged save to the approved entry");

        MUST(grants.issue_native_reference(owner, selected, profile_path, "bucket"sv));
        auto directory_reference = *selected.native_reference;
        auto descendant
            = MUST(grants.child(owner, selected.token, "picked.txt"sv, Grants::Kind::File));
        auto descendant_reference = *descendant.native_reference;
        require(descendant_reference.ticket == directory_reference.ticket
                && descendant_reference.components.size() == 1,
            "Windows child handles retain the originating directory ticket");
        MUST(grants.remember_permission(owner, descendant.token, profile_path, "bucket"sv, false));
        auto child_read = MUST(restarted.reopen_native(
            foreign, profile_path, "bucket"sv, descendant_reference, Grants::Kind::File));
        auto parent_without_approval = MUST(restarted.reopen_native(
            foreign, profile_path, "bucket"sv, directory_reference, Grants::Kind::Directory));
        require(MUST(restarted.permission(foreign, child_read.token, false)) == "granted"sv
                && MUST(restarted.permission(foreign, parent_without_approval.token, false))
                    == "prompt"sv,
            "remembering a Windows child approval does not grant access to its parent");
        MUST(grants.remember_permission(owner, selected.token, profile_path, "bucket"sv, true));
        auto child_write = MUST(restarted.reopen_native(
            foreign, profile_path, "bucket"sv, descendant_reference, Grants::Kind::File));
        require(MUST(restarted.permission(foreign, child_write.token, true)) == "granted"sv,
            "remembered Windows directory approval applies to its descendants");
        auto outside_reference = directory_reference;
        outside_reference.components.append(".."_string);
        require(restarted
                    .reopen_native(foreign, profile_path, "bucket"sv, outside_reference,
                        Grants::Kind::Directory)
                    .is_error(),
            "Windows saved directory references refuse parent traversal");

        grants.revoke_all();
        worker.revoke_all();
        restarted.revoke_all();
        require(saved_root.rename("selected", "moved") && saved_root.mkdir("selected"),
            "replace the approved directory with a different Windows directory");
        QFile replacement(QDir(selected_path).filePath("picked.txt"));
        require(replacement.open(QIODevice::WriteOnly), "create file in the replacement directory");
        replacement.close();
        require(restarted
                    .reopen_native(
                        foreign, profile_path, "bucket"sv, file_reference, Grants::Kind::File)
                    .is_error()
                && restarted
                    .reopen_native(foreign, profile_path, "bucket"sv, directory_reference,
                        Grants::Kind::Directory)
                    .is_error(),
            "Windows picker tickets refuse a replacement directory at the same path");

        std::puts("PASS native Windows file grants, staged saves, private storage, and references");
    }
#else
    {
        using Grants = Firefly::FileAccessGrants;
        Grants::Document owner { 1, 1 };
        Grants::Document foreign { 1, 2 };
        unsigned grant_completions = 0;
        Vector<Grants::Handle> handles;
        auto grant_request = picker.request_grants(
            owner, select_folder, [&](ErrorOr<Vector<Grants::Handle>> result) {
                require(!result.is_error(), "native selection creates grants");
                handles = result.release_value();
                ++grant_completions;
            });
        require(!grant_request.is_error(), "native folder grant request");
        require(QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection), "grant accept");
        require(grant_completions == 1 && handles.size() == 1
                && handles.first().kind == Grants::Kind::Directory,
            "one document-scoped directory capability");
        auto& grants = picker.grants();
        auto token = handles.first().token;
        auto child = grants.child(owner, token, "ä selected.txt"sv, Grants::Kind::File);
        require(!child.is_error(), "open child relative to selected directory");
        auto child_token = child.value().token;
        auto part = grants.read(owner, child_token, 6, 64);
        require(!part.is_error() && part.value().size() == 4
                && memcmp(part.value().data(), "file", 4) == 0,
            "offset read from selected file");
        require(grants.read(foreign, child_token, 0, 1).is_error(), "foreign document rejected");
        require(grants.child(owner, token, "../outside"sv, Grants::Kind::File).is_error(),
            "directory traversal refused");
        require(grants.read(owner, child_token, 0, Grants::max_read_size + 1).is_error(),
            "read budget enforced");
        auto link = directory.filePath("alias.txt");
        require(QFile::link(path, link), "create symlink fixture");
        require(grants.child(owner, token, "alias.txt"sv, Grants::Kind::File).is_error(),
            "directory capability never follows a child symlink");
        auto cursor = grants.begin_iteration(owner, token);
        auto independent = grants.begin_iteration(owner, token);
        require(!cursor.is_error() && !independent.is_error(), "create independent iterators");
        require(grants.next_entries(foreign, cursor.value(), 1).is_error(),
            "foreign document cannot advance iterator");
        require(grants.next_entries(owner, cursor.value(), 0).is_error()
                && grants.next_entries(owner, cursor.value(), Grants::max_entries_per_page + 1)
                    .is_error(),
            "reject invalid batch sizes without consuming the cursor");
        auto first_page = grants.next_entries(owner, cursor.value(), 1);
        auto independent_page = grants.next_entries(owner, independent.value(), 1);
        require(!first_page.is_error() && !independent_page.is_error()
                && first_page.value().entries.size() == 1
                && independent_page.value().entries.size() == 1
                && first_page.value().entries.first().name
                    == independent_page.value().entries.first().name,
            "independent iterators start at the same entry");
        auto is_selected = [&](Grants::DirectoryEntry const& entry) {
            // Some native filesystems return canonically decomposed names.
            // Compare the display spelling, then verify the returned bytes work as a lookup.
            if (QString::fromUtf8(
                    entry.name.bytes_as_string_view().characters_without_null_termination(),
                    entry.name.byte_count())
                    .normalized(QString::NormalizationForm_C)
                != QString::fromUtf8("ä selected.txt"))
                return false;
            require(
                !grants.child(owner, token, entry.name.bytes_as_string_view(), Grants::Kind::File)
                    .is_error(),
                "enumerated name resolves using its original bytes");
            return true;
        };

        bool found_selected = is_selected(first_page.value().entries.first());
        auto last_page = grants.next_entries(owner, cursor.value(), Grants::max_entries_per_page);
        require(!last_page.is_error() && last_page.value().done, "enumeration reaches end");
        for (auto const& entry : last_page.value().entries) {
            require(entry.name != "alias.txt"sv && entry.name != "pipe"sv,
                "enumeration skips symlinks and special files");
            found_selected |= is_selected(entry);
        }

        require(found_selected, "enumeration includes regular files");
        require(grants.next_entries(owner, cursor.value(), 1).is_error(),
            "end of iteration releases the cursor");
        grants.close_iteration(owner, independent.value());
        require(grants.next_entries(owner, independent.value(), 1).is_error(),
            "explicit close releases the cursor");
        auto pending_cursor = grants.begin_iteration(owner, token);
        require(!pending_cursor.is_error(), "create cursor before navigation");
        auto moved = directory.filePath("renamed.txt");
        require(QFile::rename(path, moved), "rename selected file");
        QFile replacement(path);
        require(replacement.open(QIODevice::WriteOnly) && replacement.write("replacement") == 11,
            "replace old path");
        replacement.close();
        part = grants.read(owner, child_token, 6, 64);
        require(!part.is_error() && part.value().size() == 4
                && memcmp(part.value().data(), "file", 4) == 0,
            "an existing capability retains the selected descriptor");
        grants.release(foreign, child_token);
        require(!grants.read(owner, child_token, 0, 1).is_error(), "foreign release ignored");

        require(grants.child(owner, token, "refused.txt"sv, Grants::Kind::File, true).is_error(),
            "read-only directory cannot create entries");
        require(grants.remove(owner, token, "empty.txt"sv, false).is_error(),
            "read-only directory cannot remove entries");
        auto folder_bytes = directory.path().toUtf8();
        auto writable_directory
            = grants.admit(owner, StringView(folder_bytes.constData(), folder_bytes.size()),
                Grants::Kind::Directory, true);
        require(!writable_directory.is_error(), "create a writable directory capability");
        auto writable_token = writable_directory.value().token;
        require(grants.remove(foreign, writable_token, "empty.txt"sv, true).is_error(),
            "foreign document cannot remove entries");
        auto nested
            = grants.child(owner, writable_token, "nested"sv, Grants::Kind::Directory, true);
        require(!nested.is_error(), "create a child directory");
        auto nested_file
            = grants.child(owner, nested.value().token, "entry.txt"sv, Grants::Kind::File, true);
        require(!nested_file.is_error(), "create a child file");
        auto duplicate
            = grants.child(owner, nested.value().token, "entry.txt"sv, Grants::Kind::File);
        require(!duplicate.is_error(), "open the same child again");
        auto same = grants.is_same_entry(owner, nested_file.value().token, duplicate.value().token);
        require(
            !same.is_error() && same.value(), "compare separate descriptors for the same entry");
        auto relative = grants.resolve(owner, writable_token, nested_file.value().token);
        require(!relative.is_error() && relative.value().has_value()
                && relative.value()->size() == 2 && relative.value()->at(0) == "nested"sv
                && relative.value()->at(1) == "entry.txt"sv,
            "resolve path from the selected ancestor");

        auto outside = directory.filePath("outside");
        require(QDir().mkdir(outside), "create sibling outside the removal subtree");
        auto nested_link = directory.filePath("nested/link");
        require(QFile::link(outside, nested_link),
            "place a link to the sibling in the removal subtree");
        require(grants.remove(owner, writable_token, "nested"sv, false).is_error(),
            "nonrecursive removal refuses a nonempty directory");
        require(!grants.remove(owner, writable_token, "nested"sv, true).is_error()
                && QFileInfo::exists(outside) && !QFileInfo::exists(directory.filePath("nested")),
            "recursive removal unlinks the link and retains its target");

        QTemporaryDir profile;
        require(profile.isValid(), "prepare private native profile");
        auto profile_dir = QFileInfo(profile.path()).canonicalFilePath();
        auto profile_bytes = profile_dir.toUtf8();
        auto private_area = profile_dir + "/ElytraOriginFiles";
        auto private_bytes = private_area.toUtf8();
        grants.set_private_area(
            MUST(String::from_utf8(StringView(private_bytes.constData(), private_bytes.size()))));
        auto bucket = grants.admit_private(
            owner, StringView(profile_bytes.constData(), profile_bytes.size()), "fixture-bucket"sv);
        require(!bucket.is_error() && bucket.value().name.is_empty(), "create origin-private root");
        require(grants
                    .admit(owner, StringView(private_bytes.constData(), private_bytes.size()),
                        Grants::Kind::Directory, true)
                    .is_error(),
            "picker refuses a native path into the private backing area");
        auto private_file
            = grants.child(owner, bucket.value().token, "secret.txt"sv, Grants::Kind::File, true);
        require(!private_file.is_error(), "create file within private bucket");
        auto private_writer = grants.begin_write(owner, private_file.value().token, false);
        require(!private_writer.is_error(), "create private writer");
        require(grants.truncate(owner, private_writer.value(), 65 * 1024 * 1024).is_error(),
            "private bucket quota blocks sparse growth");
        require(!grants.finish_write(owner, private_writer.value(), false).is_error(),
            "release private writer after quota failure");
        auto sync = MUST(grants.begin_sync(owner, private_file.value().token, true, true));
        require(grants.begin_write(owner, private_file.value().token, false).is_error(),
            "exclusive sync handle excludes a staged writer");
        require(grants.begin_sync(owner, private_file.value().token, false, false).is_error(),
            "exclusive sync handle excludes other sync handles");
        require(grants.sync_read(foreign, sync, 0, 5).is_error(), "foreign sync lease rejected");
        require(grants.remove(owner, bucket.value().token, "secret.txt"sv, false).is_error(),
            "a locked private file cannot be removed");
        require(!grants.sync_write(owner, sync, 0, "secret"sv.bytes()).is_error(), "sync write");
        MUST(grants.sync_write(owner, sync, 9, {}));
        auto padding = MUST(grants.sync_read(owner, sync, 6, 4));
        require(padding.size() == 3 && padding[0] == 0 && padding[1] == 0 && padding[2] == 0,
            "empty positioned sync writes fill gaps with zeros");
        require(grants.sync_write(owner, sync, 65 * 1024 * 1024, {}).is_error()
                && MUST(grants.sync_size(owner, sync)) == 9,
            "empty positioned sync writes obey the quota and preserve the file on error");
        require(!grants.sync_truncate(owner, sync, 5).is_error(), "sync truncate");
        require(!grants.sync_flush(owner, sync).is_error(), "sync flush");
        require(MUST(grants.sync_size(owner, sync)) == 5, "sync size after truncate");
        auto synced = MUST(grants.sync_read(owner, sync, 1, 9));
        require(synced.bytes() == "ecre"sv.bytes(), "sync read respects offset and EOF");
        grants.close_sync(owner, sync);
        grants.close_sync(owner, sync);
        require(grants.sync_size(owner, sync).is_error(), "closed sync lease rejected");
        auto readonly = MUST(grants.begin_sync(owner, private_file.value().token, false, false));
        require(grants.sync_write(owner, readonly, 0, "x"sv.bytes()).is_error(),
            "read-only sync lease cannot write");
        grants.close_sync(owner, readonly);
        auto profile_path = StringView(profile_bytes.constData(), profile_bytes.size());
        require(MUST(Grants::private_usage(profile_path, "fixture-bucket"sv)) == 5,
            "origin-private estimate includes the committed file size");
        require(MUST(Grants::private_usage(profile_path, "unused-bucket"sv)) == 0,
            "estimate of an unused origin does not create or read another bucket");
        auto reopened = MUST(grants.reopen_private(foreign, profile_path, "fixture-bucket"sv,
            { "secret.txt"_string }, Grants::Kind::File));
        require(!grants.read(foreign, reopened.token, 0, 5).is_error(),
            "same bucket reopens a serialized location under a fresh document grant");
        require(grants.read(owner, reopened.token, 0, 5).is_error(),
            "restored grant belongs to the receiving document");
        require(grants
                    .reopen_private(owner, profile_path, "different-bucket"sv,
                        { "secret.txt"_string }, Grants::Kind::File)
                    .is_error(),
            "a different origin bucket cannot restore the file");
        require(grants
                    .reopen_private(owner, profile_path, "fixture-bucket"sv, { ".."_string },
                        Grants::Kind::Directory)
                    .is_error(),
            "reopening a serialized location rejects parent traversal");
        grants.release(foreign, reopened.token);

        Grants worker_grants;
        auto worker_file = MUST(worker_grants.reopen_private(foreign, profile_path,
            "fixture-bucket"sv, { "secret.txt"_string }, Grants::Kind::File));
        auto stale_writer = MUST(worker_grants.begin_write(foreign, worker_file.token, false));
        MUST(worker_grants.write(foreign, stale_writer, 0, "stale"sv.bytes()));

        auto replacement_writer
            = MUST(grants.begin_write(owner, private_file.value().token, false));
        MUST(grants.write(owner, replacement_writer, 0, "updated"sv.bytes()));
        MUST(grants.finish_write(owner, replacement_writer, true));
        require(worker_grants.finish_write(foreign, stale_writer, true).is_error(),
            "an outstanding writer cannot overwrite a replaced original");
        auto updated = MUST(worker_grants.read(foreign, worker_file.token, 0, 16));
        require(updated.bytes() == "updated"sv.bytes(),
            "an existing worker grant reads the replacement from an independent broker");

        auto worker_writer = MUST(worker_grants.begin_write(foreign, worker_file.token, true));
        MUST(worker_grants.write(foreign, worker_writer, 7, "!"sv.bytes()));
        MUST(worker_grants.finish_write(foreign, worker_writer, true));
        auto refreshed_sync
            = MUST(grants.begin_sync(owner, private_file.value().token, false, false));
        auto updated_sync = MUST(grants.sync_read(owner, refreshed_sync, 0, 16));
        require(updated_sync.bytes() == "updated!"sv.bytes(),
            "an existing sync grant opens the current file and keepExistingData copied its bytes");
        grants.close_sync(owner, refreshed_sync);

        auto selected_path = QFileInfo(moved).canonicalFilePath().toUtf8();
        auto selected_handle = MUST(grants.admit(owner,
            StringView(selected_path.constData(), selected_path.size()), Grants::Kind::File));
        require(
            !grants.issue_native_reference(owner, selected_handle, profile_path, "fixture-bucket"sv)
                .is_error(),
            "issue an origin-bound reference to the selected native file");
        require(selected_handle.native_reference.has_value(), "issue opaque native reference");
        auto const& reference = *selected_handle.native_reference;
        require(grants
                    .reopen_native(
                        foreign, profile_path, "different-bucket"sv, reference, Grants::Kind::File)
                    .is_error(),
            "native reference refuses a different origin bucket");
        auto restored = MUST(grants.reopen_native(
            foreign, profile_path, "fixture-bucket"sv, reference, Grants::Kind::File));
        require(MUST(grants.permission(foreign, restored.token, false)) == "prompt"sv
                && grants.read(foreign, restored.token, 0, 4).is_error(),
            "restored native location does not authorize disk access");
        require(!grants.set_read_permission(foreign, restored.token, true).is_error(),
            "approve access to restored native location");
        require(!grants.read(foreign, restored.token, 0, 4).is_error()
                && grants.begin_write(foreign, restored.token, false).is_error(),
            "read approval allows bytes but does not allow edits");
        require(!grants
                    .remember_permission(
                        foreign, restored.token, profile_path, "fixture-bucket"sv, false)
                    .is_error(),
            "record a browser-approved native read grant");
        auto after_reopen = MUST(grants.reopen_native(
            owner, profile_path, "fixture-bucket"sv, reference, Grants::Kind::File));
        require(MUST(grants.permission(owner, after_reopen.token, false)) == "granted"sv
                && MUST(grants.permission(owner, after_reopen.token, true)) == "prompt"sv,
            "native read decision persists without granting write permission");
        require(!grants.set_write_permission(owner, after_reopen.token, true).is_error()
                && !grants
                    .remember_permission(
                        owner, after_reopen.token, profile_path, "fixture-bucket"sv, true)
                    .is_error(),
            "record a browser-approved native write grant");
        auto writable_reopen = MUST(grants.reopen_native(
            foreign, profile_path, "fixture-bucket"sv, reference, Grants::Kind::File));
        auto durable_writer = MUST(grants.begin_write(foreign, writable_reopen.token, false));
        require(!grants.finish_write(foreign, durable_writer, false).is_error(),
            "remembered write opens a staged writer");
        require(!grants.remove(owner, bucket.value().token, "secret.txt"sv, false).is_error(),
            "remove private test file");
        auto removed_private = worker_grants.read(foreign, worker_file.token, 0, 16);
        require(removed_private.is_error() && removed_private.error().code() == ENOENT,
            "an existing private grant reports a removed entry");
        grants.set_private_area({});

        auto large_drop = picker.capture_drop(owner, { large, empty });
        require(large_drop.size() == 2 && !large_drop[0].has_file_snapshot()
                && !large_drop[0].is_dropped_directory() && large_drop[0].take_contents().is_empty()
                && large_drop[1].has_file_snapshot() && large_drop[1].take_contents().is_empty(),
            "a large drop carries only its file handle while a real empty file keeps its snapshot");
        auto decoded_large = MUST(round_trip_drop(large_drop[0]));
        auto decoded_empty = MUST(round_trip_drop(large_drop[1]));
        require(!decoded_large.has_file_snapshot() && decoded_empty.has_file_snapshot(),
            "IPC preserves whether the item has a legacy snapshot");
        auto large_grant
            = MUST(picker.redeem_drop(owner, *decoded_large.drop_ticket(), profile_path, {}));
        require(MUST(grants.file_version(owner, large_grant.token)).size
                == Firefly::FilePicker::max_file_bytes + 1,
            "a large drop grants the full file");
        grants.release(owner, large_grant.token);

        Web::HTML::SelectedFile misleading_hover { "hover.txt"_utf16, ByteBuffer {} };
        misleading_hover.set_drop_ticket({}, false, true);
        require(round_trip_drop(misleading_hover).is_error(), "hover cannot carry a file snapshot");
        Web::HTML::SelectedFile misleading_handle { "handle.txt"_utf16,
            MUST(ByteBuffer::copy("payload"sv.bytes())) };
        misleading_handle.set_drop_ticket(*decoded_large.drop_ticket(), false, false);
        require(round_trip_drop(misleading_handle).is_error(),
            "IPC refuses payload bytes on a handle-only item");

        require(QFile::resize(large, Firefly::FilePicker::max_file_bytes),
            "prepare files for the aggregate drop budget");
        auto aggregate_drop = picker.capture_drop(owner, { large, large, large, large, moved });
        require(aggregate_drop.size() == 5 && !aggregate_drop.last().has_file_snapshot(),
            "an ordinary file still receives a handle after the aggregate budget is exhausted");
        for (size_t i = 0; i < 4; ++i)
            require(aggregate_drop[i].has_file_snapshot(),
                "each file within the budget has a snapshot");
        auto deferred = MUST(
            picker.redeem_drop(owner, *aggregate_drop.last().drop_ticket(), profile_path, {}));
        auto deferred_bytes = MUST(grants.read(owner, deferred.token, 0, 5));
        require(deferred_bytes.bytes() == "hello"sv.bytes(),
            "the handle granted after aggregate exhaustion still reads the source");
        grants.release(owner, deferred.token);

        auto dropped = picker.capture_drop(owner, { moved, directory.path(), link });
        require(dropped.size() == 2 && !dropped[0].is_dropped_directory()
                && dropped[1].is_dropped_directory(),
            "native drop captures a regular file and directory and refuses a symlink");
        auto ticket = *dropped[0].drop_ticket();
        require(picker.redeem_drop(foreign, ticket, profile_path, {}).is_error()
                && picker.redeem_drop(owner, child_token, profile_path, {}).is_error(),
            "drop redemption rejects foreign documents and unrelated capabilities");
        auto dropped_file
            = MUST(picker.redeem_drop(owner, ticket, profile_path, "fixture-bucket"sv));
        auto another_drop
            = MUST(picker.redeem_drop(owner, ticket, profile_path, "fixture-bucket"sv));
        require(dropped_file.token != another_drop.token
                && MUST(grants.is_same_entry(owner, dropped_file.token, another_drop.token))
                && dropped_file.native_reference.has_value()
                && another_drop.native_reference.has_value()
                && dropped_file.native_reference->ticket == another_drop.native_reference->ticket,
            "repeated redemption creates independent grants with a shared durable reference");
        (void)picker.capture_drop(owner, {});
        require(picker.redeem_drop(owner, ticket, profile_path, {}).is_error(),
            "a later drop retires the previous ticket");
        grants.release(owner, dropped_file.token);
        require(!grants.read(owner, another_drop.token, 0, 16).is_error(),
            "an existing redeemed grant remains live until released");
        grants.release(owner, another_drop.token);

        auto save_path = directory.filePath("writable.txt");
        auto save_utf8 = save_path.toUtf8();
        auto save = grants.admit_save(owner, StringView(save_utf8.constData(), save_utf8.size()));
        require(!save.is_error(), "save selection creates a native file capability");
        auto save_token = save.value().token;
        require(!grants.read(owner, save_token, 0, 8).is_error(), "new save target is readable");
        require(
            grants.begin_write(owner, child_token, false).is_error(), "read grant cannot write");
        require(
            grants.begin_write(foreign, save_token, false).is_error(), "foreign writer rejected");
        auto writer = grants.begin_write(owner, save_token, false);
        require(!writer.is_error(), "create isolated writer");
        require(
            grants.begin_write(owner, save_token, false).is_error(), "one writer per capability");
        require(!grants.write(owner, writer.value(), 0, "hello world"sv.bytes()).is_error(),
            "staged write");
        require(!grants.write(owner, writer.value(), 6, "Elytra"sv.bytes()).is_error(),
            "positional overwrite");
        require(!grants.truncate(owner, writer.value(), 9).is_error(), "staged truncate");
        QFile saved(save_path);
        require(saved.open(QIODevice::ReadOnly) && saved.readAll().isEmpty(),
            "edits are invisible before close");
        saved.close();
        require(grants.finish_write(foreign, writer.value(), true).is_error(),
            "foreign close rejected");
        require(
            !grants.finish_write(owner, writer.value(), true).is_error(), "commit staged contents");
        require(
            saved.open(QIODevice::ReadOnly) && saved.readAll() == "hello Ely", "committed bytes");
        saved.close();
        part = grants.read(owner, save_token, 0, 64);
        require(!part.is_error() && part.value().bytes() == "hello Ely"sv.bytes(),
            "save capability follows its own committed replacement");

        writer = grants.begin_write(owner, save_token, true);
        require(!writer.is_error(), "copy an existing save target");
        require(
            !grants.write(owner, writer.value(), 8, "ytra"sv.bytes()).is_error(), "extend copy");
        require(
            !grants.finish_write(owner, writer.value(), true).is_error(), "commit copied contents");
        require(saved.open(QIODevice::ReadOnly) && saved.readAll() == "hello Elytra",
            "keepExistingData retains bytes");
        saved.close();

        writer = grants.begin_write(owner, save_token, false);
        require(!writer.is_error()
                && !grants.write(owner, writer.value(), 0, "discard"sv.bytes()).is_error(),
            "stage aborted writer");
        require(!grants.finish_write(owner, writer.value(), false).is_error(), "abort writer");
        require(saved.open(QIODevice::ReadOnly) && saved.readAll() == "hello Elytra",
            "abort preserves previous contents");
        saved.close();

        writer = grants.begin_write(owner, save_token, true);
        require(!writer.is_error()
                && !grants.write(owner, writer.value(), 0, "stale"sv.bytes()).is_error(),
            "stage a writer before an in-place edit");
        require(saved.open(QIODevice::WriteOnly) && saved.write("edited in place") == 15,
            "edit the destination in place while the writer is pending");
        saved.close();
        require(grants.finish_write(owner, writer.value(), true).is_error(),
            "close rejects publication over a newer version of the same file");
        require(saved.open(QIODevice::ReadOnly) && saved.readAll() == "edited in place",
            "conflict preserves the external edit");
        saved.close();
        writer = grants.begin_write(owner, save_token, true);
        require(!writer.is_error() && !grants.finish_write(owner, writer.value(), false).is_error(),
            "a conflict releases the writer so the application can retry");

        auto race_path = directory.filePath("race-save.txt");
        auto race_utf8 = race_path.toUtf8();
        auto race = grants.admit_save(owner, StringView(race_utf8.constData(), race_utf8.size()));
        require(!race.is_error(), "choose the original save destination");
        auto race_writer = grants.begin_write(owner, race.value().token, false);
        require(!race_writer.is_error(), "stage changes before replacing the destination");
        auto old_race_path = directory.filePath("old-race-save.txt");
        require(QFile::rename(race_path, old_race_path), "move the original save target");
        QFile new_race(race_path);
        require(new_race.open(QIODevice::WriteOnly) && new_race.write("replacement") == 11,
            "create an unrelated destination under the old name");
        new_race.close();
        require(grants.finish_write(owner, race_writer.value(), true).is_error(),
            "close refuses an externally replaced destination");
        require(new_race.open(QIODevice::ReadOnly) && new_race.readAll() == "replacement",
            "refused close preserves the replacement");
        new_race.close();
        require(grants.begin_write(owner, race.value().token, true).is_error(),
            "a new writer cannot start with an externally replaced destination");

        writer = grants.begin_write(owner, save_token, false);
        require(!writer.is_error(), "leave writer pending during navigation");

        grant_request = picker.request_grants(
            owner, select_folder, [&](ErrorOr<Vector<Grants::Handle>> result) {
                require(!result.is_error() && result.value().is_empty(), "cancel grants nothing");
                ++grant_completions;
            });
        require(!grant_request.is_error(), "admit pending grant prompt");
        picker.retire_document();
        require(grant_completions == 2, "navigation cancels the pending chooser once");
        require(grants.read(owner, child_token, 0, 1).is_error(), "navigation revokes file");
        require(grants.child(owner, token, "empty.txt"sv, Grants::Kind::File).is_error(),
            "navigation revokes directory");
        require(grants.next_entries(owner, pending_cursor.value(), 1).is_error(),
            "navigation revokes iteration");
        require(grants.finish_write(owner, writer.value(), true).is_error(),
            "navigation revokes writer");
        require(QDir(directory.path())
                    .entryList({ ".elytra-file-*" }, QDir::Files | QDir::Hidden)
                    .isEmpty(),
            "retired writers remove their temporary files");
        std::puts(
            "PASS document-bound save, positional write/truncate, commit, abort and retirement");
        std::puts("PASS document-bound descriptor grants, bounded reads and paging, navigation "
                  "revocation");
    }
#endif

    std::puts("PASS native folder and save modes with owned path completion");
    std::puts("PASS file picker: real hidden Qt accept/cancel/stale/destruction; "
              "binary/basename/type/FIFO/count/exact/overflow snapshot limits");
    return 0;
}
