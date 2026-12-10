#include "manager.hpp"
#include "history_graph.hpp"
#include "settings.hpp"
#include "phrase_table.hpp"
#include "phrase_list.hpp"
#include "host_settings.hpp"
#include "controls.hpp"
#include "appearance.hpp"
#include "guide.hpp"
#include "guide_illustration.hpp"
#include "setup_wizard.hpp"
#include <QWheelEvent>
#include <QScopeGuard>
#include <unistd.h>
#include <QAbstractItemView>
#include <QVBoxLayout>
#include <QScrollBar>
#include "config/config.hpp"
#include "phrase_override/phrase_override_store.hpp"
#include "training/commit_store.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFrame>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalSpy>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QGraphicsScene>
#include <QGraphicsItem>
#include <QGraphicsPathItem>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QSpinBox>
#include <QTabWidget>
#include <QStackedWidget>
#include <QPlainTextEdit>
#include <QCryptographicHash>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QScopeGuard>
#include <sqlite3.h>
#include <cstring>
#include <memory>

using llavon::lora::Backend;
using llavon::lora::Manager;
using llavon::lora::UpdatePreparation;

class NativeTests final : public QObject {
    Q_OBJECT
private slots:
    void encryptedReviewAndActions();
    void jobsAndErrors();
    void jobLogFollowing();
    void realTraining();
    void historyGraphInteractions();
    void legacyRunKeepsItsBaseModel();
    void unifiedSettings();
    void pageLaunchRouting();
    void updateReplacementSafety();
    void deferredPhrasePage();
    void settingsWithoutTrainingBackend();
    void deferredSettingGroups();
    void settingsPresets();
    void settingsAutosaveFailure();
    void setupWizard();
    void lookSwitching();
    void guideIllustrations();
    void guideDetailTopics();
    void quietInterface();
    void phraseEmptyDiscovery();
    void phraseLookup();
    void appearanceChanges();
    void hostSettingsMigration();
    void controlInteractions();
};

namespace {
class Environment final {
public:
    Environment(const char* name, const QByteArray& value) : name_(name), old_(qgetenv(name)), existed_(qEnvironmentVariableIsSet(name)) { qputenv(name, value); }
    ~Environment() { if (existed_) qputenv(name_.constData(), old_); else qunsetenv(name_.constData()); }
private:
    QByteArray name_, old_;
    bool existed_;
};
template<class Widget>
Widget* widget(Manager& window, const char* name) {
    auto* result = window.findChild<Widget*>(name);
    if (!result) qFatal("Missing widget: %s", name);
    return result;
}
void click(Manager& window, const char* name) { QTest::mouseClick(widget<QPushButton>(window, name), Qt::LeftButton); }
QFrame* phraseRow(QWidget& window, int index) {
    for (auto* row : window.findChildren<QFrame*>("phraseRow"))
        if (row->property("phraseIndex").toInt() == index) return row;
    qFatal("Missing phrase row %d", index);
}
void capture(QWidget& window, const QString& name) {
    const auto directory = qEnvironmentVariable("LLAVON_UI_CAPTURE_DIR");
    if (directory.isEmpty()) return;
    QDir().mkpath(directory);
    QTest::qWait(150);
    if (!window.grab().save(directory + "/" + name + ".png")) qFatal("Cannot save UI capture");
}
}

void NativeTests::encryptedReviewAndActions() {
    QTemporaryDir directory; QVERIFY(directory.isValid());
    Environment config("XDG_CONFIG_HOME", (directory.path() + "/config").toUtf8());
    Environment assets("LLAVON_IME_LORA_ASSETS_DIR", (directory.path() + "/assets").toUtf8());
    Backend backend(LLAVON_NATIVE_BACKEND, {"--state-dir", directory.path(), "--cli", LLAVON_TEST_CLI});
    Manager window(&backend); window.show();
    QSignalSpy ready(&window, &Manager::refreshed);
    QSignalSpy errors(&backend, &Backend::error);
    backend.start();
    QTRY_VERIFY_WITH_TIMEOUT(ready.count() > 0, 10000);
    capture(window, "01-first-run");
    widget<QLineEdit>(window, "reviewPassword")->setText("test-password");
    widget<QLineEdit>(window, "confirmation")->setText("different");
    click(window, "setup");
    QTRY_VERIFY(errors.count() == 1);
    QVERIFY(errors.last().first().toString().contains(QStringLiteral("不同")));
    widget<QLineEdit>(window, "reviewPassword")->setText("test-password");
    widget<QLineEdit>(window, "confirmation")->setText("test-password");
    click(window, "setup");
    QTRY_VERIFY_WITH_TIMEOUT(widget<QPushButton>(window, "unlock")->isVisible(), 10000);
    using namespace ime::unix_service;
    {
        CommitStore store((directory.path() + "/commits.sqlite3").toStdString());
        protocol::RecordCommitRequest request;
        request.source_id[0] = 0x31;
        const QList<std::u16string> answers{u"你好", u"早安", u"工作", u"明天"};
        const QList<std::vector<protocol::CommitEntry>> readings{
            {{u"ㄋㄧˇ", U'你', false}, {u"ㄏㄠˇ", U'好', true}},
            {{u"ㄗㄠˇ", U'早', true}, {u"ㄢ", U'安', false}},
            {{u"ㄍㄨㄥ", U'工', false}, {u"ㄗㄨㄛˋ", U'作', false}},
            {{u"ㄇㄧㄥˊ", U'明', true}, {u"ㄊㄧㄢ", U'天', false}}};
        for (int i = 0; i < 24; ++i) {
            request.event_id[0] = static_cast<std::uint8_t>(i + 1);
            request.source_id[0] = static_cast<std::uint8_t>(i + 1);
            request.context = u"這是原生介面驗證用的測試資料。";
            request.answer = answers[i % 4]; request.entries = readings[i % 4];
            QVERIFY(store.record(request));
        }
        QCOMPARE(store.flush_staged(true), std::size_t(24));
    }
    window.refresh();
    auto* table = widget<QTableWidget>(window, "records");
    QTRY_COMPARE(table->rowCount(), 20);
    QVERIFY(table->item(0, 1)->text().contains(QStringLiteral("加密")));
    capture(window, "02-locked");
    widget<QLineEdit>(window, "reviewPassword")->setText("wrong-password"); click(window, "unlock");
    QTRY_COMPARE(errors.count(), 2);
    QVERIFY(table->item(0, 1)->text().contains(QStringLiteral("加密")));
    // The failure is reported beside the password field, which gets focus back.
    auto* credentialError = widget<QLabel>(window, "credentialError");
    QTRY_VERIFY(credentialError->isVisible()); QVERIFY(!credentialError->text().isEmpty());
    QVERIFY(widget<QLineEdit>(window, "reviewPassword")->hasFocus());
    widget<QLineEdit>(window, "reviewPassword")->setText("test-password"); click(window, "unlock");
    QTRY_VERIFY_WITH_TIMEOUT(!table->item(0, 1)->text().contains(QStringLiteral("加密")), 10000);
    QVERIFY(!credentialError->isVisible());
    capture(window, "03-records");
    click(window, "next"); QTRY_COMPARE(table->rowCount(), 4);
    click(window, "previous"); QTRY_COMPARE(table->rowCount(), 20);
    widget<QCheckBox>(window, "manualView")->setChecked(true);
    QTRY_COMPARE(table->rowCount(), 18);
    widget<QCheckBox>(window, "manualView")->setChecked(false);
    QTRY_COMPARE(table->rowCount(), 20);
    table->selectRow(0); QVERIFY(widget<QPushButton>(window, "exclude")->isEnabled());
    const auto removedId = table->item(0, 0)->data(Qt::UserRole).toString();
    click(window, "exclude");
    QTRY_VERIFY(table->item(0, 0)->data(Qt::UserRole).toString() != removedId);
    widget<QComboBox>(window, "recordFilter")->setCurrentIndex(2);
    QTRY_COMPARE(table->rowCount(), 1);
    QCOMPARE(table->item(0, 0)->data(Qt::UserRole).toString(), removedId);
    table->selectRow(0); QVERIFY(!widget<QPushButton>(window, "delete")->isEnabled());
    widget<QComboBox>(window, "recordFilter")->setCurrentIndex(0);
    QTRY_COMPARE(table->rowCount(), 20);
    click(window, "lock");
    QTRY_VERIFY(table->item(0, 1)->text().contains(QStringLiteral("加密")));
    click(window, "recording");
    QTRY_COMPARE(widget<QPushButton>(window, "recording")->text(), QStringLiteral("恢復收集"));
    click(window, "recording");
    QTRY_COMPARE(widget<QPushButton>(window, "recording")->text(), QStringLiteral("暫停收集"));
    table->selectRow(0);
    const auto deletedId = table->item(0, 0)->data(Qt::UserRole).toString();
    QTimer::singleShot(100, [] {
        auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!dialog) qFatal("Delete confirmation did not open");
        dialog->button(QMessageBox::Yes)->click();
    });
    click(window, "delete");
    QTRY_VERIFY(table->item(0, 0)->data(Qt::UserRole).toString() != deletedId);
    window.showPage("training");
    capture(window, "04-training");
    QVERIFY(!widget<QPushButton>(window, "startTraining")->isEnabled());
    widget<QComboBox>(window, "strength")->setCurrentIndex(4);
    QVERIFY(widget<QLineEdit>(window, "rank")->isVisible());
    widget<QComboBox>(window, "strength")->setCurrentIndex(0);
    window.showPage("history");
    capture(window, "05-history-empty");
    QCOMPARE(widget<llavon::lora::HistoryGraph>(window, "history")->nodeCount(), 1);
    bool forgot = false;
    backend.request("/api/protection", {{"action", "forget"}}, [&forgot](const QJsonValue& response) {
        forgot = response.toObject().value("ok").toBool();
    }, true);
    QTRY_VERIFY(forgot);
    window.refresh();
    QTRY_COMPARE(table->rowCount(), 0);
    QCOMPARE(errors.count(), 2);
}

void NativeTests::jobsAndErrors() {
    QTemporaryDir directory; QVERIFY(directory.isValid());
    Environment config("XDG_CONFIG_HOME", (directory.path() + "/config").toUtf8());
    Environment assets("LLAVON_IME_LORA_ASSETS_DIR", (directory.path() + "/assets").toUtf8());
    // A controlled external CLI tests process-group cancellation and reporting.
    // No downloads or GPU workloads are needed to exercise the real job runner.
    const auto cli = directory.path() + "/cli";
    QFile file(cli); QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("#!/bin/sh\ncase \"$1\" in\nfetch-model) echo downloading; sleep 30;;\ncheck-model) echo update-available=false;;\n*) echo deliberate-test-error >&2; exit 7;;\nesac\n");
    file.close(); QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    Backend backend(LLAVON_NATIVE_BACKEND, {"--state-dir", directory.path(), "--cli", cli});
    Manager window(&backend); window.show();
    QSignalSpy ready(&window, &Manager::refreshed); QSignalSpy errors(&backend, &Backend::error);
    QSignalSpy deferredUpdate(&window, &Manager::deferredUpdateReady);
    backend.start(); QTRY_VERIFY(ready.count() > 0);
    window.showPage("training");
    click(window, "fetch"); QTRY_VERIFY(widget<QPushButton>(window, "cancelJob")->isEnabled());
    auto replacement = UpdatePreparation::Ready;
    bool replacementAnswered = false;
    window.prepareForUpdate([&](UpdatePreparation result) { replacement = result; replacementAnswered = true; });
    QVERIFY(replacementAnswered); QCOMPARE(replacement, UpdatePreparation::Deferred);
    QVERIFY(!widget<QPushButton>(window, "fetch")->isEnabled());
    capture(window, "06-download-running");
    click(window, "cancelJob");
    QTRY_VERIFY_WITH_TIMEOUT(!widget<QPushButton>(window, "cancelJob")->isEnabled(), 10000);
    QTRY_COMPARE_WITH_TIMEOUT(deferredUpdate.count(), 1, 10000);
    click(window, "installTrainer");
    QTRY_VERIFY_WITH_TIMEOUT(widget<QLabel>(window, "notice")->text().contains(QStringLiteral("失敗")), 10000);
    capture(window, "07-job-failed");
    backend.request("/api/use-model", {{"id", "invalid"}}, {}, true);
    QTRY_COMPARE(errors.count(), 1);
    QVERIFY(errors.last().first().toString().contains("invalid"));
}

