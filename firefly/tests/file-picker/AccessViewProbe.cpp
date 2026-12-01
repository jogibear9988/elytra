/** Route trusted input and hidden Qt choices through the full production Firefly application. */
#include "native/qt/hub/Frontend.h"
#include <LibWebView/Application.h>
#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPointer>
#include <QTimer>
#include <QUrl>
#include <UI/Qt/WebContentView.h>

namespace {
class Fixture final : public QObject {
public:
    explicit Fixture(QObject* parent)
        : QObject(parent)
    {
        auto* timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [this] { click_ready_view(); });
        timer->start(20);
    }

    bool eventFilter(QObject* object, QEvent* event) override
    {
        if (event->type() == QEvent::Polish) {
            if (auto* widget = qobject_cast<QWidget*>(object); widget && widget->isWindow())
                widget->setAttribute(Qt::WA_DontShowOnScreen);
            if (auto* box = qobject_cast<QMessageBox*>(object);
                box && box->text().startsWith("Allow ")) {
                box->setOption(QMessageBox::Option::DontUseNativeDialog);
                ++m_permission_prompts;
                auto decision = m_permission_prompts == 3 || m_permission_prompts == 5
                    ? QMessageBox::No
                    : QMessageBox::Yes;
                QTimer::singleShot(0, box, [box, decision] {
                    if (decision == QMessageBox::Yes && box->checkBox()
                        && box->text().contains(" to read "))
                        box->checkBox()->setChecked(true);
                    box->button(decision)->click();
                });
            }
        }

        if (event->type() != QEvent::Show)
            return false;
        auto* dialog = qobject_cast<QFileDialog*>(object);
        if (!dialog || dialog->property("fileAccessProbeHandled").toBool())
            return false;
        dialog->setProperty("fileAccessProbeHandled", true);
        auto const index = ++m_dialogs;
        // The first chooser stays open beyond Ladybird's five-second activation timeout.
        auto const delay_ms = index == 1 ? 5500 : 0;
        QTimer::singleShot(
            delay_ms, dialog, [dialog = QPointer { dialog }, title = m_last_title, index] {
                if (!dialog)
                    return;
                if (title.starts_with("PICKER_READY_picker-"sv)) {
                    bool expect_remembered = title.is_one_of(
                        "PICKER_READY_picker-recall"sv, "PICKER_READY_picker-private"sv);
                    auto expected = expect_remembered
                        ? qEnvironmentVariable("ELYTRA_TEST_OPEN_DIRECTORY")
                        : QDir::homePath();
                    if (dialog->directory().canonicalPath() != QDir(expected).canonicalPath())
                        qFatal("Incorrect initial directory for %s", title.characters());

                    if (title != "PICKER_READY_picker-seed"sv) {
                        dialog->reject();
                        return;
                    }

                    dialog->selectFile(qEnvironmentVariable("ELYTRA_TEST_OPEN_FILE"));
                    QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection);
                    return;
                }

                switch (index) {
                case 1:
                    if (dialog->nameFilters().size() != 2
                        || !dialog->nameFilters().at(1).contains("*.png")) {
                        qFatal("The native image wildcard did not produce a PNG filter");
                    }

                    dialog->selectFile(qEnvironmentVariable("ELYTRA_TEST_OPEN_FILE"));
                    break;
                case 2:
                case 5:
                case 6:
                case 7:
                    dialog->selectFile(qEnvironmentVariable("ELYTRA_TEST_OPEN_DIRECTORY"));
                    break;
                case 3: {
                    auto paths = dialog->selectedFiles();
                    auto expected = QFileInfo(qEnvironmentVariable("ELYTRA_TEST_SAVE_FILE"));
                    if (dialog->defaultSuffix() != "txt" || paths.size() != 1
                        || QFileInfo(paths[0]).fileName() != expected.fileName()
                        || QFileInfo(paths[0]).dir().canonicalPath()
                            != expected.dir().canonicalPath()) {
                        qFatal("Incorrect save suggestion (suffix=%s, paths=%s)",
                            qPrintable(dialog->defaultSuffix()), qPrintable(paths.join(", ")));
                    }

                    break;
                }

                case 4: {
                    auto expected = QDir(qEnvironmentVariable("ELYTRA_TEST_OPEN_DIRECTORY"));
                    if (dialog->directory().canonicalPath() != expected.canonicalPath())
                        qFatal(
                            "A cloned file handle did not open the native chooser in its parent");
                    dialog->reject();
                    return;
                }

                default:
                    dialog->reject();
                    return;
                }

                QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection);
            });
        return false;
    }

private:
    void click_ready_view()
    {
        for (auto* widget : QApplication::allWidgets()) {
            auto* view = qobject_cast<Ladybird::WebContentView*>(widget);
            if (!view)
                continue;
            auto canonical = Firefly::HubFrontend::canonical_view(*view);
            if (!canonical.has_value())
                continue;
            auto title = canonical->title().to_byte_string();
            if (title == "DROP_READY"sv && !m_dropped) {
                m_dropped = true;
                send_native_drop(*view);
                continue;
            }

            if (title == "PASS_FILE_ACCESS_IPC"sv) {
                // Enable the GC hook for the later partition test only. It also bypasses
                // the browser's trusted input checks, which the picker test exercises.
                WebView::Application::web_content_options().expose_internals_object
                    = WebView::ExposeInternalsObject::Yes;
                canonical->run_javascript("document.title = 'PASS_FILE_ACCESS_PROBE_READY'"_string);
                continue;
            }

            if (!title.starts_with("PICKER_READY_"sv) || title == m_last_title)
                continue;

            m_last_title = move(title);
            QPointF position(90, 40);
            auto global = view->mapToGlobal(position.toPoint());
            QMouseEvent press(QEvent::MouseButtonPress, position, global, Qt::LeftButton,
                Qt::LeftButton, Qt::NoModifier);
            QMouseEvent release(QEvent::MouseButtonRelease, position, global, Qt::LeftButton,
                Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(view, &press);
            QCoreApplication::sendEvent(view, &release);
        }
    }

    static void send_native_drop(Ladybird::WebContentView& view)
    {
        QMimeData mime;
        QList<QUrl> urls { QUrl::fromLocalFile(qEnvironmentVariable("ELYTRA_TEST_OPEN_FILE")),
            QUrl::fromLocalFile(qEnvironmentVariable("ELYTRA_TEST_OPEN_DIRECTORY")) };
        auto large_file = qEnvironmentVariable("ELYTRA_TEST_LARGE_DROP");
        if (!large_file.isEmpty())
            urls.append(QUrl::fromLocalFile(large_file));
        mime.setUrls(urls);
        QPoint position(90, 40);
        QDragEnterEvent enter(position, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QDragMoveEvent move(position, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QDropEvent drop(position, Qt::CopyAction, &mime, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&view, &enter);
        QCoreApplication::sendEvent(&view, &move);
        QCoreApplication::sendEvent(&view, &drop);
    }

    bool m_dropped { false };
    ByteString m_last_title;
    unsigned m_dialogs { 0 };
    unsigned m_permission_prompts { 0 };
};

void begin_file_access_probe()
{
    if (!qEnvironmentVariableIsSet("ELYTRA_TEST_OPEN_FILE"))
        return;
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    auto* application = QCoreApplication::instance();
    application->installEventFilter(new Fixture(application));
}
}

Q_COREAPP_STARTUP_FUNCTION(begin_file_access_probe)
