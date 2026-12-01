/** Own one nonmodal chooser per view and retire it before navigation/crash/destruction. */
#include "Picker.h"
#include <AK/CharacterTypes.h>
#include <AK/ScopeGuard.h>
#include <LibCore/MimeData.h>
#include <QCheckBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHash>
#include <QMessageBox>
#include <QMimeDatabase>
#include <QWidget>

namespace Firefly {
namespace {
    QString text(Utf16String const& value)
    {
        auto bytes = value.to_byte_string();
        return QString::fromUtf8(bytes.characters(), bytes.length());
    }

    QString default_suffix(QStringList const& patterns)
    {
        for (auto const& pattern : patterns) {
            if (!pattern.startsWith("*.") || pattern.size() <= 2 || pattern.endsWith('.'))
                continue;
            auto suffix = pattern.sliced(2);
            if (suffix.section('.', -1).toLower() == "lnk"
                || suffix.section('.', -1).toLower() == "local")
                continue;
            bool simple = true;
            for (auto ch : suffix) {
                auto c = ch.unicode();
                if (c > 127
                    || (!is_ascii_alphanumeric(static_cast<char>(c)) && c != '.' && c != '+')) {
                    simple = false;
                    break;
                }
            }

            if (simple)
                return suffix;
        }

        return {};
    }

    void apply_name_filters(QFileDialog& dialog, FilePicker::Selection const& selection)
    {
        QStringList names;
        QString matching_filter;
        QHash<QString, QString> suffixes;
        bool saving = selection.mode == FilePicker::Mode::SaveFile;
        bool suggested_has_suffix = !QFileInfo(selection.suggested_name).suffix().isEmpty();
        for (auto const& filter : selection.name_filters) {
            auto display = filter.label + " (" + filter.patterns.join(' ') + ')';
            names.append(display);
            if (!saving)
                continue;
            suffixes.insert(display, default_suffix(filter.patterns));
            if (matching_filter.isEmpty() && suggested_has_suffix
                && QDir::match(filter.patterns, selection.suggested_name))
                matching_filter = display;
        }

        dialog.setNameFilters(names);
        if (!saving)
            return;
        if (!matching_filter.isEmpty())
            dialog.selectNameFilter(matching_filter);
        dialog.setDefaultSuffix(suffixes.value(dialog.selectedNameFilter()));
        QObject::connect(&dialog, &QFileDialog::filterSelected, &dialog,
            [&dialog, suffixes = move(suffixes)](
                QString const& selected) { dialog.setDefaultSuffix(suffixes.value(selected)); });
    }