void NativeTests::jobLogFollowing() {
    QTemporaryDir directory; QVERIFY(directory.isValid());
    Environment config("XDG_CONFIG_HOME", (directory.path() + "/config").toUtf8());
    Environment assets("LLAVON_IME_LORA_ASSETS_DIR", (directory.path() + "/assets").toUtf8());
    const auto cli = directory.path() + "/streaming-cli";
    QFile executable(cli); QVERIFY(executable.open(QIODevice::WriteOnly));
    executable.write(QStringLiteral("#!/bin/sh\n"
        "[ \"$1\" = fetch-model ] || exit 0\n"
        "i=1; while [ $i -le 120 ]; do echo \"step-$i\"; i=$((i + 1)); done\n"
        "while [ ! -f '%1/continue1' ]; do sleep 0.05; done\n"
        "echo step-121\n"
        "while [ ! -f '%1/continue2' ]; do sleep 0.05; done\n"
        "echo step-122\n").arg(directory.path()).toUtf8());
    executable.close(); QVERIFY(executable.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    Backend backend(LLAVON_NATIVE_BACKEND, {"--state-dir", directory.path(), "--cli", cli});
    Manager window(&backend); window.show();
    QSignalSpy ready(&window, &Manager::refreshed); backend.start(); QTRY_VERIFY(ready.count() > 0);
    window.showPage("training"); click(window, "fetch");
    auto* log = widget<QPlainTextEdit>(window, "jobLog"); auto* scroll = log->verticalScrollBar();
    QTRY_VERIFY_WITH_TIMEOUT(log->toPlainText().contains("step-120"), 10000);
    QVERIFY(scroll->maximum() > 0); QTRY_COMPARE(scroll->value(), scroll->maximum());
    // Reviewing/copying an earlier line must not be pulled to the newest output.
    QTextCursor selection(log->document()); selection.setPosition(0); selection.setPosition(6, QTextCursor::KeepAnchor);
    log->setTextCursor(selection); scroll->setValue(0);
    const auto selected = log->textCursor().selectedText();
    QFile first(directory.path() + "/continue1"); QVERIFY(first.open(QIODevice::WriteOnly)); first.close();
    window.refresh(); QTRY_VERIFY_WITH_TIMEOUT(log->toPlainText().contains("step-121"), 10000);
    QCOMPARE(scroll->value(), 0); QCOMPARE(log->textCursor().selectedText(), selected);
    // Returning to the bottom resumes following, including the completion line.
    scroll->setValue(scroll->maximum());
    QFile second(directory.path() + "/continue2"); QVERIFY(second.open(QIODevice::WriteOnly)); second.close();
    window.refresh(); QTRY_VERIFY_WITH_TIMEOUT(log->toPlainText().contains("step-122"), 10000);
    QTRY_COMPARE(scroll->value(), scroll->maximum());
    QTRY_VERIFY_WITH_TIMEOUT(!widget<QPushButton>(window, "cancelJob")->isEnabled(), 10000);
}

void NativeTests::realTraining() {
    const auto source = qEnvironmentVariable("LLAVON_UI_REAL_ASSETS");
    const auto trainer = qEnvironmentVariable("LLAVON_UI_REAL_TRAINER");
    if (source.isEmpty() || trainer.isEmpty()) QSKIP("Set LLAVON_UI_REAL_ASSETS and LLAVON_UI_REAL_TRAINER to opt in to a real one-step training run");
    QTemporaryDir directory; QVERIFY(directory.isValid());
    const auto assetsPath = directory.path() + "/assets";
    QVERIFY(QDir().mkpath(assetsPath));
    QFile revisionFile(source + "/current.revision"); QVERIFY(revisionFile.open(QIODevice::ReadOnly));
    const auto revision = QString::fromUtf8(revisionFile.readAll()).trimmed(); QCOMPARE(revision.size(), 40);
    QVERIFY(QFile::copy(source + "/current.revision", assetsPath + "/current.revision"));
    QVERIFY(QFile::link(source + "/" + revision, assetsPath + "/" + revision));
    Environment config("XDG_CONFIG_HOME", (directory.path() + "/config").toUtf8());
    Environment assets("LLAVON_IME_LORA_ASSETS_DIR", assetsPath.toUtf8());
    Environment trainerOverride("LLAVON_IME_LORA_CLI_PATH", trainer.toUtf8());
    {
        using namespace ime::unix_service;
        CommitStore store((directory.path() + "/commits.sqlite3").toStdString());
        store.configure_password("test-password");
        protocol::RecordCommitRequest request;
        request.event_id[0] = 1; request.source_id[0] = 1;
        request.context = u"早安"; request.answer = u"你好";
        request.entries = {{u"ㄋㄧˇ", U'你', false}, {u"ㄏㄠˇ", U'好', true}};
        QVERIFY(store.record(request)); QCOMPARE(store.flush_staged(true), std::size_t(1));
    }
    Backend backend(LLAVON_NATIVE_BACKEND, {"--state-dir", directory.path(), "--cli", LLAVON_TEST_CLI, "--tables-dir", LLAVON_TEST_TABLES});
    Manager window(&backend); window.show();
    QSignalSpy ready(&window, &Manager::refreshed); QSignalSpy errors(&backend, &Backend::error);
    backend.start(); QTRY_VERIFY_WITH_TIMEOUT(ready.count() > 0, 10000);
    window.showPage("training");
    QVERIFY(widget<QPushButton>(window, "startTraining")->isEnabled());
    widget<QComboBox>(window, "strength")->setCurrentIndex(4);
    widget<QLineEdit>(window, "max-steps")->setText("1");
    widget<QLineEdit>(window, "max-seq-length")->setText("32");
    widget<QLineEdit>(window, "device")->setText("cpu");
    widget<QCheckBox>(window, "stabilize")->setChecked(false);
    widget<QLineEdit>(window, "trainPassword")->setText("test-password");
    // The count is computed through the real CLI before this confirmation.
    QTimer confirmation;
    confirmation.setInterval(50);
    connect(&confirmation, &QTimer::timeout, this, [&confirmation] {
        auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (dialog) { confirmation.stop(); dialog->button(QMessageBox::Yes)->click(); }
    });
    confirmation.start(); click(window, "startTraining");
    QTRY_VERIFY_WITH_TIMEOUT(widget<QPushButton>(window, "cancelJob")->isEnabled(), 20000);
    capture(window, "08-real-training-running");
    QTRY_VERIFY_WITH_TIMEOUT(!widget<QPushButton>(window, "cancelJob")->isEnabled(), 240000);
    QCOMPARE(errors.count(), 0);
    QVERIFY2(widget<QLabel>(window, "notice")->text().contains(QStringLiteral("已完成")), qPrintable(widget<QLabel>(window, "notice")->text()));
    window.showPage("history");
    auto* history = widget<llavon::lora::HistoryGraph>(window, "history");
    QTRY_COMPARE(history->nodeCount(), 2);
    QString runId;
    for (const auto* item : history->scene()->items())
        if (item->data(0).isValid() && item->data(0).toString() != "base") runId = item->data(0).toString();
    QVERIFY(!runId.isEmpty()); history->selectRun(runId);
    capture(window, "09-real-training-history");
    click(window, "setBase");
    QCOMPARE(widget<QComboBox>(window, "trainingBase")->currentData().toString(), runId);
    window.showPage("history");
    click(window, "applyModel");
    bool applied = false;
    backend.request("/api/state", {}, [&applied](const QJsonValue& response) { applied = !response.toObject().value("active_model_path").toString().isEmpty(); });
    QTRY_VERIFY(applied);
    history->selectRun("base"); click(window, "applyModel");
    bool reverted = false;
    backend.request("/api/state", {}, [&reverted](const QJsonValue& response) { reverted = response.toObject().value("active_model_path").toString().isEmpty(); });
    QTRY_VERIFY(reverted);
    QCOMPARE(errors.count(), 0);
}

void NativeTests::historyGraphInteractions() {
    QTemporaryDir directory; QVERIFY(directory.isValid());
    Environment config("XDG_CONFIG_HOME", (directory.path() + "/config").toUtf8());
    Environment assets("LLAVON_IME_LORA_ASSETS_DIR", (directory.path() + "/assets").toUtf8());
    // A branched history fixture goes through the actual backend/database.
    // No user's records, models or settings are involved.
    sqlite3* db = nullptr;
    QCOMPARE(sqlite3_open((directory.path() + "/commits.sqlite3").toUtf8().constData(), &db), SQLITE_OK);
    const char* sql = R"SQL(
        CREATE TABLE lora_runs(id INTEGER PRIMARY KEY, completed_at TEXT, record_count INTEGER,
          model_path TEXT, adapter_path TEXT, base_revision TEXT, base_model_fingerprint TEXT,
          optimizer_steps INTEGER, rank INTEGER, alpha INTEGER, dropout REAL,
          target_modules TEXT, cumulative_record_count INTEGER, parent_id INTEGER, training_request_json TEXT);
        CREATE TABLE lora_base_models(fingerprint TEXT PRIMARY KEY, revision TEXT, model_path TEXT);
        INSERT INTO lora_base_models VALUES
          ('aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa','revision-a','/test/base-a.gguf'),
          ('bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb','revision-b','/test/base-b.gguf');
        INSERT INTO lora_runs VALUES
          (1,'2026-09-27T09:20:00Z',24,'/test/1.gguf','/test/1/adapter','revision-a','aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa',72,8,16,0,'q_proj,v_proj',24,0,'{"strength":"ultra-low"}'),
          (2,'2026-09-28T08:45:00Z',18,'/test/2.gguf','/test/2/adapter','revision-a','aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa',54,8,16,0,'q_proj,v_proj',42,1,'{"strength":"low"}'),
          (3,'2026-09-28T12:30:00Z',32,'/test/3.gguf','/test/3/adapter','revision-a','aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa',96,8,16,0,'q_proj,v_proj',56,1,'{"strength":"medium"}'),
          (4,'2026-09-29T10:10:00Z',12,'/test/4.gguf','/test/4/adapter','revision-a','aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa',36,8,16,0,'q_proj,v_proj',54,2,'{"strength":"low"}'),
          (5,'2026-09-30T09:00:00Z',20,'/test/5.gguf','/test/5/adapter','revision-a','aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa',60,8,16,0,'q_proj,v_proj',76,3,'{"strength":"high"}');
    )SQL";
    const int status = sqlite3_exec(db, sql, nullptr, nullptr, nullptr);
    sqlite3_close(db); QCOMPARE(status, SQLITE_OK);
    Backend backend(LLAVON_NATIVE_BACKEND, {"--state-dir", directory.path(), "--cli", LLAVON_TEST_CLI});
    Manager window(&backend); window.resize(1180, 900); window.show();
    QSignalSpy ready(&window, &Manager::refreshed);
    backend.start(); QTRY_VERIFY(ready.count() > 0);
    window.showPage("history");
    auto* graph = widget<llavon::lora::HistoryGraph>(window, "history");
    QTRY_COMPARE(graph->nodeCount(), 7);
    const auto node = [graph](const QString& id) -> QGraphicsItem* {
        for (auto* item : graph->scene()->items()) if (item->data(0).toString() == id) return item;
        return nullptr;
    };
    QVERIFY(node("base:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"));
    QVERIFY(node("base:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"));
    QVERIFY(node("1")); QVERIFY(node("2")); QVERIFY(node("3"));
    QVERIFY(node("2")->pos().x() < node("3")->pos().x());
    QVERIFY(node("2")->pos().y() > node("1")->pos().y());
    int edges = 0; for (auto* item : graph->scene()->items()) if (dynamic_cast<QGraphicsPathItem*>(item)) ++edges;
    QCOMPARE(edges, 5);
    const auto point = graph->mapFromScene(node("3")->pos() + QPointF(100, 50));
    QTest::mouseClick(graph->viewport(), Qt::LeftButton, Qt::NoModifier, point);
    QCOMPARE(graph->selectedId(), QString("3"));
    click(window, "setBase"); QCOMPARE(widget<QComboBox>(window, "trainingBase")->currentData().toString(), QString("3"));
    window.showPage("history");
    click(window, "ancestor"); QCOMPARE(graph->selectedId(), QString("1"));
    const auto drag = [graph](QPoint from, QPoint to) {
        QTest::mousePress(graph->viewport(), Qt::LeftButton, Qt::NoModifier, from);
        QMouseEvent move(QEvent::MouseMove, QPointF(to), QPointF(graph->viewport()->mapToGlobal(to)),
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(graph->viewport(), &move);
        QTest::mouseRelease(graph->viewport(), Qt::LeftButton, Qt::NoModifier, to);
    };
    const auto oldPosition = node("3")->pos();
    QList<QPainterPath> oldPaths;
    for (auto* item : graph->scene()->items()) if (auto* edge = dynamic_cast<QGraphicsPathItem*>(item)) oldPaths.append(edge->path());
    drag(point, point + QPoint(54, 24));
    QVERIFY(node("3")->pos() != oldPosition);
    QList<QPainterPath> newPaths;
    for (auto* item : graph->scene()->items()) if (auto* edge = dynamic_cast<QGraphicsPathItem*>(item)) newPaths.append(edge->path());
    QVERIFY(newPaths != oldPaths);
    const auto movedPosition = node("3")->pos();
    const auto center = graph->mapToScene(graph->viewport()->rect().center());
    drag(QPoint(20, 20), QPoint(85, 48));
    QVERIFY(graph->mapToScene(graph->viewport()->rect().center()) != center);
    const auto scale = graph->transform().m11();
    click(window, "zoomIn"); QVERIFY(graph->transform().m11() > scale);
    const auto beforeWheel = graph->transform().m11();
    const QPoint wheelPoint(100, 100);
    QWheelEvent wheel(QPointF(wheelPoint), QPointF(graph->viewport()->mapToGlobal(wheelPoint)),
                      QPoint(), QPoint(0, -120), Qt::NoButton, Qt::ControlModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(graph->viewport(), &wheel);
    QVERIFY(graph->transform().m11() < beforeWheel);
    const auto currentScale = graph->transform().m11();
    const auto currentCenter = graph->mapToScene(graph->viewport()->rect().center());
    // Changing the applied model rebuilds node badges without losing manual
    // positions, zoom, selection or the user's current canvas location.
#ifdef Q_OS_MACOS
    const auto configPath = directory.path() + "/config/llavon-ime/config.json";
    const QByteArray configText = "{\"model_path\":\"/test/2.gguf\"}";
#else
    const auto configPath = directory.path() + "/config/fcitx5/conf/llavon-ime.conf";
    const QByteArray configText = "ModelPath=/test/2.gguf\n";
#endif
    QVERIFY(QDir().mkpath(QFileInfo(configPath).absolutePath()));
    QFile appliedConfig(configPath); QVERIFY(appliedConfig.open(QIODevice::WriteOnly));
    appliedConfig.write(configText); appliedConfig.close();
    ready.clear(); window.refresh(); QTRY_VERIFY(ready.count() > 0);
    QCOMPARE(node("3")->pos(), movedPosition);
    QCOMPARE(graph->transform().m11(), currentScale);
    QCOMPARE(graph->mapToScene(graph->viewport()->rect().center()), currentCenter);
    graph->zoomBy(100); QCOMPARE(graph->transform().m11(), 2.5);
    graph->zoomBy(0.001); QVERIFY(qAbs(graph->transform().m11() - 0.6) < 0.001);
    click(window, "arrangeGraph"); QCOMPARE(node("3")->pos(), oldPosition);
    graph->selectRun("3");
    QTest::keyClick(graph, Qt::Key_Right); QCOMPARE(node("3")->pos(), oldPosition + QPointF(10, 0));
    click(window, "arrangeGraph");
    graph->selectRun("3");
    capture(window, "10-history-node-graph");
    window.resize(800, 620); QTest::qWait(100); click(window, "resetGraph");
    capture(window, "11-history-compact");
}

void NativeTests::legacyRunKeepsItsBaseModel() {
    QTemporaryDir directory; QVERIFY(directory.isValid());
    const auto assetsPath = directory.path() + "/assets";
    const QString oldRevision(40, 'a');
    const QString currentRevision(40, 'b');
    // The old run was trained from a first-generation checkpoint; the
    // current download is the second generation (tokenizer-v7.json).
    const auto writeCheckpoint = [&](const QString& revision, const QByteArray& marker, const char* vocabulary) {
        const auto root = assetsPath + "/" + revision;
        QVERIFY(QDir().mkpath(root));
        for (const auto& name : {"config.json", vocabulary, "model.safetensors"}) {
            QFile file(root + "/" + name); QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(marker + name), marker.size() + static_cast<qint64>(std::strlen(name)));
        }
    };
    writeCheckpoint(oldRevision, "old-", "ime_vocab.json");
    writeCheckpoint(currentRevision, "new-", "tokenizer-v7.json");
    QFile current(assetsPath + "/current.revision"); QVERIFY(current.open(QIODevice::WriteOnly));
    QCOMPARE(current.write(currentRevision.toUtf8() + '\n'), qint64(41)); current.close();

    sqlite3* db = nullptr;
    QCOMPARE(sqlite3_open((directory.path() + "/commits.sqlite3").toUtf8().constData(), &db), SQLITE_OK);
    const auto sql = QStringLiteral(
        "CREATE TABLE lora_runs(id INTEGER PRIMARY KEY,base_revision TEXT NOT NULL,"
        "adapter_path TEXT NOT NULL,model_path TEXT NOT NULL,record_count INTEGER NOT NULL,"
        "completed_at TEXT NOT NULL);"
        "INSERT INTO lora_runs VALUES(1,'%1','/old/adapter','/old/model.gguf',3,'2026-10-01T00:00:00Z');")
        .arg(oldRevision).toUtf8();
    const int status = sqlite3_exec(db, sql.constData(), nullptr, nullptr, nullptr);
    sqlite3_close(db); QCOMPARE(status, SQLITE_OK);

    Environment assets("LLAVON_IME_LORA_ASSETS_DIR", assetsPath.toUtf8());
    Backend backend(LLAVON_NATIVE_BACKEND,
        {"--state-dir", directory.path(), "--cli", LLAVON_TEST_CLI});
    QSignalSpy started(&backend, &Backend::ready); QSignalSpy errors(&backend, &Backend::error);
    backend.start(); QTRY_COMPARE(started.count(), 1);
    bool received = false;
    QJsonObject history;
    backend.request("/api/history", {}, [&](const QJsonValue& value) {
        history = value.toObject(); received = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(received, 10000);
    QCOMPARE(errors.count(), 0);

    QString oldFingerprint, currentFingerprint;
    const auto bases = history.value("bases").toArray();
    QCOMPARE(bases.size(), 2);
    for (const auto value : bases) {
        const auto base = value.toObject();
        if (base.value("revision").toString() == oldRevision) {
            oldFingerprint = base.value("fingerprint").toString();
            QVERIFY(!base.value("compatible").toBool(true));
        }
        if (base.value("current").toBool()) {
            QCOMPARE(base.value("revision").toString(), currentRevision);
            currentFingerprint = base.value("fingerprint").toString();
            QVERIFY(base.value("compatible").toBool(false));
        }
    }
    QCOMPARE(oldFingerprint.size(), 64);
    QCOMPARE(currentFingerprint.size(), 64);
    QVERIFY(oldFingerprint != currentFingerprint);
    const auto runs = history.value("runs").toArray();
    QCOMPARE(runs.size(), 1);
    QCOMPARE(runs.first().toObject().value("base_model_revision").toString(), oldRevision);
    QCOMPARE(runs.first().toObject().value("base_model_fingerprint").toString(), oldFingerprint);
    // The old run can no longer be applied or continued; the page offers to
    // retrain on the current base instead.
    QVERIFY(!runs.first().toObject().value("compatible").toBool(true));
    QJsonObject state;
    received = false;
    backend.request("/api/state", {}, [&](const QJsonValue& value) { state = value.toObject(); received = true; });
    QTRY_VERIFY_WITH_TIMEOUT(received, 10000);
    QVERIFY(state.value("model_ready").toBool());
    QCOMPARE(state.value("retrain").toObject().value("reason").toString(), QString("legacy"));
    QCOMPARE(state.value("retrain").toObject().value("legacy_runs").toInt(), 1);
    received = false;
    QString refusal;
    QObject::connect(&backend, &Backend::error, &backend, [&](const QString& message) { refusal = message; });
    backend.request("/api/use-model", {{"id", "1"}}, [&](const QJsonValue&) { received = true; }, true);
    QTRY_VERIFY_WITH_TIMEOUT(received || !refusal.isEmpty(), 10000);
    QVERIFY(refusal.contains(QStringLiteral("舊版基礎模型")));
}

void NativeTests::unifiedSettings() {
    QTemporaryDir directory; QVERIFY(directory.isValid());
    Environment config("XDG_CONFIG_HOME", (directory.path() + "/config").toUtf8());
    Environment phrases("LLAVON_IME_PHRASE_OVERRIDES_PATH", (directory.path() + "/phrases.txt").toUtf8());
    using llavon::lora::SettingsStore;
    SettingsStore store;
    auto values = store.load();
    QCOMPARE(values.size(), SettingsStore::schema().value("fields").toArray().size());
    values["candidate_page_size"] = 7;
    values["keyboard_layout"] = "hsu";
    values["space_selects_candidate"] = false;
    values["model_path"] = QStringLiteral("/tmp/測試 model \\\".gguf");
    store.save(values);
    QCOMPARE(store.load(), values);
    auto invalid = values; invalid["candidate_page_size"] = 0;
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, store.save(invalid));
    QCOMPARE(store.load(), values);
    // Host-owned/unknown fields must survive a round trip. Stale snapshots must
    // not overwrite a newer model chosen from the training page or elsewhere.
    QFile file(SettingsStore::configPath()); QVERIFY(file.open(QIODevice::ReadOnly));
    auto bytes = file.readAll(); file.close();
#ifdef Q_OS_MACOS
    auto object = QJsonDocument::fromJson(bytes).object(); object["future_setting"] = "keep";
    bytes = QJsonDocument(object).toJson();
#else
    bytes += "FutureSetting=keep\n";
#endif
    QVERIFY(file.open(QIODevice::WriteOnly)); file.write(bytes); file.close();
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, store.save(values));
    values = store.load(); store.save(values);
    QVERIFY(file.open(QIODevice::ReadOnly)); QVERIFY(file.readAll().contains("keep")); file.close();
    store.loadPhrases(); store.savePhrases(QStringLiteral("# 測試\n拉風 ㄌㄚ-ㄈㄥ\n"));
    llavon::ime::PhraseOverrideStore hostPhrases(SettingsStore::phrasesPath().toStdString());
    QVERIFY(hostPhrases.load()); QCOMPARE(hostPhrases.entries().size(), std::size_t(1));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, store.savePhrases(QStringLiteral("不合法")));
    QVERIFY(store.loadPhrases().contains(QStringLiteral("拉風")));
    Backend backend(LLAVON_NATIVE_BACKEND, {"--state-dir", directory.path() + "/training", "--cli", LLAVON_TEST_CLI});
    Manager window(&backend); window.show(); backend.start();
    window.showPage("settings");
    QCOMPARE(widget<QListWidget>(window, "navigation")->currentRow(), 0);
    capture(window, "12-unified-settings");
    // Collapsed sections build their fields when opened. Both Esc settings
    // share one choice.
    click(window, "settingsDetailsToggle"); click(window, "settingsAdvancedToggle");
    for (const auto item : SettingsStore::schema().value("fields").toArray()) {
        auto key = item.toObject().value("key").toString();
        if (key == "esc_clears_entire_buffer" || key == "esc_commits_composition") key = "escape_action";
        if (key == "space_selects_candidate" || key == "space_inputs_space") key = "space_action";
        QVERIFY2(window.findChild<QWidget*>("setting_" + key), qPrintable(key));
    }
    auto* model = widget<QLineEdit>(window, "setting_model_path");
    auto* useDefault = widget<QPushButton>(window, "useDefaultModel");
    QVERIFY(!model->text().isEmpty()); QVERIFY(useDefault->isVisible());
    click(window, "useDefaultModel");
    QVERIFY(model->text().isEmpty()); QVERIFY(!useDefault->isVisible());
    auto* count = widget<QSpinBox>(window, "setting_candidate_page_size"); QCOMPARE(count->value(), 7);
    count->setValue(9);
    // Leaving the page writes the input setting; the model waits for an explicit save.
    window.showPage("history"); window.showPage("settings"); QCOMPARE(count->value(), 9); QVERIFY(model->text().isEmpty());
    QCOMPARE(store.load().value("candidate_page_size").toInt(), 9);
    QVERIFY(!store.load().value("model_path").toString().isEmpty());
    click(window, "saveSettings");
    const auto updated = store.load();
    QCOMPARE(updated.value("candidate_page_size").toInt(), 9); QVERIFY(updated.value("model_path").toString().isEmpty());
    capture(window, "13-runtime-settings");
    window.showPage("phrases");
    click(window, "addPhrase");
    auto* row = phraseRow(window, 1); row->findChild<QLineEdit*>("phraseWord")->setText(QStringLiteral("你好"));
    auto* reading = row->findChild<QComboBox*>("phraseReading_1"); reading->setCurrentIndex(reading->findData(QStringLiteral("ㄏㄠˇ")));
    click(window, "savePhrases"); QVERIFY(hostPhrases.load()); QCOMPARE(hostPhrases.entries().size(), std::size_t(2));
    capture(window, "14-phrase-settings");
    QFile external(SettingsStore::phrasesPath()); QVERIFY(external.open(QIODevice::Append));
    external.write(QStringLiteral("# 外部編輯\n").toUtf8()); external.close();
    click(window, "reloadPhrases");
    QVERIFY(widget<llavon::lora::PhraseList>(window, "phraseList")->text().contains(QStringLiteral("外部編輯")));
    QTRY_VERIFY_WITH_TIMEOUT(widget<QLabel>(window, "phraseStatus")->text().startsWith(QStringLiteral("已重新載入")), 5000);
    QVERIFY(QFile::remove(SettingsStore::phrasesPath())); QVERIFY(QDir().mkpath(SettingsStore::phrasesPath()));
    click(window, "reloadPhrases");
    QVERIFY(!widget<QLabel>(window, "phraseStatus")->text().startsWith(QStringLiteral("已")));
}

void NativeTests::phraseLookup() {
    QTemporaryDir directory; QVERIFY(directory.isValid());
    Environment config("XDG_CONFIG_HOME", (directory.path() + "/config").toUtf8());
    Environment phrases("LLAVON_IME_PHRASE_OVERRIDES_PATH", (directory.path() + "/phrases.txt").toUtf8());
    const QString tablePath = QStringLiteral(LLAVON_TEST_TABLES "/bopomofo_char.json");
    llavon::lora::PhraseTable table(tablePath);
    QVERIFY2(table.error().isEmpty(), qPrintable(table.error()));
    QVERIFY(table.readings(QStringLiteral("行")).contains(QStringLiteral("ㄏㄤˊ")));
    QVERIFY(table.readings(QStringLiteral("行")).contains(QStringLiteral("ㄒㄧㄥˊ")));
    QVERIFY(table.check(QStringLiteral("拉風 ㄌㄚ-ㄈㄥ\n銀行 ㄧㄣˊ ㄏㄤˊ\n")).isEmpty());
    const auto mismatch = table.check(QStringLiteral("# 註解\n銀行 ㄧㄣˊ-ㄋㄧˇ"));
    QCOMPARE(mismatch.size(), 1); QVERIFY(mismatch.front().contains(QStringLiteral("第 2 行")));
    QVERIFY(mismatch.front().contains(QStringLiteral("行"))); QVERIFY(mismatch.front().contains(QStringLiteral("ㄏㄤˊ")));
    QVERIFY(!table.check(QStringLiteral("拉風 ㄌㄚ-ㄈㄥ\n拉風 ㄌㄚ ㄈㄥ")).isEmpty());
    QVERIFY(!table.check(QStringLiteral("😀風 ㄌㄚ-ㄈㄥ")).isEmpty());
    QVERIFY(!table.check(QStringLiteral("你好 invalid-invalid")).isEmpty());
    // Supplied table paths are authoritative; fail closed rather than using a
    // different installed/source table when the configured one cannot load.
    llavon::lora::PhraseTable missing(directory.path() + "/missing.json");
    QVERIFY(!missing.check(QStringLiteral("拉風 ㄌㄚ-ㄈㄥ")).isEmpty());
    const auto customPath = directory.path() + "/bopomofo_char.json";
    QFile custom(customPath); QVERIFY(custom.open(QIODevice::WriteOnly));
    custom.write(QStringLiteral("{\"ㄌㄚ \":[\"𠮷\"],\"ㄈㄥ \":[\"風\"]}").toUtf8()); custom.close();
    llavon::lora::PhraseTable supplementary(customPath);
    QVERIFY(supplementary.check(QStringLiteral("𠮷風 ㄌㄚ-ㄈㄥ")).isEmpty());
    QVERIFY(!supplementary.check(QStringLiteral("拉風 ㄌㄚ-ㄈㄥ")).isEmpty());
    llavon::lora::SettingsStore store(tablePath); store.loadPhrases();
    store.savePhrases(QStringLiteral("拉風 ㄌㄚ-ㄈㄥ\n"));
    const auto saved = store.loadPhrases();
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, store.savePhrases(QStringLiteral("你好 ㄌㄚ-ㄈㄥ")));
    QCOMPARE(store.loadPhrases(), saved);
    Backend backend(LLAVON_NATIVE_BACKEND, {"--state-dir", directory.path() + "/training", "--cli", LLAVON_TEST_CLI,
        "--tables-dir", QStringLiteral(LLAVON_TEST_TABLES)});
    Manager window(&backend); window.show();
    QSignalSpy ready(&window, &Manager::refreshed); backend.start();
    QTRY_VERIFY_WITH_TIMEOUT(ready.count() > 0, 10000); window.showPage("phrases");
    auto* list = widget<llavon::lora::PhraseList>(window, "phraseList");
    QVERIFY(!window.findChild<QPlainTextEdit*>("phraseEditor"));
    QCOMPARE(phraseRow(window, 0)->findChild<QComboBox*>("phraseReading_0")->currentData().toString(), QStringLiteral("ㄌㄚ"));
    click(window, "addPhrase");
    auto* row = phraseRow(window, 1);
    auto* input = row->findChild<QLineEdit*>("phraseWord"); input->setText(QStringLiteral("銀行"));
    auto* polyphonic = row->findChild<QComboBox*>("phraseReading_1");
    QCOMPARE(polyphonic->currentIndex(), -1);
    click(window, "savePhrases"); QCOMPARE(store.loadPhrases(), saved);
    polyphonic->setCurrentIndex(polyphonic->findData(QStringLiteral("ㄏㄤˊ")));
    QVERIFY(list->text().contains(QStringLiteral("銀行 ㄧㄣˊ-ㄏㄤˊ")));
    const auto added = list->text();
    click(window, "savePhrases"); QCOMPARE(store.loadPhrases(), added);
    // Existing rows are editable in place; changing one character retains the
    // explicit choice on the unchanged character, but never guesses a new one.
    input->setText(QStringLiteral("銀河"));
    QCOMPARE(row->findChild<QComboBox*>("phraseReading_0")->currentData().toString(), QStringLiteral("ㄧㄣˊ"));
    input->setText(QStringLiteral("銀行")); polyphonic = row->findChild<QComboBox*>("phraseReading_1");
    QCOMPARE(polyphonic->currentIndex(), -1);
    polyphonic->setCurrentIndex(polyphonic->findData(QStringLiteral("ㄒㄧㄥˊ")));
    click(window, "savePhrases"); QVERIFY(store.loadPhrases().contains(QStringLiteral("銀行 ㄧㄣˊ-ㄒㄧㄥˊ")));
    polyphonic->setCurrentIndex(polyphonic->findData(QStringLiteral("ㄏㄤˊ"))); click(window, "savePhrases");
    window.showPage("settings"); window.showPage("phrases");
    QCOMPARE(phraseRow(window, 1)->findChild<QComboBox*>("phraseReading_1")->currentData().toString(), QStringLiteral("ㄏㄤˊ"));
    capture(window, "21-phrase-list");
    click(window, "addPhrase"); auto* duplicate = phraseRow(window, 2);
    duplicate->findChild<QLineEdit*>("phraseWord")->setText(QStringLiteral("拉風"));
    QVERIFY(widget<QLabel>(window, "phraseCheckStatus")->text().contains(QStringLiteral("重複")));
    click(window, "savePhrases"); QCOMPARE(store.loadPhrases(), added);
    capture(window, "22-phrase-list-validation");
    QTest::mouseClick(duplicate->findChild<QPushButton*>("removePhrase"), Qt::LeftButton);
    click(window, "savePhrases"); QCOMPARE(store.loadPhrases(), added);
    click(window, "addPhrase"); auto* longRow = phraseRow(window, 2);
    auto* longInput = longRow->findChild<QLineEdit*>("phraseWord"); longInput->setText(QStringLiteral("未知😀"));
    QVERIFY(!list->errors().isEmpty());
    longInput->setText(QStringLiteral("拉風拉風拉風拉風"));
    QCOMPARE(longRow->findChildren<QComboBox*>(QRegularExpression("phraseReading_.*")).size(), 8);
    window.resize(800, 620); QTest::qWait(100);
    QCOMPARE(window.size(), QSize(800, 620));
    widget<QScrollArea>(window, "phraseScrollArea")->ensureWidgetVisible(longRow);
    QTRY_COMPARE(widget<QScrollArea>(window, "phraseScrollArea")->horizontalScrollBar()->maximum(), 0);
    for (auto* choice : window.findChildren<QComboBox*>(QRegularExpression("phraseReading_.*")))
        QVERIFY(choice->height() >= 34);
    capture(window, "23-phrase-list-compact");
    click(window, "savePhrases");
    // Malformed legacy lines and comments survive loading. Invalid existing
    // readings stay visible until explicitly corrected through the dropdown.
    llavon::lora::PhraseList legacy(tablePath); legacy.show();
    legacy.loadText(QStringLiteral("# 保留註解\n你好 ㄋㄧˇ-ㄈㄥ\nbroken raw\n"));
    QVERIFY(legacy.text().contains("broken raw")); QVERIFY(!legacy.errors().isEmpty());
    auto* bad = phraseRow(legacy, 0)->findChild<QComboBox*>("phraseReading_1");
    QCOMPARE(bad->currentData().toString(), QStringLiteral("ㄈㄥ"));
    bad->setCurrentIndex(bad->findData(QStringLiteral("ㄏㄠˇ")));
    phraseRow(legacy, 1)->findChild<QLineEdit*>("phraseWord")->setText(QStringLiteral("拉風"));
    QVERIFY(legacy.errors().isEmpty()); QVERIFY(legacy.text().startsWith(QStringLiteral("# 保留註解\n")));
    QTest::mouseClick(phraseRow(legacy, 0)->findChild<QPushButton*>("removePhrase"), Qt::LeftButton);
    QCOMPARE(phraseRow(legacy, 0)->findChild<QLineEdit*>("phraseWord")->text(), QStringLiteral("拉風"));
    QTest::mouseClick(phraseRow(legacy, 0)->findChild<QPushButton*>("removePhrase"), Qt::LeftButton);
    QCOMPARE(legacy.text(), QStringLiteral("# 保留註解\n"));
}