    QString filters(Web::HTML::FileFilter const& accepted)
    {
        QStringList patterns;
        QMimeDatabase database;
        size_t inspected = 0;
        for (auto const& filter : accepted.filters) {
            if (++inspected > 64 || patterns.size() >= 64)
                break;
            filter.visit(
                [&](Web::HTML::FileFilter::Extension const& item) {
                    if (item.value.length_in_code_units() <= 256)
                        patterns.append("*." + text(item.value));
                },
                [&](Web::HTML::FileFilter::MimeType const& item) {
                    if (item.value.length_in_code_units() <= 256)
                        patterns.append(FilePicker::mime_patterns(database, text(item.value), 64));
                },
                [&](Web::HTML::FileFilter::FileType item) {
                    auto mime = item == Web::HTML::FileFilter::FileType::Audio ? "audio/*"
                        : item == Web::HTML::FileFilter::FileType::Image       ? "image/*"
                                                                               : "video/*";
                    patterns.append(FilePicker::mime_patterns(database, mime, 64));
                });
        }

        if (patterns.isEmpty())
            return "All files (*)";
        return "Accepted files (" + patterns.mid(0, 64).join(' ') + ");;All files (*)";
    }
}

QStringList FilePicker::mime_patterns(
    QMimeDatabase const& database, QString const& mime, qsizetype limit)
{
    if (limit <= 0)
        return {};
    if (mime == "*/*")
        return { "*" };

    auto add_common_pattern = [](QStringList& patterns, QString const& name) {
        auto bytes = name.toUtf8();
        auto extension = Core::common_extension_for_mime_type(
            { bytes.constData(), static_cast<size_t>(bytes.size()) });
        if (extension.has_value() && extension->starts_with('.'))
            patterns.append("*"
                + QString::fromUtf8(extension->characters_without_null_termination(),
                    static_cast<qsizetype>(extension->length())));
    };

    QStringList patterns;
    if (!mime.endsWith("/*")) {
        patterns = database.mimeTypeForName(mime).globPatterns();
        if (patterns.isEmpty())
            add_common_pattern(patterns, mime);
        return patterns.mid(0, limit);
    }

    // Reserve room for common web media formats even on a minimal Qt deployment or when
    // its MIME database supplies more glob patterns than the chooser can retain.
    auto prefix = mime.chopped(1);
    for (auto const* name : { "image/png", "image/jpeg", "image/gif", "image/webp", "image/avif",
             "image/svg+xml", "audio/mpeg", "audio/ogg", "audio/wav", "audio/flac", "video/mp4",
             "video/webm", "video/ogg" }) {
        auto common = QString::fromLatin1(name);
        if (common.startsWith(prefix))
            add_common_pattern(patterns, common);
    }

    for (auto const& type : database.allMimeTypes()) {
        if (type.name().startsWith(prefix))
            patterns.append(type.globPatterns());
    }

    patterns.removeDuplicates();
    return patterns.mid(0, limit);
}

FilePicker::FilePicker(QWidget& parent, Completion complete, Factory factory)
    : QObject(&parent)
    , m_parent(parent)
    , m_complete(move(complete))
    , m_factory(move(factory))
{
}

FilePicker::~FilePicker()
{
    m_path_completion = {};
    m_permission_completion = {};
    cancel();
}

void FilePicker::cancel()
{
    if (auto permission = m_permission_dialog) {
        m_permission_dialog = nullptr;
        auto complete = move(m_permission_completion);
        permission->reject();
        permission->deleteLater();
        if (complete)
            complete(false, false);
    }

    if (auto dialog = m_dialog) {
        m_dialog = nullptr;
        auto completion = move(m_path_completion);
        dialog->reject();
        dialog->deleteLater();
        if (completion)
            completion({});
    }
}

bool FilePicker::request_permission(QString const& origin, QString const& name, bool writable,
    bool can_remember, PermissionCompletion complete)
{
    if (!complete || m_dialog || m_permission_dialog)
        return false;

    auto action = writable ? "edit" : "read";
    auto* box = new QMessageBox(QMessageBox::Question, "Allow file access?",
        QString("Allow %1 to %2 %3?").arg(origin, action, name), QMessageBox::Yes | QMessageBox::No,
        &m_parent);
    m_permission_dialog = box;
    m_permission_completion = move(complete);
    if (can_remember)
        box->setCheckBox(new QCheckBox(QStringLiteral("Remember this permission"), box));
    box->setTextFormat(Qt::PlainText);
    box->setDefaultButton(QMessageBox::No);
    box->setAttribute(Qt::WA_DeleteOnClose);
    QObject::connect(box, &QDialog::finished, this, [this, box](int result) {
        if (m_permission_dialog != box)
            return;
        m_permission_dialog = nullptr;
        auto complete = move(m_permission_completion);
        auto granted = result == QMessageBox::Yes;
        complete(granted, granted && box->checkBox() && box->checkBox()->isChecked());
    });
    box->open();
    return true;
}

void FilePicker::retire_document()
{
    m_drop_grants.clear();
    m_drop_document = {};
    m_grants.revoke_all();
    cancel();
}

ErrorOr<void> FilePicker::request_grants(
    FileAccessGrants::Document document, Selection const& selection, GrantCompletion complete)
{
    if (!FileAccessGrants::supported())
        return Error::from_errno(ENOTSUP);
    if (!document.namespace_id || !document.local_id || !complete)
        return Error::from_errno(EINVAL);

    auto kind = selection.mode == Mode::Directory ? FileAccessGrants::Kind::Directory
                                                  : FileAccessGrants::Kind::File;
    bool admitted = request_selection(selection,
        [this, document, kind, save = selection.mode == Mode::SaveFile,
            writable = selection.writable_directory,
            complete = move(complete)](QStringList paths) mutable {
            auto issue_grants = [&]() -> ErrorOr<Vector<FileAccessGrants::Handle>> {
                if (paths.size() > static_cast<qsizetype>(max_files))
                    return Error::from_errno(E2BIG);
                Vector<FileAccessGrants::Handle> handles;
                TRY(handles.try_ensure_capacity(paths.size()));
                ArmedScopeGuard rollback = [&] {
                    for (auto const& handle : handles)
                        m_grants.release(document, handle.token);
                };

                for (auto const& path : paths) {
                    auto bytes = path.toUtf8();
                    StringView selected_path(bytes.constData(), bytes.size());
                    if (save)
                        handles.append(TRY(m_grants.admit_save(document, selected_path)));
                    else
                        handles.append(
                            TRY(m_grants.admit(document, selected_path, kind, writable)));
                }

                rollback.disarm();
                return handles;
            };

            complete(issue_grants());
        });
    if (!admitted)
        return Error::from_errno(EBUSY);
    return {};
}

void FilePicker::request(Web::HTML::FileFilter const& accepted, Web::HTML::AllowMultipleFiles mode)
{
    if (m_dialog) {
        cancel();
        return;
    }

    bool multiple = mode == Web::HTML::AllowMultipleFiles::Yes;
    auto selection = Selection {
        .mode = multiple ? Mode::OpenFiles : Mode::OpenFile,
        .accepted_types = accepted,
        .initial_directory = {},
        .suggested_name = {},
    };

    request_selection(selection, [this, multiple](QStringList paths) {
        Vector<Web::HTML::SelectedFile> files;
        auto selected = snapshot(paths, multiple);
        if (selected.is_error())
            warnln("Firefly file selection refused: {}", selected.error());
        else
            files = selected.release_value();
        if (m_complete)
            m_complete(move(files));
    });
}

bool FilePicker::request_selection(Selection const& selection, PathCompletion completion)
{
    if (m_dialog || m_permission_dialog || !completion)
        return false;
    auto const& name = selection.suggested_name;
    if (!name.isEmpty()
        && (selection.mode != Mode::SaveFile || name == "." || name == ".."
            || name.contains(QChar::Null) || name.contains('/') || name.contains('\\')
            || QFileInfo(name).fileName() != name))
        return false;

    auto* dialog = m_factory ? m_factory(&m_parent) : new QFileDialog(&m_parent);
    m_dialog = dialog;
    m_path_completion = move(completion);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    if (!selection.initial_directory.isEmpty())
        dialog->setDirectory(selection.initial_directory);
    switch (selection.mode) {
    case Mode::OpenFile:
        dialog->setWindowTitle("Select file");
        dialog->setFileMode(QFileDialog::ExistingFile);
        break;
    case Mode::OpenFiles:
        dialog->setWindowTitle("Select files");
        dialog->setFileMode(QFileDialog::ExistingFiles);
        break;
    case Mode::SaveFile:
        dialog->setWindowTitle("Save file");
        dialog->setAcceptMode(QFileDialog::AcceptSave);
        dialog->setFileMode(QFileDialog::AnyFile);
        break;
    case Mode::Directory:
        dialog->setWindowTitle(
            selection.writable_directory ? "Select folder to edit" : "Select folder");
        dialog->setFileMode(QFileDialog::Directory);
        dialog->setOption(QFileDialog::ShowDirsOnly);
        break;
    }

    if (selection.mode != Mode::Directory) {
        if (selection.name_filters.isEmpty())
            dialog->setNameFilter(filters(selection.accepted_types));
        else
            apply_name_filters(*dialog, selection);
    }

    if (!name.isEmpty())
        dialog->selectFile(name);

    auto multiple = selection.mode == Mode::OpenFiles;
    QObject::connect(dialog, &QDialog::finished, this,
        [this, dialog = QPointer<QFileDialog> { dialog }, multiple](int result) {
            if (!dialog || m_dialog != dialog)
                return;
            m_dialog = nullptr;
            auto completion = move(m_path_completion);
            auto paths = result == QDialog::Accepted ? dialog->selectedFiles() : QStringList {};
            if (!multiple && paths.size() != 1)
                paths.clear();
            completion(move(paths));
        });
    dialog->open();
    return true;
}
}