void NativeTests::pageLaunchRouting() {
    QTemporaryDir directory; QVERIFY(directory.isValid());
    QLockFile lock(directory.path() + "/native-gui.lock"); QVERIFY(lock.tryLock());
    const auto identity = directory.path() + ":" + QDir::homePath();
    const auto name = "llavon-lora-" + QString::fromLatin1(QCryptographicHash::hash(identity.toUtf8(), QCryptographicHash::Sha256).toHex().left(24));
    QLocalServer server; QVERIFY(server.listen(name));
    for (const auto* page : {"settings", "phrases", "records", "training", "history", "updates", "about", "setup"}) {
        QProcess app;
        auto environment = QProcessEnvironment::systemEnvironment();
        // Warm routing must work without loading any GUI platform plugin.
        environment.insert("QT_QPA_PLATFORM", "llavon-intentionally-unavailable");
        app.setProcessEnvironment(environment);
        app.start(LLAVON_TEST_GUI, {"--state-dir", directory.path(), "--page", page});
        QVERIFY(server.waitForNewConnection(5000));
        auto* socket = server.nextPendingConnection(); QVERIFY(socket);
        if (!socket->canReadLine()) QVERIFY(socket->waitForReadyRead(3000));
        QCOMPARE(socket->readLine().trimmed(), QByteArray(page));
        QVERIFY(app.waitForFinished(5000)); QCOMPARE(app.exitCode(), 0);
        delete socket;
    }
    QProcess replacement;
    replacement.start(LLAVON_TEST_GUI, {"--state-dir", directory.path(), "--replace-running"});
    QVERIFY(server.waitForNewConnection(5000));
    auto* socket = server.nextPendingConnection(); QVERIFY(socket);
    if (!socket->canReadLine()) QVERIFY(socket->waitForReadyRead(3000));
    QCOMPARE(socket->readLine().trimmed(), QByteArray("@replace"));
    socket->write("busy\n"); socket->flush();
    QVERIFY(replacement.waitForFinished(5000)); QCOMPARE(replacement.exitCode(), 75);
    delete socket;
}

void NativeTests::updateReplacementSafety() {
    QTemporaryDir directory; QVERIFY(directory.isValid());
    Environment config("XDG_CONFIG_HOME", (directory.path() + "/config").toUtf8());
    Backend backend(LLAVON_NATIVE_BACKEND, {"--state-dir", directory.path(), "--cli", LLAVON_TEST_CLI});
    Manager window(&backend, {}, "settings"); window.show();
    auto preparation = UpdatePreparation::Blocked;
    bool answered = false;
    window.prepareForUpdate([&](UpdatePreparation result) { preparation = result; answered = true; });
    QVERIFY(answered); QCOMPARE(preparation, UpdatePreparation::Ready);

    click(window, "settingsAdvancedToggle");
    auto* idleTimeout = widget<QSpinBox>(window, "setting_idle_timeout_seconds");
    idleTimeout->setValue(idleTimeout->value() + 1);
    preparation = UpdatePreparation::Ready; answered = false;
    window.prepareForUpdate([&](UpdatePreparation result) { preparation = result; answered = true; });
    QVERIFY(answered); QCOMPARE(preparation, UpdatePreparation::Blocked);
    click(window, "saveSettings");
    // An input setting still settling does not block the update, and is saved first.
    click(window, "settingsDetailsToggle");
    auto* pageSize = widget<QSpinBox>(window, "setting_candidate_page_size");
    pageSize->setValue(pageSize->value() == 7 ? 8 : 7);
    preparation = UpdatePreparation::Blocked; answered = false;
    window.prepareForUpdate([&](UpdatePreparation result) { preparation = result; answered = true; });
    QVERIFY(answered); QCOMPARE(preparation, UpdatePreparation::Ready);
    QCOMPARE(llavon::lora::SettingsStore().load().value("candidate_page_size").toInt(), pageSize->value());

    window.showPage("records");
    QSignalSpy ready(&window, &Manager::refreshed); backend.start();
    QTRY_VERIFY_WITH_TIMEOUT(ready.count() > 0, 10000);
    preparation = UpdatePreparation::Blocked; answered = false;
    window.prepareForUpdate([&](UpdatePreparation result) { preparation = result; answered = true; });
    QTRY_VERIFY_WITH_TIMEOUT(answered, 5000); QCOMPARE(preparation, UpdatePreparation::Ready);
}

void NativeTests::deferredPhrasePage() {
    QTemporaryDir directory; QVERIFY(directory.isValid());
    Environment config("XDG_CONFIG_HOME", (directory.path() + "/config").toUtf8());
    Environment phrases("LLAVON_IME_PHRASE_OVERRIDES_PATH", (directory.path() + "/phrases.txt").toUtf8());
    llavon::lora::SettingsStore store; store.loadPhrases(); store.savePhrases(QStringLiteral("拉風 ㄌㄚ-ㄈㄥ\n"));
    Backend backend(LLAVON_NATIVE_BACKEND, {"--state-dir", directory.path() + "/training", "--cli", LLAVON_TEST_CLI});
    Manager window(&backend, {}, "settings"); window.show();
    QVERIFY(widget<QLabel>(window, "notice")->text().isEmpty());
    QVERIFY(!widget<QLabel>(window, "notice")->isVisible());
    QVERIFY(!window.findChild<llavon::lora::PhraseList*>("phraseList"));
    // An external edit made after launch is loaded on the first visit.
    store.savePhrases(QStringLiteral("銀行 ㄧㄣˊ-ㄏㄤˊ\n"));
    window.showPage("phrases");
    auto* list = widget<llavon::lora::PhraseList>(window, "phraseList");
    auto* word = phraseRow(window, 0)->findChild<QLineEdit*>("phraseWord");
    QCOMPARE(word->text(), QStringLiteral("銀行"));
    word->setText(QStringLiteral("銀河"));
    window.showPage("settings"); window.showPage("phrases");
    QCOMPARE(window.findChild<llavon::lora::PhraseList*>("phraseList"), list);
    QCOMPARE(word->text(), QStringLiteral("銀河"));
    QTimer::singleShot(100, [] {
        auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!dialog) qFatal("Deferred phrase edits lost their close confirmation");
        dialog->button(QMessageBox::Cancel)->click();
    });
    QVERIFY(!window.close()); QVERIFY(window.isVisible());
    QCOMPARE(store.loadPhrases(), QStringLiteral("銀行 ㄧㄣˊ-ㄏㄤˊ\n"));
    QTimer::singleShot(100, [] {
        auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!dialog) qFatal("Expected discard confirmation");
        dialog->button(QMessageBox::Yes)->click();
    });
    QVERIFY(window.close());
}

void NativeTests::settingsWithoutTrainingBackend() {
    QTemporaryDir directory; QVERIFY(directory.isValid());
    Environment config("XDG_CONFIG_HOME", (directory.path() + "/config").toUtf8());
    Environment phrases("LLAVON_IME_PHRASE_OVERRIDES_PATH", (directory.path() + "/phrases.txt").toUtf8());
    Backend backend(directory.path() + "/missing-training-backend", {});
    QSignalSpy errors(&backend, &Backend::error), ready(&backend, &Backend::ready);
    Manager window(&backend, {}, "settings"); window.show();
    QVERIFY(window.findChild<QComboBox*>("setting_keyboard_layout"));
    auto* widthToggle = widget<QCheckBox>(window, "setting_shift_space_toggles_width");
    QVERIFY(!widthToggle->isChecked());
    widthToggle->click();
    llavon::lora::SettingsStore store;
    QTRY_VERIFY(store.load().value("shift_space_toggles_width").toBool());
    widthToggle->click();
    QTRY_VERIFY(!store.load().value("shift_space_toggles_width").toBool());
    auto* languageToggle = widget<QCheckBox>(window, "setting_shift_toggles_language");
    QVERIFY(!languageToggle->isChecked());
    languageToggle->click();
    QTRY_VERIFY(store.load().value("shift_toggles_language").toBool());
    languageToggle->click();
    QTRY_VERIFY(!store.load().value("shift_toggles_language").toBool());
    QVERIFY(!window.findChild<QTableWidget*>("records"));
    QVERIFY(!window.findChild<QPushButton*>("startTraining"));
    QVERIFY(!window.findChild<llavon::lora::HistoryGraph*>("history"));
    QTest::qWait(100); QCOMPARE(errors.count(), 0); QCOMPARE(ready.count(), 0);
    click(window, "settingsDetailsToggle");
    auto* count = widget<QSpinBox>(window, "setting_candidate_page_size");
    count->setValue(7);
    QTRY_COMPARE(store.load().value("candidate_page_size").toInt(), 7);
    window.showPage("training");
    QVERIFY(window.findChild<QTableWidget*>("records"));
    QVERIFY(window.findChild<QPushButton*>("startTraining"));
    QVERIFY(window.findChild<llavon::lora::HistoryGraph*>("history"));
    QTRY_COMPARE(errors.count(), 1);
    window.showPage("settings"); QCOMPARE(count->value(), 7);
    QVERIFY(window.close());
}

void NativeTests::deferredSettingGroups() {
    QTemporaryDir directory; QVERIFY(directory.isValid());
    Environment config("XDG_CONFIG_HOME", (directory.path() + "/config").toUtf8());
    llavon::lora::SettingsStore store;
    auto values = store.load(); values["candidate_page_size"] = 9; values["keyboard_layout"] = "ibm"; store.save(values);
    const auto originalTimeout = values.value("idle_timeout_seconds").toInt();
    llavon::lora::SettingsPage page(false); page.show();
    // Common settings are built at once; collapsed sections only when opened.
    QCOMPARE(page.findChild<QComboBox*>("setting_keyboard_layout")->currentData().toString(), QStringLiteral("ibm"));
    QVERIFY(!page.findChild<QSpinBox*>("setting_candidate_page_size"));
    QVERIFY(!page.findChild<QSpinBox*>("setting_idle_timeout_seconds"));
    auto* advanced = page.findChild<QPushButton*>("settingsAdvancedToggle"); QVERIFY(advanced);
    auto* details = page.findChild<QPushButton*>("settingsDetailsToggle"); QVERIFY(details);
    QTest::mouseClick(advanced, Qt::LeftButton);
    auto* timeout = page.findChild<QSpinBox*>("setting_idle_timeout_seconds"); QVERIFY(timeout);
    QCOMPARE(timeout->value(), originalTimeout);
    // A model or runtime edit waits for the explicit save, even while input
    // settings around it save on their own.
    timeout->setValue(256); QVERIFY(page.isDirty());
    QTest::mouseClick(details, Qt::LeftButton); QVERIFY(page.isDirty());
    auto* count = page.findChild<QSpinBox*>("setting_candidate_page_size"); QVERIFY(count); QCOMPARE(count->value(), 9);
    count->setValue(7);
    QTRY_COMPARE(store.load().value("candidate_page_size").toInt(), 7);
    auto saved = store.load();
    QCOMPARE(saved.value("idle_timeout_seconds").toInt(), originalTimeout);
    QCOMPARE(saved.value("keyboard_layout").toString(), QStringLiteral("ibm"));
    QVERIFY(page.isDirty());
    // Collapsing a section keeps its edits.
    QTest::mouseClick(details, Qt::LeftButton); QVERIFY(!count->isVisible());
    QTest::mouseClick(details, Qt::LeftButton);
    QCOMPARE(count->value(), 7); QCOMPARE(timeout->value(), 256);
    QTest::mouseClick(page.findChild<QPushButton*>("saveSettings"), Qt::LeftButton);
    saved = store.load(); QCOMPARE(saved.value("idle_timeout_seconds").toInt(), 256);
    QCOMPARE(saved.value("candidate_page_size").toInt(), 7);
    QCOMPARE(saved.value("keyboard_layout").toString(), QStringLiteral("ibm"));
    QVERIFY(!page.isDirty());
    // Another program writing the file meanwhile, as the training page does
    // when applying a model, keeps its value; only the edit made here is written.
    auto external = store.load(); external["model_path"] = QStringLiteral("/test/applied.gguf"); store.save(external);
    auto* space = page.findChild<QComboBox*>("setting_space_action"); QVERIFY(space);
    space->setCurrentIndex(space->findData(external.value("space_selects_candidate").toBool() ? QStringLiteral("open") : QStringLiteral("select")));
    saved = store.load();
    QCOMPARE(saved.value("model_path").toString(), QStringLiteral("/test/applied.gguf"));
    QCOMPARE(saved.value("space_selects_candidate").toBool(), !external.value("space_selects_candidate").toBool());
    QCOMPARE(page.findChild<QLineEdit*>("setting_model_path")->text(), QStringLiteral("/test/applied.gguf"));
    QVERIFY(!page.isDirty());
}

void NativeTests::settingsPresets() {
    QTemporaryDir directory; QVERIFY(directory.isValid());
    Environment config("XDG_CONFIG_HOME", (directory.path() + "/config").toUtf8());
    llavon::lora::SettingsStore store;
    auto values = store.load(); values["keyboard_layout"] = "ibm"; values["idle_timeout_seconds"] = 256;
    values["selection_keys"] = "asdfghjkl"; store.save(values);
    llavon::lora::SettingsPage page(false); page.show();
    auto* preset = page.findChild<QComboBox*>("settingsPreset"); QVERIFY(preset);
    auto* description = page.findChild<QLabel*>("settingsPresetDescription");
    // Settings that match no preset show as customized.
    QCOMPARE(preset->currentData().toString(), QStringLiteral("custom"));
    QVERIFY(preset->count() >= 5); QVERIFY(!description->text().isEmpty());
    QVERIFY(page.matchingPreset().isEmpty());

    // Choosing a habit applies and saves it at once, including settings in
    // sections that were never opened.
    preset->setCurrentIndex(preset->findData(QStringLiteral("apple")));
    QVERIFY(!page.isDirty());
    auto saved = store.load();
    QVERIFY(saved.value("tone_key_overwrites_previous").toBool());
    QVERIFY(saved.value("keep_invalid_reading").toBool());
    QVERIFY(saved.value("shift_backspace_removes_tone").toBool());
    QCOMPARE(saved.value("punctuation_style").toString(), QStringLiteral("apple"));
    QCOMPARE(saved.value("candidate_layout").toString(), QStringLiteral("vertical"));
    QCOMPARE(saved.value("selection_keys").toString(), QStringLiteral("1234567890"));
    // Keyboard layout and runtime settings are outside every preset.
    QCOMPARE(saved.value("keyboard_layout").toString(), QStringLiteral("ibm"));
    QCOMPARE(saved.value("idle_timeout_seconds").toInt(), 256);
    QCOMPARE(page.matchingPreset(), QStringLiteral("apple"));
    QCOMPARE(preset->findData(QStringLiteral("custom")), -1);
    QCOMPARE(page.findChild<QComboBox*>("setting_selection_keys")->currentData().toString(), QStringLiteral("1234567890"));
    QTest::mouseClick(page.findChild<QPushButton*>("settingsDetailsToggle"), Qt::LeftButton);
    auto* tone = page.findChild<QCheckBox*>("setting_tone_key_overwrites_previous"); QVERIFY(tone);
    QVERIFY(tone->isChecked());
    auto* escape = page.findChild<QComboBox*>("setting_escape_action"); QVERIFY(escape);
    QCOMPARE(escape->currentData().toString(), QStringLiteral("commit"));

    // Re-applying the saved preset changes nothing.
    page.applyPreset(QStringLiteral("apple"));
    QVERIFY(page.findChild<QLabel*>("settingsStatus")->text().contains(QStringLiteral("相同")));
    QCOMPARE(store.load(), saved);

    // Changing a detail turns the habit into a custom one.
    tone->click();
    QVERIFY(!store.load().value("tone_key_overwrites_previous").toBool());
    QCOMPARE(preset->currentData().toString(), QStringLiteral("custom"));

    preset->setCurrentIndex(preset->findData(QStringLiteral("microsoft")));
    QVERIFY(!tone->isChecked());
    saved = store.load();
    QCOMPARE(saved.value("select_phrase").toString(), QStringLiteral("after_cursor"));
    auto* punctuation = page.findChild<QComboBox*>("setting_punctuation_style"); QVERIFY(punctuation);
    QCOMPARE(punctuation->currentData().toString(), QStringLiteral("microsoft"));
    QCOMPARE(saved.value("punctuation_style").toString(), QStringLiteral("microsoft"));
    punctuation->setCurrentIndex(punctuation->findData(QStringLiteral("chewing")));
    QCOMPARE(store.load().value("punctuation_style").toString(), QStringLiteral("chewing"));
    QCOMPARE(preset->currentData().toString(), QStringLiteral("custom"));
    QVERIFY(saved.value("esc_commits_composition").toBool());
    QVERIFY(saved.value("caps_lock_inputs_bopomofo").toBool());
    QCOMPARE(saved.value("keyboard_layout").toString(), QStringLiteral("ibm"));

    // The single Esc choice writes both host settings.
    escape->setCurrentIndex(escape->findData(QStringLiteral("clear_buffer")));
    saved = store.load();
    QVERIFY(saved.value("esc_clears_entire_buffer").toBool()); QVERIFY(!saved.value("esc_commits_composition").toBool());
    escape->setCurrentIndex(escape->findData(QStringLiteral("clear_reading")));
    saved = store.load();
    QVERIFY(!saved.value("esc_clears_entire_buffer").toBool()); QVERIFY(!saved.value("esc_commits_composition").toBool());

    // The single Space choice writes both host settings. Typing a space keeps
    // the choosing setting, so the input habit still matches.
    auto* space = page.findChild<QComboBox*>("setting_space_action"); QVERIFY(space);
    preset->setCurrentIndex(preset->findData(QStringLiteral("llavon")));
    QCOMPARE(space->currentData().toString(), QStringLiteral("select"));
    space->setCurrentIndex(space->findData(QStringLiteral("space")));
    saved = store.load();
    QVERIFY(saved.value("space_inputs_space").toBool()); QVERIFY(saved.value("space_selects_candidate").toBool());
    QCOMPARE(preset->currentData().toString(), QStringLiteral("llavon"));
    space->setCurrentIndex(space->findData(QStringLiteral("open")));
    saved = store.load();
    QVERIFY(!saved.value("space_inputs_space").toBool()); QVERIFY(!saved.value("space_selects_candidate").toBool());
    space->setCurrentIndex(space->findData(QStringLiteral("select")));
    saved = store.load();
    QVERIFY(!saved.value("space_inputs_space").toBool()); QVERIFY(saved.value("space_selects_candidate").toBool());
    // A preset that changes the underlying setting refreshes the choice.
    preset->setCurrentIndex(preset->findData(QStringLiteral("microsoft")));
    QCOMPARE(space->currentData().toString(), QStringLiteral("open"));
    QVERIFY(!page.isDirty());
}

void NativeTests::settingsAutosaveFailure() {
    if (::geteuid() == 0) QSKIP("root writes into read-only directories");
    QTemporaryDir directory; QVERIFY(directory.isValid());
    Environment config("XDG_CONFIG_HOME", (directory.path() + "/config").toUtf8());
    { llavon::lora::SettingsStore store; store.save(store.load()); }
    const auto folder = QFileInfo(llavon::lora::SettingsStore::configPath()).absolutePath();
    const auto writable = QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner;
    const auto restore = qScopeGuard([folder, writable] { QFile::setPermissions(folder, writable); });
    llavon::lora::SettingsPage page(false); page.show();
    auto* smart = page.findChild<QCheckBox*>("setting_smart_english"); QVERIFY(smart);
    const bool before = smart->isChecked();
    QVERIFY(QFile::setPermissions(folder, QFile::ReadOwner | QFile::ExeOwner));
    smart->click(); page.flushPending();
    // A failed automatic save stays unsaved instead of silently disappearing.
    QVERIFY(page.isDirty());
    QVERIFY(page.findChild<QPushButton*>("saveSettings")->isEnabled());
    QVERIFY(page.findChild<QLabel*>("settingsStatus")->text().startsWith(QStringLiteral("尚未儲存")));
    QCOMPARE(smart->isChecked(), !before);
    QCOMPARE(llavon::lora::SettingsStore().load().value("smart_english").toBool(), before);
    // Once the file can be written again, saving keeps the edit.
    QVERIFY(QFile::setPermissions(folder, writable));
    QTest::mouseClick(page.findChild<QPushButton*>("saveSettings"), Qt::LeftButton);
    QVERIFY(!page.isDirty());
    QCOMPARE(llavon::lora::SettingsStore().load().value("smart_english").toBool(), !before);
}

void NativeTests::setupWizard() {
    QTemporaryDir directory; QVERIFY(directory.isValid());
    Environment config("XDG_CONFIG_HOME", (directory.path() + "/config").toUtf8());
    Environment phrases("LLAVON_IME_PHRASE_OVERRIDES_PATH", (directory.path() + "/phrases.txt").toUtf8());
    using llavon::lora::SettingsStore;
    using llavon::lora::UiPreferences;
    using llavon::lora::SetupWizard;
    // Offered only on a first launch: nothing saved and the setup not seen.
    QVERIFY(SetupWizard::shouldOffer());
    {
        Backend backend(directory.path() + "/missing-backend", {});
        QSignalSpy errors(&backend, &Backend::error), ready(&backend, &Backend::ready);
        Manager window(&backend, {}, "settings"); window.show();
        QVERIFY(!window.findChild<SetupWizard*>());
        window.showPage("setup");
        auto* wizard = widget<SetupWizard>(window, "setupWizard");
        QVERIFY(wizard->isVisible()); QVERIFY(wizard->isWindow()); QCOMPARE(wizard->windowModality(), Qt::NonModal);
        auto* steps = widget<QStackedWidget>(window, "setupSteps");
        QCOMPARE(steps->count(), 4); QCOMPARE(steps->currentIndex(), 0);
        QVERIFY(!widget<QPushButton>(window, "setupPrevious")->isEnabled());
        QVERIFY(widget<QPushButton>(window, "setupSkip")->isVisible());
        capture(*wizard, "30-setup-keyboard");

        // 1. Keyboard layout: the preview follows the choice, which is saved at once.
        QVERIFY(widget<QRadioButton>(window, "setupLayout_standard")->isChecked());
        auto* preview = widget<llavon::lora::KeyboardPreview>(window, "setupKeyboardPreview");
        QCOMPARE(preview->symbol('1'), QStringLiteral("ㄅ")); QCOMPARE(preview->symbol('2'), QStringLiteral("ㄉ"));
        QCOMPARE(preview->symbol('6'), QStringLiteral("ˊ"));
        QVERIFY(preview->accessibleDescription().contains(QStringLiteral("q ㄆ")));
        widget<QRadioButton>(window, "setupLayout_ibm")->click();
        QCOMPARE(SettingsStore().load().value("keyboard_layout").toString(), QStringLiteral("ibm"));
        QCOMPARE(widget<QComboBox>(window, "setting_keyboard_layout")->currentData().toString(), QStringLiteral("ibm"));
        QCOMPARE(preview->symbol('2'), QStringLiteral("ㄆ"));
        widget<QRadioButton>(window, "setupLayout_hsu")->click();
        QCOMPARE(preview->symbol('b'), QStringLiteral("ㄅ"));
        QVERIFY(widget<QLabel>(window, "setupLayoutNote")->text().contains(QStringLiteral("多個注音")));
        widget<QRadioButton>(window, "setupLayout_standard")->click();
        QCOMPARE(SettingsStore().load().value("keyboard_layout").toString(), QStringLiteral("standard"));
        // Arrow keys move the choice and save it like a click.
        auto* standard = widget<QRadioButton>(window, "setupLayout_standard");
        wizard->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(wizard));
        standard->setFocus(); QTRY_VERIFY(standard->hasFocus());
        QTest::keyClick(standard, Qt::Key_Right);
        QRadioButton* moved = nullptr;
        for (auto* option : wizard->findChildren<QRadioButton*>())
            if (option->objectName().startsWith(QStringLiteral("setupLayout_")) && option->isChecked()) moved = option;
        QVERIFY(moved); QVERIFY(moved != standard);
        QCOMPARE(SettingsStore().load().value("keyboard_layout").toString(), moved->property("value").toString());
        QCOMPARE(widget<QComboBox>(window, "setting_keyboard_layout")->currentData().toString(), moved->property("value").toString());
        standard->click();
        QCOMPARE(SettingsStore().load().value("keyboard_layout").toString(), QStringLiteral("standard"));
        for (const int width : {720, 620}) {
            wizard->resize(width, 640); QCoreApplication::processEvents();
            QCOMPARE(qobject_cast<QScrollArea*>(steps->currentWidget())->horizontalScrollBar()->maximum(), 0);
        }
        click(window, "setupNext"); QCOMPARE(steps->currentIndex(), 1);

        // 2. Input habit: the same presets as the settings page.
        auto* page = window.findChild<llavon::lora::SettingsPage*>();
        QVERIFY(widget<QRadioButton>(window, "setupPreset_llavon")->isChecked());
        QVERIFY(!widget<QLabel>(window, "setupPresetNote")->isVisible());
        capture(*wizard, "31-setup-habit");
        widget<QRadioButton>(window, "setupPreset_microsoft")->click();
        QCOMPARE(SettingsStore().load().value("select_phrase").toString(), QStringLiteral("after_cursor"));
        QCOMPARE(widget<QComboBox>(window, "settingsPreset")->currentData().toString(), QStringLiteral("microsoft"));
        // A detail changed in the settings page shows as customized here.
        page->setValue("space_selects_candidate", true);
        for (const auto* name : {"setupPreset_llavon", "setupPreset_microsoft", "setupPreset_apple", "setupPreset_mcbopomofo"})
            QVERIFY(!widget<QRadioButton>(window, name)->isChecked());
        QVERIFY(widget<QLabel>(window, "setupPresetNote")->isVisible());
        // Clicking anywhere on a card chooses that habit.
        auto* microsoftCard = widget<QRadioButton>(window, "setupPreset_microsoft")->parentWidget();
        QTest::mouseClick(microsoftCard, Qt::LeftButton, Qt::NoModifier, QPoint(microsoftCard->width() - 20, microsoftCard->height() / 2));
        QVERIFY(!SettingsStore().load().value("space_selects_candidate").toBool());
        QVERIFY(widget<QRadioButton>(window, "setupPreset_microsoft")->isChecked());
        click(window, "setupNext"); QCOMPARE(steps->currentIndex(), 2);

        // 3. Smart Chinese-English.
        auto* smart = widget<QCheckBox>(window, "setupSmartEnglish");
        QVERIFY(!smart->isChecked());
        QTest::mouseClick(smart, Qt::LeftButton);
        QVERIFY(SettingsStore().load().value("smart_english").toBool());
        QVERIFY(widget<QCheckBox>(window, "setting_smart_english")->isChecked());
        capture(*wizard, "32-setup-mixed");
        click(window, "setupPrevious"); QCOMPARE(steps->currentIndex(), 1);
        QVERIFY(widget<QRadioButton>(window, "setupPreset_microsoft")->isChecked());
        click(window, "setupNext"); click(window, "setupNext"); QCOMPARE(steps->currentIndex(), 3);

        // 4. Try it, and where to go next.
        QCOMPARE(widget<QPushButton>(window, "setupNext")->text(), QStringLiteral("完成"));
        QVERIFY(!widget<QPushButton>(window, "setupSkip")->isVisible());
        QVERIFY(widget<QLineEdit>(window, "setupTryInput")->isVisible());
        capture(*wizard, "33-setup-done");
        QVERIFY(!UiPreferences::seen());
        click(window, "setupPhrases");
        QVERIFY(!wizard->isVisible()); QVERIFY(UiPreferences::seen());
        QCOMPARE(widget<QLabel>(window, "pageHeading")->text(), QStringLiteral("替代詞彙"));
        // The setup never starts the training helper or writes phrases.
        QTest::qWait(100); QCOMPARE(errors.count(), 0); QCOMPARE(ready.count(), 0);
        QVERIFY(!window.findChild<QTableWidget*>("records"));
        QVERIFY(!QFile::exists(SettingsStore::phrasesPath()));

        // The guide reopens the setup from its first step; Escape closes it.
        click(window, "openGuide"); click(window, "guideSetup");
        QVERIFY(wizard->isVisible()); QCOMPARE(steps->currentIndex(), 0);
        QVERIFY(!widget<llavon::lora::GuidePage>(window, "usageGuide")->isVisible());
        QCOMPARE(window.findChildren<SetupWizard*>().size(), 1);
        QTest::keyClick(wizard, Qt::Key_Escape);
        QTRY_VERIFY(!wizard->isVisible()); QVERIFY(window.isVisible());
        QVERIFY(window.close());
    }
    QVERIFY(!SetupWizard::shouldOffer());
    // Saved settings mean someone already set the input method up.
    Environment configured("XDG_CONFIG_HOME", (directory.path() + "/configured").toUtf8());
    QVERIFY(SetupWizard::shouldOffer());
    { SettingsStore store; store.save(store.load()); }
    QVERIFY(!SetupWizard::shouldOffer());
    // Settings kept only in the older JSON file count as set up too.
    Environment legacy("XDG_CONFIG_HOME", (directory.path() + "/legacy").toUtf8());
    QVERIFY(SetupWizard::shouldOffer());
    {
        const auto path = QString::fromStdString(llavon::ime::legacy_config_path().string());
        QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
        QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly)); file.write("{}\n");
    }
    QVERIFY(!SetupWizard::shouldOffer());
    // Skipping keeps the current settings and is not asked again.
    Environment skipped("XDG_CONFIG_HOME", (directory.path() + "/skipped").toUtf8());
    Backend backend(directory.path() + "/missing-backend", {});
    Manager window(&backend, {}, "settings"); window.show();
    window.showPage("setup"); click(window, "setupSkip");
    QVERIFY(!widget<SetupWizard>(window, "setupWizard")->isVisible());
    QVERIFY(UiPreferences::seen()); QVERIFY(!SetupWizard::shouldOffer());
    QVERIFY(!QFile::exists(SettingsStore::configPath()));
    QVERIFY(window.close());
}

void NativeTests::lookSwitching() {
    QTemporaryDir directory; QVERIFY(directory.isValid());
    Environment config("XDG_CONFIG_HOME", (directory.path() + "/config").toUtf8());
    Environment phrases("LLAVON_IME_PHRASE_OVERRIDES_PATH", (directory.path() + "/phrases.txt").toUtf8());
    using llavon::lora::Theme;
    const auto restore = qScopeGuard([] { llavon::lora::setTheme(Theme::Keycap); });
    {
        Backend backend(directory.path() + "/missing-backend", {});
        Manager window(&backend, {}, "settings"); window.show();
        // The keyboard look is the default.
        QCOMPARE(llavon::lora::UiPreferences::look(), QStringLiteral("keycap"));
        QCOMPARE(llavon::lora::theme(), Theme::Keycap);
        // The look has its own page, opened from the bottom of the sidebar.
        QVERIFY(!widget<QPushButton>(window, "lookKeycap")->isVisible());
        QVERIFY(!widget<QWidget>(window, "sidebar")->isAncestorOf(widget<QPushButton>(window, "lookKeycap")));
        QVERIFY(!window.findChild<llavon::lora::SettingsPage*>()->isAncestorOf(widget<QPushButton>(window, "lookKeycap")));
        auto* navigation = widget<QListWidget>(window, "navigation");
        const int settingsRow = navigation->currentRow();
        click(window, "openAppearance");
        // The sidebar list gaining focus must not pull the window back to a section.
        navigation->setFocus(Qt::ActiveWindowFocusReason); QTest::qWait(50);
        QVERIFY(widget<QPushButton>(window, "lookKeycap")->isVisible());
        QCOMPARE(widget<QLabel>(window, "pageHeading")->text(), QStringLiteral("外觀"));
        QVERIFY(navigation->selectedItems().isEmpty());
        // The section that was open is still reachable with one click.
        QTest::mouseClick(navigation->viewport(), Qt::LeftButton, {}, navigation->visualItemRect(navigation->item(settingsRow)).center());
        QCOMPARE(widget<QLabel>(window, "pageHeading")->text(), QStringLiteral("輸入法設定"));
        window.showPage("appearance"); window.showPage("settings");
        QCOMPARE(widget<QLabel>(window, "pageHeading")->text(), QStringLiteral("輸入法設定"));
        click(window, "openAppearance");
        QVERIFY(widget<QPushButton>(window, "lookKeycap")->isChecked());
        auto* heading = widget<QLabel>(window, "pageHeading");
        const auto keycapHeading = heading->sizeHint();
        capture(window, "80-look-keycap");
        click(window, "lookWorkbook");
        QCOMPARE(llavon::lora::theme(), Theme::Workbook);
        QCOMPARE(llavon::lora::UiPreferences::look(), QStringLiteral("workbook"));
        QVERIFY(widget<QPushButton>(window, "lookWorkbook")->isChecked());
        // Each heading character now sits in its own square.
        QVERIFY(heading->sizeHint() != keycapHeading);
        auto* notice = widget<QLabel>(window, "notice");
        if (llavon::lora::kaiFamily().isEmpty()) {
            QVERIFY(notice->isVisible()); QVERIFY(notice->text().contains(QStringLiteral("楷書")));
        } else {
            QVERIFY(!notice->text().contains(QStringLiteral("楷書")));
        }
        capture(window, "81-look-workbook");
        window.showPage("setup"); capture(*widget<llavon::lora::SetupWizard>(window, "setupWizard"), "82-look-workbook-setup");
        // The look is the app's own preference, not an input method setting.
        QVERIFY(!QFile::exists(llavon::lora::SettingsStore::configPath()));
        QVERIFY(window.close());
    }
    {
        Backend backend(directory.path() + "/missing-backend", {});
        llavon::lora::setTheme(Theme::Keycap);
        Manager window(&backend, {}, "settings"); window.show();
        QCOMPARE(llavon::lora::theme(), Theme::Workbook);
        QVERIFY(widget<QPushButton>(window, "lookWorkbook")->isChecked());
        click(window, "openAppearance");
        click(window, "lookKeycap");
        QCOMPARE(llavon::lora::theme(), Theme::Keycap);
        QCOMPARE(llavon::lora::UiPreferences::look(), QStringLiteral("keycap"));
        QVERIFY(window.close());
    }
}

void NativeTests::guideIllustrations() {
    QTemporaryDir directory; QVERIFY(directory.isValid());
    Environment config("XDG_CONFIG_HOME", (directory.path() + "/config").toUtf8());
    Environment phrases("LLAVON_IME_PHRASE_OVERRIDES_PATH", (directory.path() + "/phrases.txt").toUtf8());
    llavon::lora::SettingsStore store; const auto saved = store.load(); store.save(saved);
    QFile file(llavon::lora::SettingsStore::configPath()); QVERIFY(file.open(QIODevice::ReadOnly));
    const auto before = file.readAll(); file.close();
    Backend backend(directory.path() + "/missing-backend", {});
    QSignalSpy errors(&backend, &Backend::error), ready(&backend, &Backend::ready);
    Manager window(&backend, {}, "settings"); window.show();
    QVERIFY(!window.findChild<llavon::lora::GuideIllustration*>());
    click(window, "settingsAdvancedToggle");
    auto* timeout = widget<QSpinBox>(window, "setting_idle_timeout_seconds");
    const auto original = timeout->value(); timeout->setValue(original == 256 ? 128 : 256);
    click(window, "openGuide"); auto* guide = widget<llavon::lora::GuidePage>(window, "usageGuide");
    auto* topics = widget<QTabWidget>(window, "guideTopics");
    // The topic illustrations render real widgets, which must stay inert.
    const QStringList names{"guideDetailedMixedIllustration", "guideDetailedPhraseIllustration", "guideDetailedPrivacyIllustration"};
    for (int step = 0; step < names.size(); ++step) {
        topics->setCurrentIndex(step + 1); QCoreApplication::processEvents();
        auto* scene = guide->findChild<llavon::lora::GuideIllustration*>(names[step]); QVERIFY(scene);
        QVERIFY(scene->isVisible()); QVERIFY(scene->property("illustrationOnly").toBool());
        QVERIFY(scene->findChildren<QLineEdit*>().isEmpty());
        QVERIFY(scene->findChildren<QComboBox*>().isEmpty());
        QVERIFY(scene->findChildren<QPushButton*>().isEmpty());
        for (const int width : {780, 660, 900}) {
            guide->resize(width, 720); QCoreApplication::processEvents();
            const auto rendered = scene->grab(); QVERIFY(!rendered.isNull());
            const auto targets = scene->targetRects(); QCOMPARE(targets.size(), 2);
            for (const auto target : targets) {
                QVERIFY(scene->rect().contains(target)); QVERIFY(target.width() >= 24); QVERIFY(target.height() >= 24);
                // A click on the image must not edit data or give consent.
                // Never synthesize a native Cocoa click outside the scroll
                // viewport: that screen point may belong to a footer button.
                if (scene->visibleRegion().contains(target.center()))
                    QTest::mouseClick(scene, Qt::LeftButton, Qt::NoModifier, target.center());
            }
            auto* area = qobject_cast<QScrollArea*>(topics->currentWidget()); QVERIFY(area);
            QCOMPARE(area->horizontalScrollBar()->maximum(), 0);
        }
        guide->resize(660, 480); QCoreApplication::processEvents();
        capture(*guide, QStringLiteral("36-illustration-compact-%1").arg(step));
        QVERIFY(widget<QPushButton>(window, "guideSetup")->isVisible());
        guide->resize(780, 720); QCoreApplication::processEvents();
    }
    QTest::qWait(100); QCOMPARE(errors.count(), 0); QCOMPARE(ready.count(), 0);
    QVERIFY(!window.findChild<QTableWidget*>("records"));
    QVERIFY(!window.findChild<QPushButton*>("setup"));
    QVERIFY(!QFile::exists(llavon::lora::SettingsStore::phrasesPath()));
    QVERIFY(!llavon::lora::UiPreferences::seen());
    QCOMPARE(timeout->value(), original == 256 ? 128 : 256);
    QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), before); file.close();
    timeout->setValue(original); click(window, "saveSettings"); QVERIFY(window.close());
}

void NativeTests::guideDetailTopics() {
    QTemporaryDir directory; QVERIFY(directory.isValid());
    Environment config("XDG_CONFIG_HOME", (directory.path() + "/config").toUtf8());
    Environment phrases("LLAVON_IME_PHRASE_OVERRIDES_PATH", (directory.path() + "/phrases.txt").toUtf8());
    llavon::lora::SettingsStore store; store.save(store.load());
    QFile configuration(llavon::lora::SettingsStore::configPath()); QVERIFY(configuration.open(QIODevice::ReadOnly));
    const auto before = configuration.readAll(); configuration.close();
    llavon::lora::GuidePage guide; llavon::lora::applyAppearance(&guide); guide.show();
    QSignalSpy pageRequests(&guide, &llavon::lora::GuidePage::pageRequested);
    QSignalSpy settingRequests(&guide, &llavon::lora::GuidePage::settingRequested);
    QSignalSpy setupRequests(&guide, &llavon::lora::GuidePage::setupRequested);
    auto* topics = guide.findChild<QTabWidget*>("guideTopics"); QVERIFY(topics); QCOMPARE(topics->count(), 5);
    // Only the first topic is built on opening, and it has no illustration.
    QCOMPARE(guide.findChildren<llavon::lora::GuideIllustration*>().size(), 0);
    QVERIFY(!guide.findChild<QPushButton*>("guideRecords"));
    const QStringList names{"guideShortcutTopic", "guideMixedTopic", "guidePhraseTopic", "guidePrivacyTopic", "guideHelpTopic"};
    const auto originalPalette = QApplication::palette();
    const auto restorePalette = qScopeGuard([originalPalette] { QApplication::setPalette(originalPalette); });
    for (int index = 0; index < topics->count(); ++index) {
        topics->setCurrentIndex(index);
        auto* area = qobject_cast<QScrollArea*>(topics->currentWidget()); QVERIFY(area);
        QCOMPARE(area->objectName(), names[index]);
        if (index == 0) QCOMPARE(area->findChildren<QFrame*>("guideShortcutRow").size(), 10);
        if (index >= 1 && index <= 3) QCOMPARE(area->findChildren<llavon::lora::GuideIllustration*>().size(), 1);
        if (index == 3) QCOMPARE(area->findChildren<QWidget*>("guideFlowStage").size(), 3);
        if (index == 4) QCOMPARE(area->findChildren<QFrame*>("guideHelpRow").size(), 2);
        if (index >= 1 && index <= 3) {
            auto* preview = area->findChild<llavon::lora::GuideIllustration*>();
            area->ensureWidgetVisible(preview); QCoreApplication::processEvents();
            for (const auto& target : preview->targetRects()) {
                if (preview->visibleRegion().contains(target.center()))
                    QTest::mouseClick(preview, Qt::LeftButton, Qt::NoModifier, target.center());
            }
        }
        for (const bool dark : {false, true}) {
            auto palette = originalPalette; palette.setColor(QPalette::Window, dark ? QColor("#202124") : QColor("#f5f5f7"));
            QApplication::setPalette(palette); llavon::lora::applyAppearance(&guide); QCoreApplication::processEvents();
            guide.resize(780, 720);
            area->verticalScrollBar()->setValue(0);
            capture(guide, QStringLiteral("70-topic-%1-%2").arg(index).arg(dark ? "dark" : "light"));
        }
        guide.resize(660, 480); QCoreApplication::processEvents();
        capture(guide, QStringLiteral("71-topic-%1-compact").arg(index));
        QCOMPARE(area->horizontalScrollBar()->maximum(), 0);
        auto* setup = guide.findChild<QPushButton*>("guideSetup"); QVERIFY(setup->isVisible());
        QVERIFY(guide.rect().contains(QRect(setup->mapTo(&guide, QPoint()), setup->size())));
        guide.resize(780, 720); QCoreApplication::processEvents();
    }
    QCOMPARE(guide.findChildren<llavon::lora::GuideIllustration*>().size(), 3);
    topics->setCurrentIndex(0); topics->setCurrentIndex(3);
    QCOMPARE(guide.findChildren<llavon::lora::GuideIllustration*>().size(), 3); // Reopening reuses the topic.
    QCOMPARE(pageRequests.count(), 0); QCOMPARE(settingRequests.count(), 0); QCOMPARE(setupRequests.count(), 0);
    QVERIFY(!QFile::exists(llavon::lora::SettingsStore::phrasesPath()));
    QVERIFY(!llavon::lora::UiPreferences::seen());
    QVERIFY(configuration.open(QIODevice::ReadOnly)); QCOMPARE(configuration.readAll(), before); configuration.close();
    for (const auto& entry : {QPair{1, QString("guideSmartEnglish")}, QPair{4, QString("guideKeyboard")}}) {
        topics->setCurrentIndex(entry.first); QCoreApplication::processEvents();
        auto* button = guide.findChild<QPushButton*>(entry.second); QVERIFY(button);
        qobject_cast<QScrollArea*>(topics->currentWidget())->ensureWidgetVisible(button);
        QCoreApplication::processEvents(); QVERIFY(button->visibleRegion().contains(button->rect().center()));
        QTest::mouseClick(button, Qt::LeftButton);
    }
    QCOMPARE(settingRequests.count(), 2);
    QCOMPARE(settingRequests.at(0).at(0).toString(), QStringLiteral("smart_english"));
    QCOMPARE(settingRequests.at(1).at(0).toString(), QStringLiteral("keyboard_layout"));
    for (const auto& entry : {QPair{2, QString("guidePhraseList")}, QPair{3, QString("guideRecords")}, QPair{4, QString("guideStatus")}}) {
        topics->setCurrentIndex(entry.first); QCoreApplication::processEvents();
        auto* button = guide.findChild<QPushButton*>(entry.second); QVERIFY(button);
        qobject_cast<QScrollArea*>(topics->currentWidget())->ensureWidgetVisible(button);
        QCoreApplication::processEvents(); QVERIFY(button->visibleRegion().contains(button->rect().center()));
        QTest::mouseClick(button, Qt::LeftButton);
    }
    QCOMPARE(pageRequests.count(), 3);
    QCOMPARE(pageRequests.at(0).at(0).toString(), QStringLiteral("phrases"));
    QCOMPARE(pageRequests.at(1).at(0).toString(), QStringLiteral("records"));
    QCOMPARE(pageRequests.at(2).at(0).toString(), QStringLiteral("about"));
    QTest::mouseClick(guide.findChild<QPushButton*>("guideSetup"), Qt::LeftButton);
    QCOMPARE(setupRequests.count(), 1);
    QVERIFY(guide.close());
}

void NativeTests::quietInterface() {
    QTemporaryDir directory; QVERIFY(directory.isValid());
    Environment config("XDG_CONFIG_HOME", (directory.path() + "/config").toUtf8());
    Environment phrases("LLAVON_IME_PHRASE_OVERRIDES_PATH", (directory.path() + "/phrases.txt").toUtf8());
    Backend backend(LLAVON_NATIVE_BACKEND, {"--state-dir", directory.path() + "/training", "--cli", LLAVON_TEST_CLI});
    Manager window(&backend, {}, "settings"); window.show();
    auto* notice = widget<QLabel>(window, "notice");
    QCOMPARE(window.windowTitle(), QStringLiteral("拉風輸入法"));
    QVERIFY(!notice->isVisible()); QVERIFY(!widget<QLabel>(window, "settingsStatus")->isVisible());
    const QStringList redundant{QStringLiteral("工作空間"), QStringLiteral("設定與個人化"),
        QStringLiteral("個人資料儲存於此裝置"), QStringLiteral("設定儲存於此裝置"), QStringLiteral("已載入目前設定")};
    for (auto* label : window.findChildren<QLabel*>()) if (label->isVisible()) QVERIFY(!redundant.contains(label->text()));
    QCOMPARE(widget<QLabel>(window, "pageHeading")->text(), QStringLiteral("輸入法設定"));
    capture(window, "60-quiet-settings");
    // An input setting saves by itself and never shows as unsaved.
    auto* smart = widget<QCheckBox>(window, "setting_smart_english");
    smart->click();
    QTRY_VERIFY(widget<QLabel>(window, "settingsStatus")->text().startsWith(QStringLiteral("已儲存")));
    QCOMPARE(llavon::lora::SettingsStore().load().value("smart_english").toBool(), smart->isChecked());
    QVERIFY(!widget<QListWidget>(window, "navigation")->currentItem()->text().endsWith(QStringLiteral("●")));
    smart->click();
    click(window, "settingsAdvancedToggle");
    click(window, "reloadSettings"); QVERIFY(!widget<QLabel>(window, "settingsStatus")->isVisible());
    auto* timeout = widget<QSpinBox>(window, "setting_idle_timeout_seconds");
    auto* saveSettings = widget<QPushButton>(window, "saveSettings");
    QVERIFY(!saveSettings->isEnabled());
    const auto original = timeout->value(); timeout->setValue(original == 256 ? 128 : 256);
    QVERIFY(saveSettings->isEnabled());
    QVERIFY(widget<QListWidget>(window, "navigation")->currentItem()->text().endsWith(QStringLiteral("●")));
    // Undoing the edit is not an unsaved change.
    timeout->setValue(original);
    QVERIFY(!saveSettings->isEnabled()); QVERIFY(!widget<QLabel>(window, "settingsStatus")->isVisible());
    QVERIFY(!widget<QListWidget>(window, "navigation")->currentItem()->text().endsWith(QStringLiteral("●")));
    timeout->setValue(original == 256 ? 128 : 256);
    QVERIFY(widget<QLabel>(window, "settingsStatus")->isVisible());
    QCOMPARE(widget<QLabel>(window, "settingsStatus")->text(), QStringLiteral("尚未儲存"));
    click(window, "saveSettings");
    QTRY_VERIFY(widget<QLabel>(window, "settingsStatus")->text().startsWith(QStringLiteral("已儲存")));
    QVERIFY(widget<QLabel>(window, "settingsStatus")->isVisible());
    QVERIFY(!widget<QPushButton>(window, "saveSettings")->toolTip().isEmpty());
    click(window, "reloadSettings"); QVERIFY(!widget<QLabel>(window, "settingsStatus")->isVisible());
    window.showPage("phrases");
    auto* checked = widget<QLabel>(window, "phraseCheckStatus");
    QVERIFY(!checked->isVisible()); QVERIFY(!widget<QLabel>(window, "phraseStatus")->isVisible());
    click(window, "checkPhrases"); QVERIFY(checked->isVisible()); QCOMPARE(checked->text(), QStringLiteral("檢查通過"));
    click(window, "addFirstPhrase"); QVERIFY(checked->isVisible());
    click(window, "savePhrases");
    QVERIFY(widget<QLabel>(window, "phraseStatus")->isVisible());
    QVERIFY(!QFile::exists(llavon::lora::SettingsStore::phrasesPath()));
    auto* row = phraseRow(window, 0); row->findChild<QLineEdit*>("phraseWord")->setText(QStringLiteral("李拉風"));
    const QStringList readings{QStringLiteral("ㄌㄧˇ"), QStringLiteral("ㄌㄚ"), QStringLiteral("ㄈㄥ")};
    for (int index = 0; index < readings.size(); ++index) {
        auto* reading = row->findChild<QComboBox*>(QStringLiteral("phraseReading_%1").arg(index)); QVERIFY(reading);
        reading->setCurrentIndex(reading->findData(readings[index]));
    }
    QVERIFY(!checked->isVisible()); QVERIFY(widget<QLabel>(window, "phraseStatus")->isVisible());
    click(window, "savePhrases");
    QTRY_VERIFY(widget<QLabel>(window, "phraseStatus")->text().startsWith(QStringLiteral("已儲存")));
    click(window, "reloadPhrases");
    QTRY_VERIFY(widget<QLabel>(window, "phraseStatus")->text().startsWith(QStringLiteral("已重新載入")));
    window.showPage("settings"); window.showPage("phrases");
    QVERIFY(!widget<QLabel>(window, "phraseStatus")->isVisible()); QVERIFY(!checked->isVisible());
    capture(window, "61-quiet-phrases");
    QSignalSpy refreshed(&window, &Manager::refreshed);
    window.showPage("training"); QTRY_VERIFY_WITH_TIMEOUT(refreshed.count() > 0, 10000);
    QVERIFY(!notice->isVisible()); QVERIFY(!widget<QPlainTextEdit>(window, "jobLog")->isVisible());
    capture(window, "62-quiet-training");
    window.showPage("records"); capture(window, "63-quiet-records");
    window.showPage("history");
    auto* graph = widget<llavon::lora::HistoryGraph>(window, "history");
    QVERIFY(graph->toolTip().contains(QStringLiteral("拖曳")));
    QVERIFY(graph->accessibleDescription().contains(QStringLiteral("縮放")));
    capture(window, "64-quiet-history");
    // A quiet idle workspace must still surface errors, including on other pages.
    backend.error(QStringLiteral("測試錯誤")); QVERIFY(notice->isVisible());
    QCOMPARE(notice->text(), QStringLiteral("測試錯誤"));
    window.showPage("settings"); QVERIFY(notice->isVisible());
    QVERIFY(window.close());
}

void NativeTests::phraseEmptyDiscovery() {
    QTemporaryDir directory; QVERIFY(directory.isValid());
    Environment config("XDG_CONFIG_HOME", (directory.path() + "/config").toUtf8());
    Environment phrases("LLAVON_IME_PHRASE_OVERRIDES_PATH", (directory.path() + "/phrases.txt").toUtf8());
    Backend backend(directory.path() + "/missing-backend", {});
    Manager window(&backend, {}, "settings"); window.show();
    click(window, "openGuide");
    auto* topics = widget<QTabWidget>(window, "guideTopics"); topics->setCurrentIndex(2);
    click(window, "guidePhraseList");
    auto* list = widget<llavon::lora::PhraseList>(window, "phraseList");
    auto* empty = widget<QWidget>(window, "phraseEmptyState"); QVERIFY(empty->isVisible());
    QVERIFY(widget<QLabel>(window, "phraseEmptyDescription")->text().contains(QStringLiteral("李拉風")));
    QVERIFY(list->text().isEmpty()); QVERIFY(!QFile::exists(llavon::lora::SettingsStore::phrasesPath()));
    capture(window, "35-phrase-discovery");
    click(window, "addFirstPhrase"); QVERIFY(!empty->isVisible());
    auto* row = phraseRow(window, 0); auto* word = row->findChild<QLineEdit*>("phraseWord");
    QVERIFY(word->text().isEmpty()); word->setText(QStringLiteral("李拉風"));
    const QStringList readings{QStringLiteral("ㄌㄧˇ"), QStringLiteral("ㄌㄚ"), QStringLiteral("ㄈㄥ")};
    for (int index = 0; index < readings.size(); ++index) {
        auto* reading = row->findChild<QComboBox*>(QStringLiteral("phraseReading_%1").arg(index)); QVERIFY(reading);
        const auto selected = reading->findData(readings[index]); QVERIFY(selected >= 0); reading->setCurrentIndex(selected);
    }
    QVERIFY(list->errors().isEmpty()); QVERIFY(!QFile::exists(llavon::lora::SettingsStore::phrasesPath()));
    click(window, "savePhrases");
    llavon::lora::SettingsStore store;
    QCOMPARE(store.loadPhrases(), QStringLiteral("李拉風 ㄌㄧˇ-ㄌㄚ-ㄈㄥ\n"));
    click(window, "openGuide"); QCOMPARE(topics->currentIndex(), 2);
    click(window, "guidePhraseList"); QVERIFY(!empty->isVisible());
    QTest::mouseClick(phraseRow(window, 0)->findChild<QPushButton*>("removePhrase"), Qt::LeftButton);
    QVERIFY(empty->isVisible()); click(window, "savePhrases"); QVERIFY(store.loadPhrases().isEmpty());
    QVERIFY(window.close());
}

void NativeTests::appearanceChanges() {
    QTemporaryDir directory; QVERIFY(directory.isValid());
    Environment config("XDG_CONFIG_HOME", (directory.path() + "/config").toUtf8());
    Environment phrases("LLAVON_IME_PHRASE_OVERRIDES_PATH", (directory.path() + "/phrases.txt").toUtf8());
    llavon::lora::SettingsStore store; store.loadPhrases();
    store.savePhrases(QStringLiteral("拉風 ㄌㄚ-ㄈㄥ\n銀行 ㄧㄣˊ-ㄏㄤˊ\n"));
    const auto original = QApplication::palette();
    const auto restore = qScopeGuard([original] { QApplication::setPalette(original); });
    Backend backend(LLAVON_NATIVE_BACKEND, {"--state-dir", directory.path() + "/training", "--cli", LLAVON_TEST_CLI});
    Manager window(&backend); window.show(); backend.start();
    window.showPage("settings");
    widget<QPushButton>(window, "settingsDetailsToggle")->setChecked(true);
    auto* count = widget<QSpinBox>(window, "setting_candidate_page_size");
    count->setValue(8); // An appearance change must not reconstruct/lose edits.
    for (const bool dark : {false, true}) {
        auto palette = original; palette.setColor(QPalette::Window, dark ? QColor("#202124") : QColor("#f5f5f7"));
        QApplication::setPalette(palette); QCoreApplication::processEvents();
        QCOMPARE(window.palette().color(QPalette::Window).lightness() < 128, dark);
        QCOMPARE(count->value(), 8);
        QVERIFY(!QPixmap(dark ? ":/native/chevron-dark.xpm" : ":/native/chevron-light.xpm").isNull());
        window.showPage("settings"); QVERIFY(count->isVisible());
        capture(window, dark ? "31-settings-dark" : "30-settings-light");
        window.showPage("phrases");
        auto* reading = phraseRow(window, 1)->findChild<QComboBox*>("phraseReading_1");
        const auto index = reading->currentIndex(); reading->setFocus(); QTest::keyClick(reading, index == 0 ? Qt::Key_End : Qt::Key_Home);
        QVERIFY(reading->currentIndex() != index); reading->setCurrentIndex(index);
        capture(window, dark ? "33-phrases-dark" : "32-phrases-light");
        click(window, "savePhrases");
    }
    window.showPage("settings");
    QCOMPARE(store.load().value("candidate_page_size").toInt(), 8);
}

void NativeTests::hostSettingsMigration() {
#ifdef Q_OS_MACOS
    Environment port("LLAVON_IME_SETTINGS_PORT", ("org.llavon-ime.settings.qt-test." + QString::number(QCoreApplication::applicationPid())).toUtf8());
    QTemporaryDir directory;
    Environment config("XDG_CONFIG_HOME", (directory.path() + "/config").toUtf8());
    Backend backend(LLAVON_NATIVE_BACKEND, {"--state-dir", directory.path() + "/training", "--cli", LLAVON_TEST_CLI});
    Manager window(&backend, LLAVON_TEST_GUI); window.show(); backend.start(); window.showPage("updates");
    auto* page = window.findChild<llavon::lora::HostSettingsPage*>("macUpdates"); QVERIFY(page);
    auto* check = page->findChild<QPushButton*>("checkUpdates");
    auto* automatic = page->findChild<QCheckBox*>("automaticUpdates");
    auto* downloads = page->findChild<QCheckBox*>("automaticDownloads");
    auto* status = page->findChild<QLabel*>("hostStatus");
    auto* instructions = page->findChild<QLabel*>("updateInstructions"); QVERIFY(instructions);
    QVERIFY(instructions->text().contains(QStringLiteral("不會自動安裝")));
    QVERIFY(instructions->toolTip().contains(QStringLiteral("顯示安裝提示")));
    QVERIFY(instructions->toolTip().contains(QStringLiteral("系統通知")));
    QVERIFY(instructions->toolTip().contains(QStringLiteral("按鈕會改為「安裝並重新啟動…」")));
    QVERIFY(instructions->text().contains(QStringLiteral("管理員授權")));
    QTRY_VERIFY_WITH_TIMEOUT(status->text().contains(QStringLiteral("尚未連接")), 5000);
    QVERIFY(!check->isEnabled()); QVERIFY(!automatic->isEnabled());
    const auto fixture = qEnvironmentVariable("LLAVON_SETTINGS_HOST_FIXTURE");
    if (fixture.isEmpty()) return;
    QProcess server;
    auto hostEnvironment = QProcessEnvironment::systemEnvironment();
    const auto readyPath = directory.path() + "/download-ready";
    hostEnvironment.insert("LLAVON_TEST_READY_FILE", readyPath);
    server.setProcessEnvironment(hostEnvironment); server.start(fixture, {"--serve"});
    QVERIFY(server.waitForReadyRead(5000)); QVERIFY(server.readAllStandardOutput().contains("READY"));
    const auto cleanup = qScopeGuard([&server] { server.kill(); server.waitForFinished(3000); });
    page->refresh(); QTRY_VERIFY_WITH_TIMEOUT(automatic->isEnabled(), 5000);
    QVERIFY(automatic->isChecked()); QVERIFY(!downloads->isChecked());
    QCOMPARE(check->text(), QStringLiteral("檢查更新…"));
    QTest::mouseClick(automatic, Qt::LeftButton, Qt::NoModifier, QPoint(8, automatic->height() / 2));
    QTRY_VERIFY_WITH_TIMEOUT(automatic->isEnabled(), 5000); QVERIFY(!automatic->isChecked());
    QTest::mouseClick(downloads, Qt::LeftButton, Qt::NoModifier, QPoint(8, downloads->height() / 2));
    QTRY_VERIFY_WITH_TIMEOUT(downloads->isEnabled(), 5000); QVERIFY(downloads->isChecked());
    page->refresh(); QTRY_VERIFY_WITH_TIMEOUT(downloads->isEnabled(), 5000); QVERIFY(downloads->isChecked());
    capture(window, "34-updates-before-download");
    QFile readyFile(readyPath); QVERIFY(readyFile.open(QIODevice::WriteOnly)); readyFile.close();
    // Background readiness must change the visible page via its periodic
    // refresh, without another check/update button click.
    QTRY_COMPARE_WITH_TIMEOUT(check->text(), QStringLiteral("安裝並重新啟動…"), 6000);
    QVERIFY(status->text().contains(QStringLiteral("已下載，可安裝")));
    QTest::mouseClick(check, Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(status->text().contains(QStringLiteral("已下載")), 5000);
    QCOMPARE(check->text(), QStringLiteral("安裝並重新啟動…"));
    QVERIFY(status->text().contains(QStringLiteral("或按「安裝並重新啟動…」")));
    page->refresh(); QTRY_VERIFY_WITH_TIMEOUT(check->isEnabled(), 5000);
    QCOMPARE(check->text(), QStringLiteral("安裝並重新啟動…"));
    capture(window, "34-migrated-updates");
    window.showPage("about");
    auto* diagnostics = window.findChild<llavon::lora::HostSettingsPage*>("hostDiagnostics");
    QTRY_VERIFY_WITH_TIMEOUT(diagnostics->findChild<QLabel*>("hostVersion")->text().contains("migration-test"), 5000);
    capture(window, "35-migrated-status"); window.showPage("updates");
    QTRY_VERIFY_WITH_TIMEOUT(automatic->isEnabled(), 5000);
    server.kill(); QVERIFY(server.waitForFinished(3000));
    page->refresh(); QTRY_VERIFY_WITH_TIMEOUT(status->text().contains(QStringLiteral("尚未連接")), 5000);
    QVERIFY(!downloads->isEnabled()); QVERIFY(!automatic->isEnabled());
    QCOMPARE(check->text(), QStringLiteral("檢查更新…"));
#else
    llavon::lora::HostSettingsPage page(false); page.show();
    QTRY_VERIFY_WITH_TIMEOUT(page.findChild<QLabel*>("hostStatus")->text().contains(QStringLiteral("尚未連接")), 5000);
#endif
}

void NativeTests::controlInteractions() {
    QTemporaryDir directory; QVERIFY(directory.isValid());
    Environment config("XDG_CONFIG_HOME", (directory.path() + "/config").toUtf8());
    Environment phrases("LLAVON_IME_PHRASE_OVERRIDES_PATH", (directory.path() + "/phrases.txt").toUtf8());
    llavon::lora::SettingsStore store; store.loadPhrases(); store.savePhrases(QStringLiteral("銀行 ㄧㄣˊ-ㄏㄤˊ\n"));
    const auto original = QApplication::palette();
    const auto restore = qScopeGuard([original] { QApplication::setPalette(original); });
    Backend backend(LLAVON_NATIVE_BACKEND, {"--state-dir", directory.path() + "/training", "--cli", LLAVON_TEST_CLI});
    Manager window(&backend); window.show(); backend.start(); window.showPage("settings");
    click(window, "settingsDetailsToggle"); click(window, "settingsAdvancedToggle");
    auto* keyboard = widget<QComboBox>(window, "setting_keyboard_layout");
    auto* save = widget<QPushButton>(window, "saveSettings");
    auto popupCapture = [](QComboBox* combo, const QString& name) {
        const auto path = qEnvironmentVariable("LLAVON_UI_CAPTURE_DIR");
        if (!path.isEmpty()) {
            QVERIFY(QDir().mkpath(path));
            QVERIFY(combo->view()->window()->grab().save(path + '/' + name + ".png"));
        }
    };
    for (const bool dark : {false, true}) {
        auto palette = original; palette.setColor(QPalette::Window, dark ? QColor("#202124") : QColor("#f5f5f7"));
        QApplication::setPalette(palette); QCoreApplication::processEvents();
        window.showPage("settings");
        widget<QScrollArea>(window, "settingsScroll")->verticalScrollBar()->setValue(0);
        keyboard->setFocus(); keyboard->showPopup();
        QTRY_VERIFY(keyboard->view()->isVisible());
        popupCapture(keyboard, dark ? "41-keyboard-menu-dark" : "40-keyboard-menu-light");
        const int previous = keyboard->currentIndex();
        QTest::keyClick(keyboard->view(), Qt::Key_End); QTest::keyClick(keyboard->view(), Qt::Key_Escape);
        QCOMPARE(keyboard->currentIndex(), previous); // Escape must cancel the pending choice.
        keyboard->showPopup(); QTRY_VERIFY(keyboard->view()->isVisible());
        const int target = previous == 0 ? 1 : 0;
        const auto index = keyboard->model()->index(target, keyboard->modelColumn());
        QTest::mouseClick(keyboard->view()->viewport(), Qt::LeftButton, Qt::NoModifier, keyboard->view()->visualRect(index).center());
        QTRY_COMPARE(keyboard->currentIndex(), target);
        const auto local = QPointF(keyboard->rect().center());
        QWheelEvent wheel(local, keyboard->mapToGlobal(local.toPoint()), QPoint(), QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(keyboard, &wheel); QCOMPARE(keyboard->currentIndex(), target);
        const auto geometry = save->geometry(); save->setFocus(); QCoreApplication::processEvents();
        QCOMPARE(save->geometry(), geometry); // The focus ring cannot change the button's footprint.
        capture(window, dark ? "43-controls-dark" : "42-controls-light");
        auto* pageSize = widget<QSpinBox>(window, "setting_candidate_page_size");
        const auto oldSize = pageSize->value();
        QTest::mouseClick(pageSize, Qt::LeftButton, Qt::NoModifier, QPoint(pageSize->width() - 13, 8));
        QCOMPARE(pageSize->value(), oldSize + 1);
        QTest::mouseClick(pageSize, Qt::LeftButton, Qt::NoModifier, QPoint(pageSize->width() - 13, pageSize->height() - 8));
        QCOMPARE(pageSize->value(), oldSize);
        QTest::mouseMove(save, save->rect().center());
        QTest::mousePress(save, Qt::LeftButton);
        capture(window, dark ? "53-button-pressed-dark" : "52-button-pressed-light");
        QTest::mouseRelease(save, Qt::LeftButton);
        QCOMPARE(save->geometry(), geometry);
        window.showPage("phrases");
        auto* reading = phraseRow(window, 0)->findChild<QComboBox*>("phraseReading_1");
        reading->showPopup(); QTRY_VERIFY(reading->view()->isVisible());
        popupCapture(reading, dark ? "45-readings-menu-dark" : "44-readings-menu-light");
        const auto current = reading->currentIndex();
        QTest::keyClick(reading->view(), Qt::Key_Home); QTest::keyClick(reading->view(), Qt::Key_Return);
        QVERIFY(reading->currentIndex() >= 0); reading->setCurrentIndex(current);
        click(window, "savePhrases");
        window.showPage("training");
        QVERIFY(widget<QLabel>(window, "trainPasswordLabel")->isVisible() == widget<QLineEdit>(window, "trainPassword")->isVisible());
        auto* strength = widget<QComboBox>(window, "strength");
        strength->showPopup(); QTRY_VERIFY(strength->view()->isVisible());
        popupCapture(strength, dark ? "47-strength-menu-dark" : "46-strength-menu-light");
        QTest::keyClick(strength->view(), Qt::Key_Escape);
        auto* cancel = widget<QPushButton>(window, "cancelJob");
        QVERIFY(!cancel->isEnabled()); QSignalSpy cancelled(cancel, &QPushButton::clicked);
        QTest::mouseClick(cancel, Qt::LeftButton); QCOMPARE(cancelled.count(), 0);
        capture(window, dark ? "49-training-controls-dark" : "48-training-controls-light");
    }
    window.showPage("settings");
    QCOMPARE(store.load().value("keyboard_layout").toString(), keyboard->currentData().toString());
    window.resize(800, 620); widget<QScrollArea>(window, "settingsScroll")->verticalScrollBar()->setValue(0);
    capture(window, "50-controls-compact");
    // The settings page scrolls vertically; no control may overflow sideways.
    QCOMPARE(widget<QScrollArea>(window, "settingsScroll")->horizontalScrollBar()->maximum(), 0);
    for (auto* combo : window.findChildren<QComboBox*>()) if (combo->isVisible()) {
        const QRect bounds(combo->mapTo(&window, QPoint()), combo->size());
        QVERIFY(bounds.left() >= 0); QVERIFY(bounds.right() < window.width());
        if (!combo->visibleRegion().isEmpty() && combo->visibleRegion().boundingRect() == combo->rect())
            QVERIFY(window.rect().contains(bounds));
    }
    QWidget standalone; QVBoxLayout layout(&standalone);
    llavon::lora::NativeComboBox longNames(&standalone); layout.addWidget(&longNames);
    llavon::lora::applyAppearance(&standalone); longNames.setFixedWidth(220);
    for (int i = 0; i < 14; ++i) longNames.addItem(QStringLiteral("訓練版本 %1：").arg(i) + QString(100, QChar(0x9577)));
    standalone.show(); QVERIFY(QTest::qWaitForWindowExposed(&standalone));
    longNames.setFocus(); longNames.showPopup(); QTRY_VERIFY(longNames.view()->isVisible());
    const auto closePopup = qScopeGuard([&longNames] { longNames.hidePopup(); });
    QVERIFY(longNames.view()->window()->height() < 380);
    QVERIFY(longNames.view()->width() <= 460);
    const auto last = longNames.model()->index(13, 0); longNames.view()->scrollTo(last);
    QCoreApplication::processEvents();
    popupCapture(&longNames, "51-long-names-menu");
    QTest::qWait(150);
    QCOMPARE(longNames.view()->indexAt(longNames.view()->visualRect(last).center()), last);
    QTest::mouseMove(longNames.view()->viewport(), longNames.view()->visualRect(last).center());
    QVERIFY(longNames.view()->viewport()->rect().contains(longNames.view()->visualRect(last).center()));
    QTRY_COMPARE(longNames.view()->currentIndex(), last);
    QTest::mouseClick(longNames.view()->viewport(), Qt::LeftButton, Qt::NoModifier, longNames.view()->visualRect(last).center());
    QTRY_COMPARE(longNames.currentIndex(), 13); QCOMPARE(longNames.toolTip(), longNames.currentText());
}

QTEST_MAIN(NativeTests)
#include "lora_native_tests.moc"
