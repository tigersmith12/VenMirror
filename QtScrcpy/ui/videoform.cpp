// #include <QDesktopWidget>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileDialog>
#include <QSaveFile>
#include <QStandardPaths>
#include <QFontMetrics>
#include <QGridLayout>
#include <QHeaderView>
#include <QFormLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QLineF>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QShortcut>
#include <QStyle>
#include <QStyleOption>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QTextStream>
#include <QTimer>
#include <QWindow>
#include <QtWidgets/QHBoxLayout>

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QStringConverter>
#endif

#if defined(Q_OS_WIN32)
#include <Windows.h>
#endif

#include "../gamepad/gamepadlayoutdialog.h"
#include "../gamepad/gamepadpreset.h"
#include "adbprocess.h"
#include "config.h"
#include "iconhelper.h"
#include "keymap.h"
#include "qyuvopenglwidget.h"
#include "toolform.h"
#include "mousetap/mousetap.h"
#include "ui_videoform.h"
#include "videoform.h"

#ifdef Q_OS_MACOS
#include "metalvideowindow.h"
#endif

VideoForm::VideoForm(bool framelessWindow, bool skin, bool showToolbar, int decodeMode, QWidget *parent) : QWidget(parent), ui(new Ui::videoForm), m_skin(skin), m_decodeMode(decodeMode)
{
    ui->setupUi(this);
    m_flexResizeTimer.setSingleShot(true);
    m_flexResizeTimer.setInterval(300);
    connect(&m_flexResizeTimer, &QTimer::timeout, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (device && device->isFlexDisplay() && !m_pendingDisplaySize.isEmpty()) {
            device->resizeDisplay(m_pendingDisplaySize);
        }
    });
    m_gamepadTimer.setInterval(16);
    connect(&m_gamepadTimer, &QTimer::timeout, this, [this]() {
        if (!m_gamepadOpen) return;
        const qint64 elapsed = m_gamepadClock.restart();
        m_gamepadState.advance(static_cast<unsigned int>(qBound<qint64>(0, elapsed, 500)));
        sendVirtualGamepadReport();
    });
    initUI();
    installShortcut();
    updateShowSize(size());
    bool vertical = size().height() > size().width();
    this->show_toolbar = showToolbar;
    if (m_skin) {
        updateStyleSheet(vertical);
    }
    if (framelessWindow) {
        setWindowFlags(windowFlags() | Qt::FramelessWindowHint);
    }

    // 监听显示器增删：副屏被拔掉时，位于该屏幕上的窗口会变成"幽灵窗口"
    // （坐标仍在已断开的屏幕区域）。这里在屏幕配置变化后做一次越界检查，
    // 必要时把窗口移回主屏。延迟执行是为了等 Qt/系统完成屏幕布局更新。
    //
    // Windows 上 screenRemoved 的触发时机与屏幕布局更新并不完全同步，
    // 因此做多次延迟重试，确保在布局稳定后仍能完成回收。
    connect(qApp, &QGuiApplication::screenAdded, this, [this]() {
        QTimer::singleShot(300, this, [this]() { ensureOnScreen(); });
        QTimer::singleShot(1000, this, [this]() { ensureOnScreen(); });
    });
    connect(qApp, &QGuiApplication::screenRemoved, this, [this]() {
        QTimer::singleShot(300, this, [this]() { ensureOnScreen(); });
        QTimer::singleShot(1000, this, [this]() { ensureOnScreen(); });
        QTimer::singleShot(2000, this, [this]() { ensureOnScreen(); });
    });
}

VideoForm::~VideoForm()
{
    stopVirtualGamepad();
    delete ui;
}

// UHID operations have no success acknowledgement. The preflight prevents
// known failures, but device policies may still reject UHID_CREATE later.
void VideoForm::startVirtualGamepad()
{
    if (m_gamepadClosing || m_gamepadOpen || m_serial.isEmpty()) return;
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (!device || device->isCameraMode()) return;

    const unsigned int generation = ++m_gamepadGeneration;
    const QString serial = m_serial;
    QPointer<qsc::IDevice> originalDevice = device;
    auto *probe = new qsc::AdbProcess(this);
    connect(probe, &qsc::AdbProcess::adbProcessResult, this,
            [this, probe, generation, serial, originalDevice](qsc::AdbProcess::ADB_EXEC_RESULT result) {
        if (result == qsc::AdbProcess::AER_SUCCESS_START) return;
        const QString output = probe->getStdOut().trimmed();
        probe->deleteLater();
        if (m_gamepadClosing || generation != m_gamepadGeneration || serial != m_serial
            || !originalDevice || originalDevice != qsc::IDeviceManage::getInstance().getDevice(serial)) return;
        bool ok = false;
        const int sdk = output.section(QLatin1Char(':'), 1, 1).trimmed().toInt(&ok);
        if (result != qsc::AdbProcess::AER_SUCCESS_EXEC || !output.startsWith(QLatin1String("READY:"))
            || !ok || sdk < 23 || originalDevice->isCameraMode()) {
            qWarning() << "Virtual gamepad unavailable: Android 6+ and shell access to /dev/uhid are required";
            return;
        }
        const auto descriptor = gamepad::reportDescriptor();
        originalDevice->uhidCreate(3, 0x045e, 0x028e, QStringLiteral("Microsoft X-Box 360 Pad"),
                                   QByteArray(reinterpret_cast<const char *>(descriptor.data()),
                                              static_cast<int>(descriptor.size())));
        m_gamepadOpen = true;
        m_lastGamepadReport.clear();
        resetVirtualGamepad();
        m_gamepadClock.start();
        m_gamepadTimer.start();
    });
    // Execute as the same adb shell user used to launch scrcpy-server.
    probe->execute(serial, QStringList() << QStringLiteral("shell")
        << QStringLiteral("if [ -r /dev/uhid ] && [ -w /dev/uhid ]; then echo READY:$(getprop ro.build.version.sdk); else echo NO; fi"));
}

void VideoForm::stopVirtualGamepad()
{
    m_gamepadClosing = true;
    ++m_gamepadGeneration;
    m_gamepadTimer.stop();
    if (m_gamepadOpen) {
        resetVirtualGamepad();
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (device && !device->isCameraMode()) device->uhidDestroy(3);
    }
    m_gamepadOpen = false;
    m_gamepadCaptured.clear();
    m_lastGamepadReport.clear();
}

void VideoForm::sendVirtualGamepadReport(bool force)
{
    if (!m_gamepadOpen) return;
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (!device || device->isCameraMode()) return;
    const auto bytes = m_gamepadState.report().bytes();
    const QByteArray report(reinterpret_cast<const char *>(bytes.data()), static_cast<int>(bytes.size()));
    if (force || report != m_lastGamepadReport) {
        device->uhidInput(3, report);
        m_lastGamepadReport = report;
    }
}

void VideoForm::resetVirtualGamepad()
{
    m_gamepadState.reset();
    sendVirtualGamepadReport();
}

bool VideoForm::routeGamepadInput(int input, bool pressed)
{
    if (!pressed) {
        if (!m_gamepadCaptured.remove(input)) return false;
        m_gamepadState.input(input, false);
        m_gamepadState.advance(0);
        sendVirtualGamepadReport();
        return true;
    }
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (!m_gamepadOpen || m_editing || !device || device->isCameraMode()
        || !device->isCurrentCustomKeymap()) {
        m_gamepadCaptured.remove(input);
        return false;
    }
    if (!m_gamepadState.input(input, true)) return false;
    m_gamepadCaptured.insert(input);
    m_gamepadState.advance(0);
    sendVirtualGamepadReport();
    return true;
}

Qt::MouseButtons VideoForm::gamepadForwardedButtons(Qt::MouseButtons buttons) const
{
    const Qt::MouseButton candidates[] = {Qt::LeftButton, Qt::RightButton, Qt::MiddleButton,
                                           Qt::XButton1, Qt::XButton2};
    for (Qt::MouseButton button : candidates) {
        if (m_gamepadCaptured.contains(gamepad::mouseInput(static_cast<int>(button)))) {
            buttons.setFlag(button, false);
        }
    }
    return buttons;
}

void VideoForm::importGamepadLayout()
{
    if (m_editing) return;
    const QString path = QFileDialog::getOpenFileName(this, tr("Import controller layout"), QString(), tr("JSON files (*.json)"));
    if (path.isEmpty()) return;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, tr("Controller layout"), tr("Could not open the layout file."));
        return;
    }
    const QByteArray json = file.readAll();
    const QFileDevice::FileError readError = file.error();
    file.close();
    if (readError != QFileDevice::NoError) {
        QMessageBox::warning(this, tr("Controller layout"), tr("Could not read the layout file."));
        return;
    }
    std::vector<gamepad::Binding> bindings;
    QString error;
    if (!gamepad::parseLayout(json, &bindings, &error)) {
        QMessageBox::warning(this, tr("Controller layout"), error);
        return;
    }
    if (!saveGamepadLayout(json, &error)) {
        if (!error.isEmpty()) QMessageBox::warning(this, tr("Controller layout"), error);
        return;
    }
    if (!m_gamepadOpen) startVirtualGamepad();
}

bool VideoForm::saveGamepadLayout(const QByteArray &json, QString *error)
{
    QByteArray preset;
    QByteArray current = m_activeKeymapJson.toUtf8();
    if (current.trimmed().isEmpty()) current = QByteArrayLiteral("{\"switchKey\":\"Key_F\",\"keyMapNodes\":[]}");
    if (!gamepad::withPresetLayout(current, json, &preset, error)) return false;

    QString directory = QString::fromLocal8Bit(qgetenv("QTSCRCPY_KEYMAP_PATH"));
    if (directory.isEmpty()) directory = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/keymap";
    if (directory.isEmpty() || !QDir().mkpath(directory)) {
        if (error) *error = tr("Could not create the keymap directory.");
        return false;
    }
    bool ok = false;
    const QString defaultName = QFileInfo(m_activeKeymapFilePath).completeBaseName();
    const QString name = QInputDialog::getText(this, tr("Save controller preset"), tr("Preset name:"),
                                               QLineEdit::Normal, defaultName, &ok);
    if (!ok) {
        if (error) error->clear();
        return false;
    }
    const QString fileName = sanitizeKeymapFileName(name);
    if (fileName.isEmpty() || fileName.compare(QStringLiteral("profiles.json"), Qt::CaseInsensitive) == 0) {
        if (error) *error = tr("Invalid preset name.");
        return false;
    }
    const QString target = QDir(directory).filePath(fileName);
    const QString defaultTarget = QDir(QString::fromLocal8Bit(qgetenv("QTSCRCPY_DEFAULT_KEYMAP_PATH"))).filePath(fileName);
    const bool sameFile = !m_activeKeymapFilePath.isEmpty()
        && QFileInfo(target).absoluteFilePath() == QFileInfo(m_activeKeymapFilePath).absoluteFilePath();
    if (!sameFile && (QFileInfo::exists(target) || QFileInfo::exists(defaultTarget))
        && QMessageBox::question(this, tr("Save controller preset"),
                                 tr("%1 already exists. Replace it?").arg(fileName),
                                 QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) {
        if (error) error->clear();
        return false;
    }
    QSaveFile saved(target);
    if (!saved.open(QIODevice::WriteOnly) || saved.write(preset) != preset.size() || !saved.commit()) {
        if (error) *error = tr("Could not save the preset: %1").arg(saved.errorString());
        return false;
    }
    releaseHeldInputs();
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (device) {
        if (device->isCurrentCustomKeymap()) device->setGameMap(false);
        device->updateScript(QString::fromUtf8(preset));
    }
    setActiveKeymapJson(QString::fromUtf8(preset), target);
    emit keymapSaved(fileName);
    return true;
}

void VideoForm::editGamepadLayout()
{
    if (m_editing) return;
    const QJsonObject active = QJsonDocument::fromJson(m_activeKeymapJson.toUtf8()).object();
    QByteArray json;
    if (active.value(QStringLiteral("virtualGamepad")).isObject()) {
        json = QJsonDocument(active.value(QStringLiteral("virtualGamepad")).toObject()).toJson();
    } else {
        // Keep the previous standalone controller layout as an optional
        // starting point; it is not deleted or silently applied to other maps.
        const QString legacy = QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
            .filePath(QStringLiteral("gamepad-layout.json"));
        const QString defaultLayout = QDir(QString::fromLocal8Bit(qgetenv("QTSCRCPY_DEFAULT_KEYMAP_PATH")))
            .filePath(QStringLiteral("gamepad/xbox-default.json"));
        QFile file(QFileInfo::exists(legacy) ? legacy : defaultLayout);
        if (!file.open(QIODevice::ReadOnly)) {
            QMessageBox::warning(this, tr("Controller layout"), tr("Could not open the layout."));
            return;
        }
        json = file.readAll();
        const QFileDevice::FileError readError = file.error();
        file.close();
        if (readError != QFileDevice::NoError) {
            QMessageBox::warning(this, tr("Controller layout"), tr("Could not read the layout file."));
            return;
        }
    }
    QString error;
    std::vector<gamepad::Binding> bindings;
    if (!gamepad::parseLayout(json, &bindings, &error)) {
        QMessageBox::warning(this, tr("Controller layout"), error);
        return;
    }
    releaseHeldInputs();
    int reservedInput = 0;
    if (!m_overlayKeyMap.isNull()) {
        reservedInput = m_overlayKeyMap->isSwitchOnKeyboard() ? m_overlayKeyMap->getSwitchKey()
            : gamepad::mouseInput(m_overlayKeyMap->getSwitchKey());
    }
    GamepadLayoutDialog dialog(json, reservedInput, this);
    for (;;) {
        if (dialog.exec() != QDialog::Accepted) return;
        const QByteArray updated = dialog.json();
        if (gamepad::parseLayout(updated, &bindings, &error) && saveGamepadLayout(updated, &error)) break;
        if (error.isEmpty()) continue;
        QMessageBox::warning(this, tr("Controller layout"), error);
        // Keep the edited bindings so the user can retry or cancel.
    }
    if (!m_gamepadOpen) startVirtualGamepad();
}

namespace {
struct ControllerTipControl { const char *name; int row; int column; };
const ControllerTipControl controllerTipControls[] = {
    {"LT", 0, 0}, {"LB", 0, 1}, {"Back", 0, 3}, {"Guide", 0, 4}, {"Start", 0, 5}, {"RB", 0, 7}, {"RT", 0, 8},
    {"LY-", 1, 1}, {"DpadUp", 1, 3}, {"Y", 1, 7},
    {"LX-", 2, 0}, {"L3", 2, 1}, {"LX+", 2, 2}, {"DpadLeft", 2, 3}, {"DpadRight", 2, 5}, {"X", 2, 6}, {"B", 2, 8},
    {"LY+", 3, 1}, {"DpadDown", 3, 3}, {"A", 3, 7},
    {"RY-", 4, 7}, {"RX-", 5, 6}, {"R3", 5, 7}, {"RX+", 5, 8}, {"RY+", 6, 7}
};

QString tipBindingNames(const QJsonValue &value)
{
    QStringList names;
    for (const QJsonValue &input : value.toArray()) {
        if (input.isString()) names << input.toString();
    }
    return names.join(QStringLiteral(", "));
}

QTableWidgetItem *tipReadOnlyItem(const QString &text)
{
    auto *item = new QTableWidgetItem(text);
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    return item;
}

void configureTipTable(QTableWidget *table, const QStringList &headers)
{
    table->setColumnCount(headers.size());
    table->setHorizontalHeaderLabels(headers);
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    table->verticalHeader()->hide();
}
}

void VideoForm::editPresetTips()
{
    if (m_editing) return;
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(m_activeKeymapJson.toUtf8(), &parseError);
    if (m_activeKeymapFilePath.isEmpty() || parseError.error != QJsonParseError::NoError || !document.isObject()) {
        QMessageBox::information(this, tr("Preset tips"), tr("Select and apply a keymap preset first."));
        return;
    }
    QJsonObject root = document.object();
    const QJsonArray nodes = root.value(QStringLiteral("keyMapNodes")).toArray();
    const QJsonObject controller = root.value(QStringLiteral("virtualGamepad")).toObject();
    const QJsonObject bindings = controller.value(QStringLiteral("bindings")).toObject();
    const QJsonObject tips = controller.value(QStringLiteral("tips")).toObject();

    releaseHeldInputs();
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Preset tips and comments"));
    dialog.resize(850, 620);
    auto *layout = new QVBoxLayout(&dialog);
    auto *hint = new QLabel(tr("Edit the descriptions shown while holding F1. These descriptions do not change bindings."), &dialog);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto *tabs = new QTabWidget(&dialog);
    layout->addWidget(tabs);
    auto *touchTable = new QTableWidget(tabs);
    configureTipTable(touchTable, QStringList() << tr("Control") << tr("Key") << tr("Tip / comment"));
    for (int i = 0; i < nodes.size(); ++i) {
        if (!nodes.at(i).isObject()) continue;
        const QJsonObject node = nodes.at(i).toObject();
        const int row = touchTable->rowCount();
        touchTable->insertRow(row);
        auto *type = tipReadOnlyItem(node.value(QStringLiteral("type")).toString());
        type->setData(Qt::UserRole, i);
        touchTable->setItem(row, 0, type);
        QString key = node.value(QStringLiteral("key")).toString();
        if (key.isEmpty() && node.contains(QStringLiteral("upKey"))) {
            key = QStringLiteral("%1 / %2 / %3 / %4")
                .arg(node.value(QStringLiteral("upKey")).toString(), node.value(QStringLiteral("leftKey")).toString(),
                     node.value(QStringLiteral("downKey")).toString(), node.value(QStringLiteral("rightKey")).toString());
        }
        touchTable->setItem(row, 1, tipReadOnlyItem(key));
        touchTable->setItem(row, 2, new QTableWidgetItem(node.value(QStringLiteral("comment")).toString()));
    }
    tabs->addTab(touchTable, tr("Touch controls"));

    QTableWidget *padTable = nullptr;
    if (!controller.isEmpty()) {
        auto *padPage = new QWidget(tabs);
        auto *padLayout = new QVBoxLayout(padPage);
        auto *diagram = new QGridLayout;
        for (const ControllerTipControl &control : controllerTipControls) {
            const QString name = QString::fromLatin1(control.name);
            const QString bound = tipBindingNames(bindings.value(name));
            auto *label = new QLabel(name + QStringLiteral("\n") + (bound.isEmpty() ? tr("Unbound") : bound), padPage);
            label->setAlignment(Qt::AlignCenter);
            label->setFrameStyle(QFrame::StyledPanel | QFrame::Raised);
            diagram->addWidget(label, control.row, control.column);
        }
        padLayout->addLayout(diagram);
        padTable = new QTableWidget(padPage);
        configureTipTable(padTable, QStringList() << tr("Button") << tr("Bound input") << tr("Tip / comment"));
        for (const ControllerTipControl &control : controllerTipControls) {
            const QString name = QString::fromLatin1(control.name);
            const int row = padTable->rowCount();
            padTable->insertRow(row);
            padTable->setItem(row, 0, tipReadOnlyItem(name));
            padTable->setItem(row, 1, tipReadOnlyItem(tipBindingNames(bindings.value(name))));
            padTable->setItem(row, 2, new QTableWidgetItem(tips.value(name).toString()));
        }
        padLayout->addWidget(padTable);
        tabs->addTab(padPage, tr("Controller"));
    }
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    for (;;) {
        if (dialog.exec() != QDialog::Accepted) return;
        QJsonArray updatedNodes = nodes;
        for (int row = 0; row < touchTable->rowCount(); ++row) {
            const int index = touchTable->item(row, 0)->data(Qt::UserRole).toInt();
            QJsonObject node = updatedNodes.at(index).toObject();
            const QString comment = touchTable->item(row, 2)->text();
            if (comment.isEmpty()) node.remove(QStringLiteral("comment"));
            else node.insert(QStringLiteral("comment"), comment);
            updatedNodes.replace(index, node);
        }
        if (root.contains(QStringLiteral("keyMapNodes"))) root.insert(QStringLiteral("keyMapNodes"), updatedNodes);
        if (padTable) {
            QJsonObject updatedTips = tips;
            for (int row = 0; row < padTable->rowCount(); ++row) {
                const QString name = padTable->item(row, 0)->text();
                const QString text = padTable->item(row, 2)->text();
                if (text.isEmpty()) updatedTips.remove(name);
                else updatedTips.insert(name, text);
            }
            QJsonObject updatedController = controller;
            if (updatedTips.isEmpty()) updatedController.remove(QStringLiteral("tips"));
            else updatedController.insert(QStringLiteral("tips"), updatedTips);
            root.insert(QStringLiteral("virtualGamepad"), updatedController);
        }
        const QByteArray updated = QJsonDocument(root).toJson(QJsonDocument::Indented);
        const QFileInfo target(m_activeKeymapFilePath);
        if (!QDir().mkpath(target.absolutePath())) {
            QMessageBox::warning(this, tr("Preset tips"), tr("Could not create the keymap directory."));
            continue;
        }
        QSaveFile file(m_activeKeymapFilePath);
        if (!file.open(QIODevice::WriteOnly) || file.write(updated) != updated.size() || !file.commit()) {
            QMessageBox::warning(this, tr("Preset tips"), tr("Could not save the preset: %1").arg(file.errorString()));
            continue;
        }
        releaseHeldInputs();
        setActiveKeymapJson(QString::fromUtf8(updated), m_activeKeymapFilePath);
        break;
    }
}

bool VideoForm::isMetalMode() const
{
#ifdef Q_OS_MACOS
    return !m_metalWidget.isNull();
#else
    return false;
#endif
}

QWidget* VideoForm::videoWidget() const
{
#ifdef Q_OS_MACOS
    if (isMetalMode()) {
        return m_metalWidget.data();
    }
#endif
    return m_videoWidget.data();
}

void VideoForm::initUI()
{
    if (m_skin) {
        QPixmap phone;
        if (phone.load(":/res/phone.png")) {
            m_widthHeightRatio = 1.0f * phone.width() / phone.height();
        }

#ifndef Q_OS_MACOS
        // mac下去掉标题栏影响showfullscreen
        // 去掉标题栏
        setWindowFlags(windowFlags() | Qt::FramelessWindowHint);
        // 根据图片构造异形窗口
        setAttribute(Qt::WA_TranslucentBackground);
#endif
    }

#ifdef Q_OS_MACOS
    // Apple Silicon: 使用 VideoToolbox + Metal 渲染
    if (m_decodeMode == 1) {
        m_metalWidget = new MetalVideoWidget();
        ui->keepRatioWidget->setWidget(m_metalWidget);

        // FPS label 作为 Metal widget 的子控件
        m_fpsLabel = new QLabel(m_metalWidget);
    } else
#endif
    {
        // OpenGL 路径（原有逻辑）
        m_videoWidget = new QYUVOpenGLWidget();
        m_videoWidget->hide();
        ui->keepRatioWidget->setWidget(m_videoWidget);

        // FPS label 作为 OpenGL widget 的子控件
        m_fpsLabel = new QLabel(m_videoWidget);
    }

    ui->keepRatioWidget->setWidthHeightRatio(m_widthHeightRatio);

    QFont ft;
    ft.setPointSize(15);
    ft.setWeight(QFont::Light);
    ft.setBold(true);
    m_fpsLabel->setFont(ft);
    m_fpsLabel->move(5, 15);
    m_fpsLabel->setMinimumWidth(100);
    m_fpsLabel->setStyleSheet(R"(QLabel {color: #00FF00;})");

    setMouseTracking(true);
    if (m_videoWidget) {
        m_videoWidget->setMouseTracking(true);
    }
    ui->keepRatioWidget->setMouseTracking(true);
}

QRect VideoForm::getGrabCursorRect()
{
    QRect rc;
    QWidget *vw = videoWidget();
#if defined(Q_OS_WIN32)
    rc = QRect(ui->keepRatioWidget->mapToGlobal(vw->pos()), vw->size());
    // high dpi support
    rc.setTopLeft(rc.topLeft() * vw->devicePixelRatioF());
    rc.setBottomRight(rc.bottomRight() * vw->devicePixelRatioF());

    rc.setX(rc.x() + 10);
    rc.setY(rc.y() + 10);
    rc.setWidth(rc.width() - 20);
    rc.setHeight(rc.height() - 20);
#elif defined(Q_OS_MACOS)
    rc = vw->geometry();
    rc.setTopLeft(ui->keepRatioWidget->mapToGlobal(rc.topLeft()));
    rc.setBottomRight(ui->keepRatioWidget->mapToGlobal(rc.bottomRight()));

    rc.setX(rc.x() + 10);
    rc.setY(rc.y() + 10);
    rc.setWidth(rc.width() - 20);
    rc.setHeight(rc.height() - 20);
#elif defined(Q_OS_LINUX)
    rc = QRect(ui->keepRatioWidget->mapToGlobal(vw->pos()), vw->size());
    // high dpi support -- taken from the WIN32 section and untested
    rc.setTopLeft(rc.topLeft() * vw->devicePixelRatioF());
    rc.setBottomRight(rc.bottomRight() * vw->devicePixelRatioF());

    rc.setX(rc.x() + 10);
    rc.setY(rc.y() + 10);
    rc.setWidth(rc.width() - 20);
    rc.setHeight(rc.height() - 20);
#endif
    return rc;
}

const QSize &VideoForm::frameSize()
{
    return m_frameSize;
}

void VideoForm::resizeSquare()
{
    QRect screenRect = getScreenRect();
    if (screenRect.isEmpty()) {
        qWarning() << "getScreenRect is empty";
        return;
    }
    resize(screenRect.height(), screenRect.height());
}

void VideoForm::removeBlackRect()
{
    resize(ui->keepRatioWidget->goodSize());
}

void VideoForm::showFPS(bool show)
{
    if (!m_fpsLabel) {
        return;
    }
    m_fpsLabel->setVisible(show);
}

void VideoForm::updateRender(int width, int height, uint8_t* dataY, uint8_t* dataU, uint8_t* dataV, int linesizeY, int linesizeU, int linesizeV)
{
    if (isMetalMode()) {
        // Metal 路径不通过此方法渲染，使用 onFrameMetal
        return;
    }

    if (!m_videoWidget) {
        return;
    }

    if (m_videoWidget->isHidden()) {
        if (m_loadingWidget) {
            m_loadingWidget->close();
        }
        m_videoWidget->show();
    }

    if (!m_flexDisplay) {
        updateShowSize(QSize(width, height));
    } else {
        m_frameSize = QSize(width, height);
    }
    m_videoWidget->setFrameSize(QSize(width, height));
    m_videoWidget->updateTextures(dataY, dataU, dataV, linesizeY, linesizeU, linesizeV);
}

void VideoForm::setSerial(const QString &serial)
{
    m_serial = serial;
    m_gamepadClosing = false;
    // The device is registered immediately after setSerial returns.
    QTimer::singleShot(0, this, [this]() { startVirtualGamepad(); });
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    m_flexDisplay = device && device->isFlexDisplay();
    if (m_flexDisplay) {
        ui->keepRatioWidget->setWidthHeightRatio(-1.0f);
    }
}

void VideoForm::showToolForm(bool show)
{
    if (!m_toolForm) {
        m_toolForm = new ToolForm(this, ToolForm::AP_OUTSIDE_RIGHT);
        m_toolForm->setSerial(m_serial);
    }
    m_toolForm->move(pos().x() + geometry().width(), pos().y() + 30);
    m_toolForm->setVisible(show);
}

void VideoForm::moveCenter()
{
    QRect screenRect = getScreenRect();
    if (screenRect.isEmpty()) {
        qWarning() << "getScreenRect is empty";
        return;
    }
    // 窗口居中
    move(screenRect.center() - QRect(0, 0, size().width(), size().height()).center());
}

bool VideoForm::isRectOnAnyScreen(const QRect &rect) const
{
    const QList<QScreen *> screens = QGuiApplication::screens();
    for (QScreen *screen : screens) {
        if (!screen) {
            continue;
        }
        // 用 intersects 而非 contains：窗口只要有一部分可见就认为在屏内，
        // 允许用户把窗口放在屏幕边缘（部分露出）的情况。
        if (screen->availableGeometry().intersects(rect)) {
            return true;
        }
    }
    return false;
}

void VideoForm::ensureOnScreen()
{
    // 全屏状态下由系统接管，不必干预
    if (isFullScreen()) {
        return;
    }

    // 使用 frameGeometry 而非 geometry：前者包含窗口边框，
    // 更能反映窗口真实占用的屏幕区域。
    const QRect curRect = frameGeometry();
    if (isRectOnAnyScreen(curRect)) {
        return;
    }

    // 当前窗口已完全落在所有屏幕之外（典型场景：副屏被拔掉后
    // 窗口坐标仍停留在已断开的屏幕区域）。移回主屏并居中。
    //
    // 注意：此处不能直接调用 moveCenter()。因为 getScreenRect() 会优先
    // 取窗口当前所属的 QScreen，而窗口此时正位于已失效的屏幕区域，
    // 可能得到错误的目标位置。因此这里显式取主屏的可用区域来计算。
    qWarning() << "window is off-screen, moving back to primary screen. rect =" << curRect;

    QScreen *primary = QGuiApplication::primaryScreen();
    if (!primary) {
        qWarning() << "no primary screen available, skip off-screen recovery";
        return;
    }

    const QRect avail = primary->availableGeometry();
    if (avail.isEmpty()) {
        return;
    }

    const QPoint target = avail.center() - QRect(0, 0, size().width(), size().height()).center();
    move(target);
    qWarning() << "window recovered to" << target;
}

void VideoForm::installShortcut()
{
    QShortcut *shortcut = nullptr;

    // switchFullScreen
    shortcut = new QShortcut(QKeySequence("Ctrl+f"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        switchFullScreen();
    });

    // resizeSquare
    shortcut = new QShortcut(QKeySequence("Ctrl+g"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() { resizeSquare(); });

    // removeBlackRect
    shortcut = new QShortcut(QKeySequence("Ctrl+w"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() { removeBlackRect(); });

    // postGoHome
    shortcut = new QShortcut(QKeySequence("Ctrl+h"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        device->postGoHome();
    });

    // postGoBack
    shortcut = new QShortcut(QKeySequence("Ctrl+b"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        device->postGoBack();
    });

    // postAppSwitch
    shortcut = new QShortcut(QKeySequence("Ctrl+s"), this);
    // En edición Ctrl+S guarda el mapa: se guarda el puntero para
    // desactivar este atajo mientras el editor está abierto.
    m_shortcutAppSwitch = shortcut;
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        emit device->postAppSwitch();
    });

    // postGoMenu
    shortcut = new QShortcut(QKeySequence("Ctrl+m"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        device->postGoMenu();
    });

    // postVolumeUp
    shortcut = new QShortcut(QKeySequence("Ctrl+up"), this);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        emit device->postVolumeUp();
    });

    // postVolumeDown
    shortcut = new QShortcut(QKeySequence("Ctrl+down"), this);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        emit device->postVolumeDown();
    });

    // postPower
    shortcut = new QShortcut(QKeySequence("Ctrl+p"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        emit device->postPower();
    });

    shortcut = new QShortcut(QKeySequence("Ctrl+o"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        emit device->setDisplayPower(false);
    });

    // expandNotificationPanel
    shortcut = new QShortcut(QKeySequence("Ctrl+n"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        emit device->expandNotificationPanel();
    });

    shortcut = new QShortcut(QKeySequence("Ctrl+Alt+n"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (device) {
            device->expandSettingsPanel();
        }
    });

    shortcut = new QShortcut(QKeySequence("Ctrl+r"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (device) {
            device->rotateDevice();
        }
    });

    // collapsePanel
    shortcut = new QShortcut(QKeySequence("Ctrl+Shift+n"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        emit device->collapsePanel();
    });

    // copy
    shortcut = new QShortcut(QKeySequence("Ctrl+c"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        emit device->postCopy();
    });

    // cut
    shortcut = new QShortcut(QKeySequence("Ctrl+x"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        emit device->postCut();
    });

    shortcut = new QShortcut(QKeySequence("Ctrl+Alt+T"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() { editPresetTips(); });

    shortcut = new QShortcut(QKeySequence("Ctrl+Alt+G"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() { editGamepadLayout(); });

    // Import an Xbox layout without replacing the touch keymap.
    shortcut = new QShortcut(QKeySequence("Ctrl+Alt+L"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() { importGamepadLayout(); });

    // clipboardPaste
    shortcut = new QShortcut(QKeySequence("Ctrl+v"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        emit device->setDeviceClipboard();
    });

    // setDeviceClipboard
    shortcut = new QShortcut(QKeySequence("Ctrl+Shift+v"), this);
    shortcut->setAutoRepeat(false);
    connect(shortcut, &QShortcut::activated, this, [this]() {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (!device) {
            return;
        }
        emit device->clipboardPaste();
    });
}

QRect VideoForm::getScreenRect()
{
    QRect screenRect;
    QScreen *screen = QGuiApplication::primaryScreen();
    QWidget *win = window();
    if (win) {
        QWindow *winHandle = win->windowHandle();
        if (winHandle) {
            screen = winHandle->screen();
        }
    }

    if (screen) {
        screenRect = screen->availableGeometry();
    }
    return screenRect;
}

void VideoForm::updateStyleSheet(bool vertical)
{
    if (vertical) {
        setStyleSheet(R"(
                 #videoForm {
                     border-image: url(:/image/videoform/phone-v.png) 150px 65px 85px 65px;
                     border-width: 150px 65px 85px 65px;
                 }
                 )");
    } else {
        setStyleSheet(R"(
                 #videoForm {
                     border-image: url(:/image/videoform/phone-h.png) 65px 85px 65px 150px;
                     border-width: 65px 85px 65px 150px;
                 }
                 )");
    }
    layout()->setContentsMargins(getMargins(vertical));
}

QMargins VideoForm::getMargins(bool vertical)
{
    QMargins margins;
    if (vertical) {
        margins = QMargins(10, 68, 12, 62);
    } else {
        margins = QMargins(68, 12, 62, 10);
    }
    return margins;
}

void VideoForm::updateShowSize(const QSize &newSize)
{
    if (m_frameSize != newSize) {
        m_frameSize = newSize;

        m_widthHeightRatio = 1.0f * newSize.width() / newSize.height();
        ui->keepRatioWidget->setWidthHeightRatio(m_widthHeightRatio);

        bool vertical = m_widthHeightRatio < 1.0f ? true : false;
        QSize showSize = newSize;
        QRect screenRect = getScreenRect();
        if (screenRect.isEmpty()) {
            qWarning() << "getScreenRect is empty";
            return;
        }
        if (vertical) {
            showSize.setHeight(qMin(newSize.height(), screenRect.height() - 200));
            showSize.setWidth(showSize.height() * m_widthHeightRatio);
        } else {
            showSize.setWidth(qMin(newSize.width(), screenRect.width() / 2));
            showSize.setHeight(showSize.width() / m_widthHeightRatio);
        }

        if (isFullScreen() && qsc::IDeviceManage::getInstance().getDevice(m_serial)) {
            switchFullScreen();
        }

        if (isMaximized()) {
            showNormal();
        }

        if (m_skin) {
            QMargins m = getMargins(vertical);
            showSize.setWidth(showSize.width() + m.left() + m.right());
            showSize.setHeight(showSize.height() + m.top() + m.bottom());
        }

        if (showSize != size()) {
            resize(showSize);
            if (m_skin) {
                updateStyleSheet(vertical);
            }
            moveCenter();
        }
    }
}

void VideoForm::onVideoSessionChanged(const QSize &size, bool clientResized)
{
    if (m_flexDisplay) {
        m_frameSize = size;
        m_preventAutoResize = clientResized;
        ui->keepRatioWidget->setWidthHeightRatio(-1.0f);
        return;
    }
    // clientResized is only meaningful for flex display. Normal display
    // rotations must retain the longstanding auto-resize behavior.
    m_preventAutoResize = false;
    updateShowSize(size);
}

void VideoForm::switchFullScreen()
{
    if (isFullScreen()) {
        // 横屏全屏铺满全屏，恢复时，恢复保持宽高比
        if (m_widthHeightRatio > 1.0f) {
            ui->keepRatioWidget->setWidthHeightRatio(m_widthHeightRatio);
        }

        showNormal();
        // back to normal size.
        resize(m_normalSize);
        // fullscreen window will move (0,0). qt bug?
        move(m_fullScreenBeforePos);

#ifdef Q_OS_MACOS
        //setWindowFlags(windowFlags() | Qt::FramelessWindowHint);
        //show();
#endif
        if (m_skin) {
            updateStyleSheet(m_frameSize.height() > m_frameSize.width());
        }
        showToolForm(this->show_toolbar);
#ifdef Q_OS_WIN32
        ::SetThreadExecutionState(ES_CONTINUOUS);
#endif
    } else {
        // 横屏全屏铺满全屏，不保持宽高比
        if (m_widthHeightRatio > 1.0f) {
            ui->keepRatioWidget->setWidthHeightRatio(-1.0f);
        }

        // record current size before fullscreen, it will be used to rollback size after exit fullscreen.
        m_normalSize = size();

        m_fullScreenBeforePos = pos();
        // 这种临时增加标题栏再全屏的方案会导致收不到mousemove事件，导致setmousetrack失效
        // mac fullscreen must show title bar
#ifdef Q_OS_MACOS
        //setWindowFlags(windowFlags() & ~Qt::FramelessWindowHint);
#endif
        showToolForm(false);
        if (m_skin) {
            layout()->setContentsMargins(0, 0, 0, 0);
        }
        showFullScreen();

        // 全屏状态禁止电脑休眠、息屏
#ifdef Q_OS_WIN32
        ::SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);
#endif
    }
}

bool VideoForm::isHost()
{
    if (!m_toolForm) {
        return false;
    }
    return m_toolForm->isHost();
}

void VideoForm::updateFPS(quint32 fps)
{
    if (!m_fpsLabel) {
        return;
    }
    m_fpsLabel->setText(QString("FPS:%1").arg(fps));
}

void VideoForm::grabCursor(bool grab)
{
    QRect rc = getGrabCursorRect();
    MouseTap::getInstance()->enableMouseEventTap(rc, grab);
}

void VideoForm::onFrame(int width, int height, uint8_t *dataY, uint8_t *dataU, uint8_t *dataV, int linesizeY, int linesizeU, int linesizeV)
{
    updateRender(width, height, dataY, dataU, dataV, linesizeY, linesizeU, linesizeV);
}

void VideoForm::onFrameMetal(void *cvPixelBuffer, int width, int height)
{
#ifdef Q_OS_MACOS
    if (!m_metalWidget || !cvPixelBuffer) {
        return;
    }

    if (m_metalFirstFrame) {
        m_metalFirstFrame = false;
        if (m_loadingWidget) {
            m_loadingWidget->close();
        }
        ui->keepRatioWidget->updateGeometry();
    }

    updateShowSize(QSize(width, height));
    m_metalWidget->renderFrame((CVPixelBufferRef)cvPixelBuffer, width, height);
#else
    Q_UNUSED(cvPixelBuffer);
    Q_UNUSED(width);
    Q_UNUSED(height);
#endif
}

void VideoForm::staysOnTop(bool top)
{
    bool needShow = false;
    if (isVisible()) {
        needShow = true;
    }
    setWindowFlag(Qt::WindowStaysOnTopHint, top);
    if (m_toolForm) {
        m_toolForm->setWindowFlag(Qt::WindowStaysOnTopHint, top);
    }
    if (needShow) {
        show();
    }
}

void VideoForm::mousePressEvent(QMouseEvent *event)
{
    if (m_editing && editHandleMousePress(event)) {
        return;
    }

    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    QWidget *padVideo = videoWidget();
    const bool switchButton = !m_overlayKeyMap.isNull() && !m_overlayKeyMap->isSwitchOnKeyboard()
        && m_overlayKeyMap->getSwitchKey() == static_cast<int>(event->button());
    if (switchButton) releaseHeldInputs();
    if (!m_editing && !switchButton && padVideo && padVideo->geometry().contains(event->pos())
        && routeGamepadInput(gamepad::mouseInput(static_cast<int>(event->button())), true)) {
        event->accept();
        return;
    }
    if (event->button() == Qt::MiddleButton) {
        if (device && !device->isCurrentCustomKeymap()) {
            device->postGoHome();
            return;
        }
    }

    if (event->button() == Qt::RightButton) {
        if (device && !device->isCurrentCustomKeymap()) {
            device->postGoBack();
            return;
        }
    }

#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
        QPointF localPos = event->localPos();
        QPointF globalPos = event->globalPos();
#else
        QPointF localPos = event->position();
        QPointF globalPos = event->globalPosition();
#endif

    QWidget *vw = videoWidget();
    if (vw && vw->geometry().contains(event->pos())) {
        if (!device) {
            return;
        }
        QPointF mappedPos = vw->mapFrom(this, localPos.toPoint());
        QMouseEvent newEvent(event->type(), mappedPos, globalPos, event->button(), gamepadForwardedButtons(event->buttons()), event->modifiers());
        emit device->mouseEvent(&newEvent, m_frameSize, vw->size());
        // VenMirror: recordar botón pulsado y posición para poder soltarlo
        // si el release real no llega (perder foco, cambiar de mapa...).
        m_heldButtons.setFlag(event->button(), true);
        m_heldMousePos = mappedPos;

        // debug keymap pos
        if (event->button() == Qt::LeftButton) {
            qreal x = localPos.x() / vw->size().width();
            qreal y = localPos.y() / vw->size().height();
            QString posTip = QString(R"("pos": {"x": %1, "y": %2})").arg(x).arg(y);
            qInfo() << posTip.toStdString().c_str();
        }
    } else {
        if (event->button() == Qt::LeftButton) {
            m_dragPosition = globalPos.toPoint() - frameGeometry().topLeft();
            event->accept();
        }
    }
}

void VideoForm::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_editing && editHandleMouseRelease(event)) {
        return;
    }

    if (!m_editing && routeGamepadInput(gamepad::mouseInput(static_cast<int>(event->button())), false)) {
        event->accept();
        return;
    }
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (m_dragPosition.isNull()) {
        if (!device) {
            return;
        }
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
        QPointF localPos = event->localPos();
        QPointF globalPos = event->globalPos();
#else
        QPointF localPos = event->position();
        QPointF globalPos = event->globalPosition();
#endif
        QWidget *vw = videoWidget();
        if (!vw) {
            return;
        }

        // local check
        QPointF local = vw->mapFrom(this, localPos.toPoint());
        if (local.x() < 0) {
            local.setX(0);
        }
        if (local.x() > vw->width()) {
            local.setX(vw->width());
        }
        if (local.y() < 0) {
            local.setY(0);
        }
        if (local.y() > vw->height()) {
            local.setY(vw->height());
        }
        QMouseEvent newEvent(event->type(), local, globalPos, event->button(), gamepadForwardedButtons(event->buttons()), event->modifiers());
        emit device->mouseEvent(&newEvent, m_frameSize, vw->size());
        m_heldButtons.setFlag(event->button(), false);
    } else {
        m_dragPosition = QPoint(0, 0);
    }
}

void VideoForm::mouseMoveEvent(QMouseEvent *event)
{
    if (m_editing && editHandleMouseMove(event)) {
        return;
    }

#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
        QPointF localPos = event->localPos();
        QPointF globalPos = event->globalPos();
#else
        QPointF localPos = event->position();
        QPointF globalPos = event->globalPosition();
#endif
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    QWidget *vw = videoWidget();
    if (vw && vw->geometry().contains(event->pos())) {
        if (!device) {
            return;
        }
        QPointF mappedPos = vw->mapFrom(this, localPos.toPoint());
        QMouseEvent newEvent(event->type(), mappedPos, globalPos, event->button(), gamepadForwardedButtons(event->buttons()), event->modifiers());
        emit device->mouseEvent(&newEvent, m_frameSize, vw->size());
        m_heldMousePos = mappedPos;
    } else if (!m_dragPosition.isNull()) {
        if (event->buttons() & Qt::LeftButton) {
            move(globalPos.toPoint() - m_dragPosition);
            event->accept();
        }
    }
}

void VideoForm::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (m_editing) {
        // En edición el doble clic no llega al dispositivo. Doble clic
        // sobre un joystick abre su diálogo de teclas (v1.1.0).
        QWidget *vw = videoWidget();
        if (vw && editVideoRect().contains(event->pos()) && !m_editKeyMap.isNull()) {
            QPoint local = vw->mapFrom(this, event->pos());
            // VenMirror: doble clic en el fondo de la paleta la devuelve
            // arriba (posición por defecto) y se recuerda.
            if (editPaletteBarRect(editVideoRectLocal()).contains(local)
                && editPaletteHit(local).isEmpty()) {
                m_editPaletteOffset = QPointF(-1.0, -1.0);
                m_editPaletteDragging = false;
                Config::getInstance().setEditPaletteOffset(-1.0, -1.0);
                setEditHint(editDefaultHint());
                update();
                event->accept();
                return;
            }
            bool hitEnd = false;
            int hit = editHitTestNode(local, &hitEnd);
            if (hit >= 0 && m_editKeyMap->keyMapNodes().at(hit).type == KeyMap::KMT_STEER_WHEEL) {
                editOpenSteerWheelKeysDialog(hit);
            }
        }
        event->accept();
        return;
    }

    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    QWidget *vw = videoWidget();
    const bool switchButton = !m_overlayKeyMap.isNull() && !m_overlayKeyMap->isSwitchOnKeyboard()
        && m_overlayKeyMap->getSwitchKey() == static_cast<int>(event->button());
    if (!switchButton && vw && vw->geometry().contains(event->pos())
        && routeGamepadInput(gamepad::mouseInput(static_cast<int>(event->button())), true)) {
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && vw && !vw->geometry().contains(event->pos())) {
        if (!isMaximized()) {
            removeBlackRect();
        }
    }

    if (event->button() == Qt::RightButton && device && !device->isCurrentCustomKeymap()) {
        emit device->postBackOrScreenOn(event->type() == QEvent::MouseButtonPress);
    }

    if (vw && vw->geometry().contains(event->pos())) {
        if (!device) {
            return;
        }
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
        QPointF localPos = event->localPos();
        QPointF globalPos = event->globalPos();
#else
        QPointF localPos = event->position();
        QPointF globalPos = event->globalPosition();
#endif
        QPointF mappedPos = vw->mapFrom(this, localPos.toPoint());
        QMouseEvent newEvent(event->type(), mappedPos, globalPos, event->button(), gamepadForwardedButtons(event->buttons()), event->modifiers());
        emit device->mouseEvent(&newEvent, m_frameSize, vw->size());
        // VenMirror: el doble clic también cuenta como pulsación (el
        // converter lo trata como DOWN) y su botón se suelta en el release.
        m_heldButtons.setFlag(event->button(), true);
        m_heldMousePos = mappedPos;
    }
}

void VideoForm::wheelEvent(QWheelEvent *event)
{
    if (m_editing) {
        // En edición la rueda no llega al dispositivo.
        event->accept();
        return;
    }

    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    QWidget *vw = videoWidget();
    if (!vw) {
        return;
    }
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    if (vw->geometry().contains(event->position().toPoint())) {
        if (!device) {
            return;
        }
        QPointF pos = vw->mapFrom(this, event->position().toPoint());
        QWheelEvent wheelEvent(
            pos, event->globalPosition(), event->pixelDelta(), event->angleDelta(), event->buttons(), event->modifiers(), event->phase(), event->inverted());
#else
    if (vw->geometry().contains(event->pos())) {
        if (!device) {
            return;
        }
        QPointF pos = vw->mapFrom(this, event->pos());

        QWheelEvent wheelEvent(
            pos, event->globalPosF(), event->pixelDelta(), event->angleDelta(), event->delta(), event->orientation(),
            event->buttons(), event->modifiers(), event->phase(), event->source(), event->inverted());
#endif
        emit device->wheelEvent(&wheelEvent, m_frameSize, vw->size());
    }
}

void VideoForm::keyPressEvent(QKeyEvent *event)
{
    if (m_editing) {
        editHandleKeyPress(event);
        return;
    }
    // VenMirror v1.1.0: F1 mantenida muestra el mapa activo (overlay).
    // No llega al dispositivo: es solo una ayuda visual.
    if (event->key() == Qt::Key_F1) {
        if (!event->isAutoRepeat()) {
            m_showKeymapOverlay = true;
            updateKeymapOverlay();
        }
        event->accept();
        return;
    }

    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (!device) {
        return;
    }
    if (Qt::Key_Escape == event->key() && !event->isAutoRepeat() && isFullScreen()) {
        switchFullScreen();
    }

    const bool switchKey = !m_overlayKeyMap.isNull() && m_overlayKeyMap->isSwitchOnKeyboard()
        && m_overlayKeyMap->getSwitchKey() == event->key();
    if (switchKey && !event->isAutoRepeat()) releaseHeldInputs();
    if (!switchKey && routeGamepadInput(event->key(), true)) {
        event->accept();
        return;
    }
    QWidget *vw = videoWidget();
    QSize widgetSize = vw ? vw->size() : m_frameSize;
    // VenMirror: si la tecla es la de cambio de modo del mapa activo y hay
    // algo pulsado, se suelta antes para que el cambio de modo no deje un
    // toque colgado (el converter lo cambia de modo a mitad de pulsación).
    if (!event->isAutoRepeat() && !m_overlayKeyMap.isNull()
        && m_overlayKeyMap->isSwitchOnKeyboard()
        && m_overlayKeyMap->getSwitchKey() == event->key()
        && (!m_heldKeys.isEmpty() || m_heldButtons != Qt::NoButton)) {
        releaseHeldInputs();
    }
    emit device->keyEvent(event, m_frameSize, widgetSize);
    if (!event->isAutoRepeat()) {
        m_heldKeys.insert(event->key());
    }
}

void VideoForm::keyReleaseEvent(QKeyEvent *event)
{
    if (m_editing) {
        // En edición la liberación de teclas tampoco llega al dispositivo.
        event->accept();
        return;
    }
    // VenMirror v1.1.0: al soltar F1 desaparece el overlay del mapa.
    if (event->key() == Qt::Key_F1) {
        if (!event->isAutoRepeat()) {
            m_showKeymapOverlay = false;
            updateKeymapOverlay();
        }
        event->accept();
        return;
    }

    const bool switchKey = !m_overlayKeyMap.isNull() && m_overlayKeyMap->isSwitchOnKeyboard()
        && m_overlayKeyMap->getSwitchKey() == event->key();
    if (!switchKey && (!event->isAutoRepeat() ? routeGamepadInput(event->key(), false)
                                             : routeGamepadInput(event->key(), true))) {
        event->accept();
        return;
    }
    m_heldKeys.remove(event->key());
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (!device) {
        return;
    }
    QWidget *vw = videoWidget();
    QSize widgetSize = vw ? vw->size() : m_frameSize;
    emit device->keyEvent(event, m_frameSize, widgetSize);
}

bool VideoForm::event(QEvent *event)
{
    // VenMirror: al perder el foco (Alt-Tab, clic en otra ventana) el
    // release real nunca llega: se sueltan las entradas que quedaron
    // pulsadas para no dejar toques colgados en el teléfono.
    if (event->type() == QEvent::WindowDeactivate) {
        if (m_showKeymapOverlay) {
            m_showKeymapOverlay = false;
            updateKeymapOverlay();
        }
        releaseHeldInputs();
    }
    return QWidget::event(event);
}

void VideoForm::releaseHeldInputs()
{
    // VenMirror: suelta sintética de lo que quedó pulsado. Se reenvía por
    // el mismo camino que los eventos reales (device->keyEvent/mouseEvent),
    // así el converter del mapa (o el modo normal) hace su UP normal y no
    // queda un dedo "pulsado" en el teléfono (InputDispatcher lo conserva
    // hasta recibir el UP; reconectar VenMirror no lo limpia).
    resetVirtualGamepad();
    if (m_heldKeys.isEmpty() && m_heldButtons == Qt::NoButton) {
        return;
    }
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (device) {
        QWidget *vw = videoWidget();
        QSize widgetSize = vw ? vw->size() : m_frameSize;
        const QSet<int> keys = m_heldKeys;
        for (int key : keys) {
            QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier);
            emit device->keyEvent(&release, m_frameSize, widgetSize);
        }
        const Qt::MouseButtons buttons = m_heldButtons;
        const Qt::MouseButton buttonList[] = { Qt::LeftButton, Qt::RightButton, Qt::MiddleButton,
                                               Qt::XButton1, Qt::XButton2 };
        for (Qt::MouseButton button : buttonList) {
            if (!(buttons & button)) {
                continue;
            }
            QMouseEvent release(QEvent::MouseButtonRelease, m_heldMousePos, m_heldMousePos,
                                button, Qt::NoButton, Qt::NoModifier);
            emit device->mouseEvent(&release, m_frameSize, widgetSize);
        }
    }
    m_heldKeys.clear();
    m_heldButtons = Qt::NoButton;
}

void VideoForm::paintEvent(QPaintEvent *paint)
{
    Q_UNUSED(paint)
    QStyleOption opt;
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
    opt.init(this);
#else
    opt.initFrom(this);
#endif
    QPainter p(this);
    style()->drawPrimitive(QStyle::PE_Widget, &opt, &p, this);
    if (m_editing) {
        // El dibujo del editor lo hace el overlay transparente sobre el
        // vídeo (pintar aquí quedaría tapado por el widget OpenGL); aquí
        // solo se asegura de que el overlay esté colocado y visible.
        updateEditOverlay();
    }
}

void VideoForm::showEvent(QShowEvent *event)
{
    Q_UNUSED(event)
    // 窗口每次显示时先做一次越界检查，处理"上次退出时窗口位于副屏、
    // 本次启动副屏已不存在"导致窗口出现在屏幕外的情况。
    //
    // Dialog::onDeviceConnected 会先 setGeometry(savedRect) 再 show()，
    // 因此这里能捕获到从配置中恢复出来的屏外坐标。
    ensureOnScreen();
    // 窗口显示后 Qt 仍可能根据尺寸/边框策略再做一次位置调整，
    // 故稍后复查一次，确保最终位置落在屏内。
    QTimer::singleShot(300, this, [this]() { ensureOnScreen(); });
    if (!isFullScreen() && this->show_toolbar) {
        QTimer::singleShot(500, this, [this](){
            showToolForm(this->show_toolbar);
        });
    }
}

void VideoForm::resizeEvent(QResizeEvent *event)
{
    if (m_editing) {
        updateEditOverlay();
    }

    Q_UNUSED(event)
    if (m_flexDisplay) {
        m_pendingDisplaySize = ui->keepRatioWidget->size();
        if (!m_pendingDisplaySize.isEmpty()) {
            m_flexResizeTimer.start();
        }
        return;
    }

    QSize goodSize = ui->keepRatioWidget->goodSize();
    if (goodSize.isEmpty()) {
        return;
    }
    QSize curSize = size();
    // 限制VideoForm尺寸不能小于keepRatioWidget good size
    if (m_widthHeightRatio > 1.0f) {
        // hor
        if (curSize.height() <= goodSize.height()) {
            setMinimumHeight(goodSize.height());
        } else {
            setMinimumHeight(0);
        }
    } else {
        // ver
        if (curSize.width() <= goodSize.width()) {
            setMinimumWidth(goodSize.width());
        } else {
            setMinimumWidth(0);
        }
    }
}

void VideoForm::closeEvent(QCloseEvent *event)
{
    Q_UNUSED(event)
    stopVirtualGamepad();
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (!device) {
        return;
    }
    // VenMirror: soltar lo pulsado y restaurar cursor/recorte antes de
    // cortar el servidor (desconectar no envía ningún UP).
    releaseHeldInputs();
    if (device->isCurrentCustomKeymap()) {
        device->setGameMap(false);
    }
    Config::getInstance().setRect(device->getSerial(), geometry());
    device->disconnectDevice();
}

void VideoForm::dragEnterEvent(QDragEnterEvent *event)
{
    event->acceptProposedAction();
}

void VideoForm::dragMoveEvent(QDragMoveEvent *event)
{
    Q_UNUSED(event)
}

void VideoForm::dragLeaveEvent(QDragLeaveEvent *event)
{
    Q_UNUSED(event)
}

void VideoForm::dropEvent(QDropEvent *event)
{
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (!device) {
        return;
    }
    const QMimeData *qm = event->mimeData();
    QList<QUrl> urls = qm->urls();

    for (const QUrl &url : urls) {
        QString file = url.toLocalFile();
        QFileInfo fileInfo(file);

        if (!fileInfo.exists()) {
            QMessageBox::warning(this, "VenMirror", tr("file does not exist"), QMessageBox::Ok);
            continue;
        }

        if (fileInfo.isFile() && fileInfo.suffix() == "apk") {
            emit device->installApkRequest(file);
            continue;
        }
        emit device->pushFileRequest(file, Config::getInstance().getPushFilePath() + fileInfo.fileName());
    }
}

// =====================================================================
// Editor visual de keymap (VenMirror Fase 2)
// ---------------------------------------------------------------------
// El editor dibuja sobre el vídeo con un overlay transparente hijo del
// widget de vídeo: pintar en VideoForm::paintEvent quedaría tapado por
// el widget OpenGL. El overlay ignora el ratón, así que todos los
// clics siguen llegando a los handlers de VideoForm. Mientras dura la
// edición ningún evento de ratón/teclado/rueda llega al dispositivo.
// =====================================================================

EditOverlayWidget::EditOverlayWidget(VideoForm *form, QWidget *parent) : QWidget(parent), m_form(form)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_NoSystemBackground);
    setFocusPolicy(Qt::NoFocus);
}

void EditOverlayWidget::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    if (!m_form) {
        return;
    }
    QPainter painter(this);
    // VenMirror v1.1.0: el mismo overlay sirve para el editor y para
    // mostrar el mapa activo con F1 mantenida (nunca a la vez).
    if (m_form->isEditingKeymap()) {
        m_form->paintEditOverlay(&painter);
    } else if (m_form->isKeymapOverlayVisible()) {
        m_form->paintKeymapOverlay(&painter);
    }
}

void VideoForm::openKeymapEditor(const QString &filePath, const QString &jsonText)
{
    m_editFilePath = filePath;
    // El mapa que se edita es el mapa activo: el overlay de F1 lo
    // muestra después de guardar (v1.1.0).
    setActiveKeymapJson(jsonText, filePath);
    m_showKeymapOverlay = false;
    // KeyMap nuevo en cada apertura: loadKeyMap acumula nodos en vez de
    // limpiarlos, así que reutilizar el anterior duplicaría el mapa.
    m_editKeyMap.reset(new KeyMap);
    // VenMirror: la paleta recuerda dónde la dejó el usuario (userdata.ini).
    m_editPaletteOffset = Config::getInstance().getEditPaletteOffset();
    m_editPaletteDragging = false;
    // La pista se calcula después de fijar la tecla de cambio para que
    // ya muestre la correcta (editDefaultHint la incluye, Fase 3).
    QString startHint;
    if (jsonText.trimmed().isEmpty()) {
        m_editKeyMap->setSwitchKey(KeyMap::AT_KEY, Qt::Key_F);
        startHint = editDefaultHint();
    } else {
        QJsonParseError parseError;
        QJsonDocument jsonDoc = QJsonDocument::fromJson(jsonText.toUtf8(), &parseError);
        Q_UNUSED(jsonDoc)
        if (parseError.error != QJsonParseError::NoError) {
            startHint = QString("El archivo no es un JSON válido, se empieza con un mapa vacío.");
        }
        m_editKeyMap->loadKeyMap(jsonText);
        // Si el JSON no traía una tecla de cambio válida, loadKeyMap deja
        // la de fábrica (`); forzar F para que el cambio de modo sea el
        // conocido por Winel. Un mapa que use ` de verdad lo dice en su JSON.
        if (m_editKeyMap->getSwitchKey() == Qt::Key_QuoteLeft && !jsonText.contains("QuoteLeft")) {
            m_editKeyMap->setSwitchKey(KeyMap::AT_KEY, Qt::Key_F);
        }
        if (startHint.isEmpty()) {
            startHint = editDefaultHint();
        }
    }

    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    m_editHadDevice = !device.isNull();
    m_editWasCustom = device ? device->isCurrentCustomKeymap() : false;
    // VenMirror: soltar lo pulsado antes de cambiar de modo: el editor
    // ignora los releases reales, así que sin esto quedaría un toque
    // colgado en el teléfono.
    releaseHeldInputs();
    if (device) {
        // Modo normal para que los clics no disparen acciones del juego.
        device->setGameMap(false);
    }

    m_editing = true;
    m_editSelected = -1;
    m_editTool = EditTool::None;
    m_editAwaitingKey = -1;
    m_editAwaitingSwitchKey = false;
    m_editDragging = false;
    m_editDragEndHandle = false;
    m_editDragEndPendingValid = false;
    setEditHint(startHint);
    if (m_shortcutAppSwitch) {
        m_shortcutAppSwitch->setEnabled(false);
    }
    updateEditOverlay();
    update();
}

void VideoForm::exitKeymapEdit()
{
    if (!m_editing) {
        return;
    }
    m_editing = false;
    m_editSelected = -1;
    m_editTool = EditTool::None;
    m_editAwaitingKey = -1;
    m_editAwaitingSwitchKey = false;
    m_editDragging = false;
    m_editDragEndHandle = false;
    m_editDragEndPendingValid = false;
    m_editPaletteDragging = false;
    m_editHint.clear();
    m_showKeymapOverlay = false;
    if (m_shortcutAppSwitch) {
        m_shortcutAppSwitch->setEnabled(true);
    }
    if (m_editHadDevice) {
        auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
        if (device) {
            device->setGameMap(m_editWasCustom);
        }
    }
    if (m_editOverlay) {
        m_editOverlay->hide();
    }
    update();
}

QString VideoForm::sanitizeKeymapFileName(const QString &name) const
{
    // Solo letras, dígitos, guion, guion bajo y punto; sin rutas ni
    // separadores. Las letras con tilde/ñ valen (el sistema de archivos
    // las guarda en UTF-8 sin problema).
    QString clean;
    for (const QChar &c : name.trimmed()) {
        if (c.isLetterOrNumber() || c == '-' || c == '_' || c == '.') {
            clean.append(c);
        }
    }
    // Sin puntos al principio (archivos ocultos) ni al final.
    while (clean.startsWith('.')) {
        clean.remove(0, 1);
    }
    while (clean.endsWith('.')) {
        clean.chop(1);
    }
    if (clean.isEmpty() || clean == "." || clean == "..") {
        return QString();
    }
    // Forzar la extensión .json (si ya la tiene, queda igual).
    QString base = QFileInfo(clean).completeBaseName();
    if (base.isEmpty()) {
        return QString();
    }
    return base + ".json";
}

bool VideoForm::saveKeymapEdit()
{
    if (m_editKeyMap.isNull() || m_editFilePath.isEmpty()) {
        setEditHint(QString("No hay archivo donde guardar el mapa."));
        update();
        return false;
    }

    // VenMirror v1.1.0: Guardar (paleta o Ctrl+S) y Guardar como
    // (Ctrl+Mayús+S) preguntan el nombre, prellenado con el actual sin
    // la extensión. Si el nombre es el mismo, se sobrescribe como antes
    // sin preguntar; si es otro archivo que ya existe, se confirma.
    bool ok = false;
    QString currentBase = QFileInfo(m_editFilePath).completeBaseName();
    QString name = QInputDialog::getText(this, "Guardar mapa", "Nombre del mapa:",
                                         QLineEdit::Normal, currentBase, &ok);
    if (!ok) {
        return false;
    }
    QString fileName = sanitizeKeymapFileName(name);
    if (fileName.isEmpty()) {
        setEditHint(QString("Ese nombre no es válido. Usa solo letras, números, guion y guion bajo."));
        update();
        return false;
    }
    QString newPath = QFileInfo(m_editFilePath).dir().filePath(fileName);
    bool sameFile = QFileInfo(newPath).absoluteFilePath() == QFileInfo(m_editFilePath).absoluteFilePath();
    if (!sameFile && QFile::exists(newPath)) {
        if (QMessageBox::question(this, "Guardar mapa",
                                  QString("Ya existe \"%1\". ¿Sobrescribirlo?").arg(fileName),
                                  QMessageBox::Yes | QMessageBox::No,
                                  QMessageBox::No) != QMessageBox::Yes) {
            return false;
        }
    }
    if (!writeKeymapEditFile(newPath)) {
        return false;
    }
    bool renamed = !sameFile;
    m_editFilePath = newPath;
    if (renamed) {
        // Dialog refresca la lista de mapas y selecciona el nuevo archivo.
        emit keymapSaved(fileName);
    }
    setEditHint(renamed ? QString("Mapa guardado como %1 y aplicado").arg(fileName)
                        : QString("Mapa guardado y aplicado"));
    update();
    // Mostrar la confirmación ~2 s y luego salir del modo edición.
    QTimer::singleShot(2000, this, [this]() { exitKeymapEdit(); });
    return true;
}

bool VideoForm::writeKeymapEditFile(const QString &path)
{
    if (m_editKeyMap.isNull() || path.isEmpty()) {
        setEditHint(QString("No hay archivo donde guardar el mapa."));
        update();
        return false;
    }

    QString json = m_editKeyMap->saveKeyMap();
    // The core serializer only knows touch fields; preserve the controller
    // extension when editing or saving this preset under a new name.
    const QJsonObject oldRoot = QJsonDocument::fromJson(m_activeKeymapJson.toUtf8()).object();
    if (oldRoot.contains(QStringLiteral("virtualGamepad"))) {
        QJsonObject root = QJsonDocument::fromJson(json.toUtf8()).object();
        root.insert(QStringLiteral("virtualGamepad"), oldRoot.value(QStringLiteral("virtualGamepad")));
        json = QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Indented));
    }

    // Validar antes de escribir: el JSON debe parsear y, al cargarlo en
    // un KeyMap temporal, debe dar los mismos nodos y la misma tecla de
    // cambio (si algún nodo se perdiera al recargar, no se guarda nada).
    QJsonParseError parseError;
    QJsonDocument jsonDoc = QJsonDocument::fromJson(json.toUtf8(), &parseError);
    bool valid = (parseError.error == QJsonParseError::NoError) && jsonDoc.isObject();
    if (valid) {
        KeyMap checkMap;
        checkMap.loadKeyMap(json);
        valid = (checkMap.keyMapNodes().size() == m_editKeyMap->keyMapNodes().size())
                && (checkMap.getSwitchKey() == m_editKeyMap->getSwitchKey());
    }
    if (!valid) {
        setEditHint(QString("Error: el mapa generado no es válido, no se guardó."));
        update();
        return false;
    }

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        setEditHint(QString("Error: no se pudo escribir %1").arg(path));
        update();
        return false;
    }
    QTextStream out(&file);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    out.setEncoding(QStringConverter::Utf8);
#else
    out.setCodec("UTF-8");
#endif
    out << json;
    out.flush();
    file.close();
    if (file.error() != QFile::NoError) {
        setEditHint(QString("Error: no se pudo escribir %1").arg(path));
        update();
        return false;
    }

    // Aplicar en vivo sin reiniciar el espejo: el mismo camino del
    // botón Aplicar. Sin dispositivo solo se guarda el archivo.
    auto device = qsc::IDeviceManage::getInstance().getDevice(m_serial);
    if (device) {
        // VenMirror: el converter viejo se destruye al aplicar el mapa;
        // primero se sueltan las entradas pulsadas y se restaura el
        // cursor/recorte del modo mapa (el destructor del converter no lo
        // hace, y quedaría el puntero oculto y atrapado en el vídeo).
        releaseHeldInputs();
        if (device->isCurrentCustomKeymap()) {
            device->setGameMap(false);
        }
        device->updateScript(json);
    }
    // El mapa guardado es el mapa activo (lo muestra el overlay de F1).
    setActiveKeymapJson(json, path);
    return true;
}

void VideoForm::setEditHint(const QString &hint)
{
    m_editHint = hint;
}

QString VideoForm::editDefaultHint() const
{
    // Fase 3: la pista muestra siempre la tecla de cambio actual.
    // v1.1.0: también F1 (ver el mapa) y Ctrl+Mayús+S (guardar como).
    const QString keys = QString("Clic: seleccionar · Arrastrar: mover · Tecla: asignar · Supr: borrar · Ctrl+D: duplicar · Ctrl+S: guardar · Ctrl+Mayús+S: guardar como · F1: ver mapa · Esc: salir");
    if (m_editKeyMap.isNull()) {
        return keys;
    }
    return QString("Cambio: %1 · %2").arg(editSwitchKeyLabel(), keys);
}

QString VideoForm::editSwitchKeyLabel() const
{
    if (m_editKeyMap.isNull()) {
        return QString("?");
    }
    // KeyMap no expone el tipo de la tecla de cambio, solo si es de teclado.
    KeyMap::ActionType type = m_editKeyMap->isSwitchOnKeyboard() ? KeyMap::AT_KEY : KeyMap::AT_MOUSE;
    return editKeyLabel(type, m_editKeyMap->getSwitchKey());
}

KeyMap::KeyMapNode VideoForm::editDefaultMouseMoveNode() const
{
    // Valores del mapa de MHO de Winel: al cargar ese archivo, el
    // "speedRatio" general (10) queda tapado por speedRatioX/Y, así que
    // el nodo guarda solo (3.25, 1.25); saveKeyMap escribe exactamente
    // esos dos campos (sin smallEyes) y el round-trip es idéntico.
    KeyMap::KeyMapNode node;
    node.type = KeyMap::KMT_MOUSE_MOVE;
    node.data.mouseMove.startPos = QPointF(0.60, 0.45);
    node.data.mouseMove.speedRatio = QPointF(3.25, 1.25);
    node.data.mouseMove.smallEyes = KeyMap::KeyNode(KeyMap::AT_INVALID, Qt::Key_unknown);
    return node;
}

bool VideoForm::editNodeUsesKey(const KeyMap::KeyMapNode &node, KeyMap::ActionType type, int key) const
{
    auto matches = [type, key](KeyMap::ActionType nodeType, int nodeKey) {
        return nodeType == type && nodeKey == key;
    };
    switch (node.type) {
    case KeyMap::KMT_CLICK:
    case KeyMap::KMT_CLICK_TWICE:
        return matches(node.data.click.keyNode.type, node.data.click.keyNode.key);
    case KeyMap::KMT_CLICK_MULTI:
        return matches(node.data.clickMulti.keyNode.type, node.data.clickMulti.keyNode.key);
    case KeyMap::KMT_STEER_WHEEL:
        return matches(node.data.steerWheel.left.type, node.data.steerWheel.left.key)
               || matches(node.data.steerWheel.right.type, node.data.steerWheel.right.key)
               || matches(node.data.steerWheel.up.type, node.data.steerWheel.up.key)
               || matches(node.data.steerWheel.down.type, node.data.steerWheel.down.key);
    case KeyMap::KMT_DRAG:
        return matches(node.data.drag.keyNode.type, node.data.drag.keyNode.key);
    case KeyMap::KMT_MOUSE_MOVE:
        return matches(node.data.mouseMove.smallEyes.type, node.data.mouseMove.smallEyes.key);
    case KeyMap::KMT_ANDROID_KEY:
        return matches(node.data.androidKey.keyNode.type, node.data.androidKey.keyNode.key);
    default:
        return false;
    }
}

bool VideoForm::editKeyUsedByNode(KeyMap::ActionType type, int key) const
{
    if (m_editKeyMap.isNull()) {
        return false;
    }
    const QVector<KeyMap::KeyMapNode> &nodes = m_editKeyMap->keyMapNodes();
    for (const KeyMap::KeyMapNode &node : nodes) {
        if (editNodeUsesKey(node, type, key)) {
            return true;
        }
    }
    return false;
}

bool VideoForm::editKeyUsedByOtherNode(int skipIndex, KeyMap::ActionType type, int key) const
{
    if (m_editKeyMap.isNull()) {
        return false;
    }
    const QVector<KeyMap::KeyMapNode> &nodes = m_editKeyMap->keyMapNodes();
    for (int i = 0; i < nodes.size(); ++i) {
        if (i == skipIndex) {
            continue;
        }
        if (editNodeUsesKey(nodes.at(i), type, key)) {
            return true;
        }
    }
    return false;
}

bool VideoForm::editIsReservedKey(int key) const
{
    // F1 muestra el mapa activo (v1.1.0) y la tecla de cambio de modo
    // nunca se asigna a un control: el editor las rechaza siempre.
    if (key == Qt::Key_F1) {
        return true;
    }
    if (!m_editKeyMap.isNull() && m_editKeyMap->isSwitchOnKeyboard()
        && key == m_editKeyMap->getSwitchKey()) {
        return true;
    }
    return false;
}

void VideoForm::editToggleMouseMoveMap()
{
    if (m_editKeyMap.isNull()) {
        return;
    }
    if (m_editKeyMap->isValidMouseMoveMap()) {
        m_editKeyMap->removeMouseMoveMap();
        // Quitar el nodo desplaza los índices: no queda selección válida.
        m_editSelected = -1;
        m_editAwaitingKey = -1;
        setEditHint(QString("Cámara por ratón desactivada."));
    } else {
        m_editKeyMap->setMouseMoveMap(editDefaultMouseMoveNode());
        // Seleccionar el nodo nuevo para poder arrastrarlo a su sitio.
        m_editSelected = -1;
        m_editAwaitingKey = -1;
        const QVector<KeyMap::KeyMapNode> &nodes = m_editKeyMap->keyMapNodes();
        for (int i = 0; i < nodes.size(); ++i) {
            if (nodes.at(i).type == KeyMap::KMT_MOUSE_MOVE) {
                m_editSelected = i;
                break;
            }
        }
        setEditHint(QString("Cámara por ratón activada. Arrástrala para mover el punto de inicio."));
    }
    update();
}

void VideoForm::updateEditOverlay()
{
    if (!m_editing) {
        return;
    }
    QWidget *vw = videoWidget();
    if (!vw) {
        return;
    }
    if (m_editOverlay.isNull()) {
        m_editOverlay = new EditOverlayWidget(this, vw);
    } else if (m_editOverlay->parentWidget() != vw) {
        m_editOverlay->setParent(vw);
    }
    QRect geom(0, 0, vw->width(), vw->height());
    if (m_editOverlay->geometry() != geom) {
        m_editOverlay->setGeometry(geom);
    }
    if (!m_editOverlay->isVisible()) {
        m_editOverlay->show();
        m_editOverlay->raise();
    }
    m_editOverlay->update();
}

void VideoForm::setActiveKeymapJson(const QString &json, const QString &filePath)
{
    resetVirtualGamepad();
    m_gamepadState.clearBindings();
    std::vector<gamepad::Binding> bindings;
    QString error;
    if (!json.trimmed().isEmpty() && gamepad::presetLayout(json.toUtf8(), &bindings, &error)) {
        gamepad::applyLayout(&m_gamepadState, bindings);
    } else if (!error.isEmpty()) {
        qWarning() << "Invalid controller preset:" << error;
    }
    m_activeKeymapJson = json;
    m_activeKeymapFilePath = filePath;
    m_overlayKeyMap.reset(new KeyMap);
    if (!json.trimmed().isEmpty()) {
        m_overlayKeyMap->loadKeyMap(json);
    }
}

void VideoForm::updateKeymapOverlay()
{
    // El overlay de F1 usa el mismo widget transparente que el editor;
    // si no hay vídeo (sin dispositivo) no hay dónde dibujar.
    if (!m_showKeymapOverlay) {
        if (!m_editOverlay.isNull() && !m_editing) {
            m_editOverlay->hide();
        }
        return;
    }
    QWidget *vw = videoWidget();
    if (!vw) {
        return;
    }
    if (m_editOverlay.isNull()) {
        m_editOverlay = new EditOverlayWidget(this, vw);
    } else if (m_editOverlay->parentWidget() != vw) {
        m_editOverlay->setParent(vw);
    }
    QRect geom(0, 0, vw->width(), vw->height());
    if (m_editOverlay->geometry() != geom) {
        m_editOverlay->setGeometry(geom);
    }
    if (!m_editOverlay->isVisible()) {
        m_editOverlay->show();
        m_editOverlay->raise();
    }
    m_editOverlay->update();
}

QString VideoForm::editNodeDescription(const KeyMap::KeyMapNode &node) const
{
    if (!node.comment.isEmpty()) {
        return node.comment;
    }
    QPointF anchor = editNodeAnchor(node);
    QString pos = QString("(%1, %2)").arg(anchor.x(), 0, 'f', 2).arg(anchor.y(), 0, 'f', 2);
    switch (node.type) {
    case KeyMap::KMT_CLICK:
    case KeyMap::KMT_CLICK_TWICE:
        return QString("Toque %1").arg(pos);
    case KeyMap::KMT_CLICK_MULTI:
        return QString("Toque múltiple %1").arg(pos);
    case KeyMap::KMT_STEER_WHEEL:
        return QString("Joystick (moverse) %1").arg(pos);
    case KeyMap::KMT_DRAG:
        return QString("Arrastre %1").arg(pos);
    case KeyMap::KMT_MOUSE_MOVE:
        return QString("Cámara por ratón %1").arg(pos);
    case KeyMap::KMT_ANDROID_KEY:
        return QString("Tecla Android %1").arg(pos);
    default:
        return pos;
    }
}

QString VideoForm::editNodeListLabel(const KeyMap::KeyMapNode &node) const
{
    if (node.type == KeyMap::KMT_STEER_WHEEL) {
        // El joystick son 4 teclas: la lista muestra las 4, no "Joystick".
        return QString("%1 %2 %3 %4")
            .arg(editKeyLabel(node.data.steerWheel.up.type, node.data.steerWheel.up.key))
            .arg(editKeyLabel(node.data.steerWheel.left.type, node.data.steerWheel.left.key))
            .arg(editKeyLabel(node.data.steerWheel.down.type, node.data.steerWheel.down.key))
            .arg(editKeyLabel(node.data.steerWheel.right.type, node.data.steerWheel.right.key));
    }
    if (node.type == KeyMap::KMT_MOUSE_MOVE) {
        return QString("Ratón");
    }
    return editNodeKeyLabel(node);
}

void VideoForm::paintKeymapOverlay(QPainter *painter)
{
    if (m_overlayKeyMap.isNull()) {
        return;
    }
    QRect videoRect = editVideoRectLocal();
    if (videoRect.isEmpty()) {
        return;
    }
    QPainter &p = *painter;
    p.setRenderHint(QPainter::Antialiasing, true);
    // Oscurecer un poco el vídeo para que se lean las etiquetas. El
    // overlay ignora el ratón y no consume teclas: solo dibuja.
    p.fillRect(videoRect, QColor(0, 0, 0, 60));

    const QVector<KeyMap::KeyMapNode> &nodes = m_overlayKeyMap->keyMapNodes();
    const QJsonObject root = QJsonDocument::fromJson(m_activeKeymapJson.toUtf8()).object();
    const QJsonObject controller = root.value(QStringLiteral("virtualGamepad")).toObject();
    const QJsonObject padBindings = controller.value(QStringLiteral("bindings")).toObject();
    const QJsonObject padTips = controller.value(QStringLiteral("tips")).toObject();
    const bool showController = controller.value(QStringLiteral("bindings")).isObject();
    // Etiquetas de tecla sobre cada control, en su posición.
    for (int i = 0; i < nodes.size(); ++i) {
        editDrawNode(&p, nodes.at(i), i, videoRect);
    }

    // Panel con la lista: tecla + qué hace + posición.
    QFont titleFont = p.font();
    titleFont.setPointSize(11);
    titleFont.setBold(true);
    QFont lineFont = p.font();
    lineFont.setPointSize(10);
    QStringList lines;
    if (nodes.isEmpty()) {
        lines << (showController ? tr("Active preset — release F1 to hide") : tr("No active touch map"));
        if (!showController) lines << tr("Apply a map to see its tips.");
    } else {
        KeyMap::ActionType switchType = m_overlayKeyMap->isSwitchOnKeyboard() ? KeyMap::AT_KEY : KeyMap::AT_MOUSE;
        lines << QString("Mapa activo — suelta F1 para ocultar · Cambio: %1")
                     .arg(editKeyLabel(switchType, m_overlayKeyMap->getSwitchKey()));
        for (const KeyMap::KeyMapNode &node : nodes) {
            if (node.type == KeyMap::KMT_MOUSE_MOVE) {
                lines << QString("Ratón — %1").arg(editNodeDescription(node));
            } else {
                lines << QString("%1 — %2").arg(editNodeListLabel(node), editNodeDescription(node));
            }
        }
    }
    if (showController && videoRect.width() < 650) {
        lines << tr("Controller:");
        for (const ControllerTipControl &control : controllerTipControls) {
            const QString name = QString::fromLatin1(control.name);
            const QString bound = tipBindingNames(padBindings.value(name));
            const QString tip = padTips.value(name).toString();
            if (!bound.isEmpty() || !tip.isEmpty()) {
                lines << QStringLiteral("%1 [%2] %3").arg(name, bound, tip);
            }
        }
    }
    QFontMetrics fm(lineFont);
    int lineHeight = fm.height() + 2;
    int maxWidth = 0;
    for (const QString &line : lines) {
        maxWidth = qMax(maxWidth, fm.horizontalAdvance(line));
    }
    // No tapar todo el vídeo: como mucho 30 líneas y el ancho del vídeo.
    int shownLines = qMin(lines.size(), 30);
    const bool separatePadPanel = showController && videoRect.width() >= 650;
    const int availableWidth = separatePadPanel ? videoRect.width() / 2 - 12 : videoRect.width() - 16;
    int panelWidth = qMin(maxWidth + 20, qMax(0, availableWidth));
    int panelHeight = lineHeight * shownLines + 14;
    int panelX = videoRect.x() + 8;
    int panelY = videoRect.y() + 8;
    if (panelY + panelHeight > videoRect.bottom() - 8) {
        panelHeight = qMax(lineHeight + 14, videoRect.bottom() - 8 - panelY);
        shownLines = qMax(1, (panelHeight - 14) / lineHeight);
    }
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(10, 10, 16, 215));
    p.drawRoundedRect(QRect(panelX, panelY, panelWidth, panelHeight), 8, 8);
    p.setFont(lineFont);
    int y = panelY + 7;
    for (int i = 0; i < shownLines; ++i) {
        p.setPen(i == 0 ? QColor(255, 193, 7) : Qt::white);
        if (i == 0) {
            p.setFont(titleFont);
        }
        QString text = fm.elidedText(lines.at(i), Qt::ElideRight, panelWidth - 20);
        p.drawText(QRect(panelX + 10, y, panelWidth - 20, lineHeight), Qt::AlignLeft | Qt::AlignVCenter, text);
        if (i == 0) {
            p.setFont(lineFont);
        }
        y += lineHeight;
    }
    if (lines.size() > shownLines) {
        p.setPen(QColor(255, 255, 255, 180));
        p.drawText(QRect(panelX + 10, y, panelWidth - 20, lineHeight), Qt::AlignLeft | Qt::AlignVCenter,
                   QString("… y %1 más").arg(lines.size() - shownLines));
    }
    if (separatePadPanel) {
        const int padX = videoRect.x() + videoRect.width() / 2 + 4;
        const int padWidth = qMax(0, videoRect.right() - padX - 7);
        const int count = static_cast<int>(sizeof(controllerTipControls) / sizeof(controllerTipControls[0]));
        const int rows = (count + 1) / 2;
        const int maxRows = qMax(0, (videoRect.height() - 32) / lineHeight - 1);
        const int visibleRows = qMin(rows, maxRows);
        const QRect padRect(padX, videoRect.y() + 8, padWidth, (visibleRows + 1) * lineHeight + 14);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(10, 10, 16, 215));
        p.drawRoundedRect(padRect, 8, 8);
        p.setFont(titleFont);
        p.setPen(QColor(255, 193, 7));
        p.drawText(QRect(padX + 10, padRect.y() + 7, padWidth - 20, lineHeight), Qt::AlignVCenter, tr("Controller"));
        p.setFont(lineFont);
        p.setPen(Qt::white);
        const int columnWidth = (padWidth - 20) / 2;
        for (int row = 0; row < visibleRows; ++row) {
            for (int column = 0; column < 2; ++column) {
                const int index = row * 2 + column;
                if (index >= count) continue;
                const QString name = QString::fromLatin1(controllerTipControls[index].name);
                const QString bound = tipBindingNames(padBindings.value(name));
                const QString tip = padTips.value(name).toString();
                const QString text = QStringLiteral("%1 [%2] %3").arg(name, bound, tip);
                const QRect line(padX + 10 + column * columnWidth, padRect.y() + 7 + (row + 1) * lineHeight,
                                 columnWidth - 4, lineHeight);
                p.drawText(line, Qt::AlignLeft | Qt::AlignVCenter, fm.elidedText(text, Qt::ElideRight, line.width()));
            }
        }
    }
}

void VideoForm::editOpenSteerWheelKeysDialog(int index)
{
    if (m_editKeyMap.isNull()) {
        return;
    }
    const QVector<KeyMap::KeyMapNode> &nodes = m_editKeyMap->keyMapNodes();
    if (index < 0 || index >= nodes.size() || nodes.at(index).type != KeyMap::KMT_STEER_WHEEL) {
        return;
    }
    const KeyMap::KeyMapNode &node = nodes.at(index);
    QDialog dlg(this);
    dlg.setWindowTitle("Teclas del joystick");
    QFormLayout *layout = new QFormLayout(&dlg);
    const char *names[4] = { "Arriba", "Abajo", "Izquierda", "Derecha" };
    int keys[4] = { node.data.steerWheel.up.key, node.data.steerWheel.down.key,
                    node.data.steerWheel.left.key, node.data.steerWheel.right.key };
    QPushButton *buttons[4];
    for (int i = 0; i < 4; ++i) {
        buttons[i] = new QPushButton(editKeyLabel(KeyMap::AT_KEY, keys[i]), &dlg);
        buttons[i]->installEventFilter(this);
        layout->addRow(QString::fromUtf8(names[i]), buttons[i]);
    }
    QLabel *status = new QLabel("Pulsa un botón y luego una tecla para cambiarla. F1 y la tecla de cambio no se pueden usar.", &dlg);
    status->setWordWrap(true);
    layout->addRow(status);
    QDialogButtonBox *box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    layout->addRow(box);
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    m_steerDlgIndex = index;
    m_steerCaptureField = -1;
    for (int i = 0; i < 4; ++i) {
        m_steerKeys[i] = keys[i];
        m_steerButtons[i] = buttons[i];
        QPushButton *btn = buttons[i];
        connect(btn, &QPushButton::clicked, this, [this, i, btn]() {
            m_steerCaptureField = i;
            btn->setText("Pulsa una tecla…");
            if (!m_steerStatus.isNull()) {
                m_steerStatus->setText("Pulsa una tecla (Esc cancela). F1 y la tecla de cambio no se pueden usar.");
            }
        });
    }
    m_steerStatus = status;
    dlg.installEventFilter(this);
    int result = dlg.exec();
    dlg.removeEventFilter(this);
    // El diálogo sigue vivo hasta el final de esta función: quitar el
    // filtro de sus botones antes de salir.
    for (int i = 0; i < 4; ++i) {
        buttons[i]->removeEventFilter(this);
    }
    m_steerCaptureField = -1;
    m_steerDlgIndex = -1;
    if (result != QDialog::Accepted) {
        update();
        return;
    }
    if (m_editKeyMap->setSteerWheelKeys(index, m_steerKeys[0], m_steerKeys[1], m_steerKeys[2], m_steerKeys[3])) {
        setEditHint(QString("Teclas del joystick actualizadas."));
    } else {
        setEditHint(QString("No se pudieron cambiar las teclas del joystick."));
    }
    update();
}

bool VideoForm::eventFilter(QObject *watched, QEvent *event)
{
    // Captura de teclas del diálogo del joystick (v1.1.0): solo cuando
    // hay un campo esperando tecla; el resto de eventos sigue su curso.
    if (m_steerCaptureField < 0 || m_steerDlgIndex < 0 || event->type() != QEvent::KeyPress) {
        return QWidget::eventFilter(watched, event);
    }
    QKeyEvent *ke = static_cast<QKeyEvent *>(event);
    if (ke->isAutoRepeat()) {
        return true;
    }
    int key = ke->key();
    auto restoreButtons = [this]() {
        for (int i = 0; i < 4; ++i) {
            if (!m_steerButtons[i].isNull()) {
                m_steerButtons[i]->setText(editKeyLabel(KeyMap::AT_KEY, m_steerKeys[i]));
            }
        }
    };
    if (key == Qt::Key_Escape) {
        m_steerCaptureField = -1;
        restoreButtons();
        if (!m_steerStatus.isNull()) {
            m_steerStatus->setText("Captura cancelada.");
        }
        return true;
    }
    if (isEditModifierKey(key)) {
        return true;
    }
    if (ke->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) {
        if (!m_steerStatus.isNull()) {
            m_steerStatus->setText("Las teclas con Ctrl/Alt no se pueden asignar.");
        }
        return true;
    }
    if (key == Qt::Key_F1) {
        if (!m_steerStatus.isNull()) {
            m_steerStatus->setText("F1 está reservada para ver el mapa.");
        }
        return true;
    }
    if (!m_editKeyMap.isNull() && m_editKeyMap->isSwitchOnKeyboard() && key == m_editKeyMap->getSwitchKey()) {
        if (!m_steerStatus.isNull()) {
            m_steerStatus->setText("Esa tecla es la de cambio de mapa.");
        }
        return true;
    }
    for (int i = 0; i < 4; ++i) {
        if (i != m_steerCaptureField && m_steerKeys[i] == key) {
            if (!m_steerStatus.isNull()) {
                m_steerStatus->setText("Esa tecla ya la usa otra dirección del joystick.");
            }
            return true;
        }
    }
    if (editKeyUsedByOtherNode(m_steerDlgIndex, KeyMap::AT_KEY, key)) {
        if (!m_steerStatus.isNull()) {
            m_steerStatus->setText("Esa tecla ya la usa otro control.");
        }
        return true;
    }
    m_steerKeys[m_steerCaptureField] = key;
    if (!m_steerButtons[m_steerCaptureField].isNull()) {
        m_steerButtons[m_steerCaptureField]->setText(editKeyLabel(KeyMap::AT_KEY, key));
    }
    m_steerCaptureField = -1;
    if (!m_steerStatus.isNull()) {
        m_steerStatus->setText("Tecla asignada. Pulsa Aceptar para aplicar.");
    }
    return true;
}

QRect VideoForm::editVideoRect() const
{
    QWidget *vw = videoWidget();
    if (!vw || vw->width() <= 0 || vw->height() <= 0) {
        return QRect();
    }
    QRect vwRect(vw->mapTo(this, QPoint(0, 0)), vw->size());
    if (m_frameSize.width() <= 0 || m_frameSize.height() <= 0) {
        return vwRect;
    }
    // El widget de vídeo ya guarda el aspecto del frame (KeepRatioWidget),
    // pero en flex display ocupa todo el hueco: ahí el frame queda con
    // letterbox dentro del widget y hay que recortar el rectángulo.
    qreal frameAspect = 1.0 * m_frameSize.width() / m_frameSize.height();
    qreal widgetAspect = 1.0 * vwRect.width() / vwRect.height();
    if (qAbs(widgetAspect - frameAspect) < 0.001) {
        return vwRect;
    }
    if (widgetAspect > frameAspect) {
        int w = int(vwRect.height() * frameAspect);
        int x = vwRect.x() + (vwRect.width() - w) / 2;
        return QRect(x, vwRect.y(), w, vwRect.height());
    }
    int h = int(vwRect.width() / frameAspect);
    int y = vwRect.y() + (vwRect.height() - h) / 2;
    return QRect(vwRect.x(), y, vwRect.width(), h);
}

QRect VideoForm::editVideoRectLocal() const
{
    QWidget *vw = videoWidget();
    if (!vw) {
        return QRect();
    }
    return editVideoRect().translated(-vw->mapTo(this, QPoint(0, 0)));
}

QPointF VideoForm::widgetToRel(const QPoint &p) const
{
    QRect rect = editVideoRect();
    if (rect.isEmpty()) {
        return QPointF(0, 0);
    }
    qreal x = 1.0 * (p.x() - rect.x()) / rect.width();
    qreal y = 1.0 * (p.y() - rect.y()) / rect.height();
    return QPointF(qBound(0.0, x, 1.0), qBound(0.0, y, 1.0));
}

QPoint VideoForm::relToWidget(const QPointF &rel) const
{
    QRect rect = editVideoRect();
    if (rect.isEmpty()) {
        return QPoint(0, 0);
    }
    return QPoint(rect.x() + qRound(rel.x() * rect.width()),
                  rect.y() + qRound(rel.y() * rect.height()));
}

QPointF VideoForm::editLocalToRel(const QPoint &p, const QRect &videoRect) const
{
    if (videoRect.isEmpty()) {
        return QPointF(0, 0);
    }
    qreal x = 1.0 * (p.x() - videoRect.x()) / videoRect.width();
    qreal y = 1.0 * (p.y() - videoRect.y()) / videoRect.height();
    return QPointF(qBound(0.0, x, 1.0), qBound(0.0, y, 1.0));
}

QPoint VideoForm::editRelToLocal(const QPointF &rel, const QRect &videoRect) const
{
    if (videoRect.isEmpty()) {
        return QPoint(0, 0);
    }
    return QPoint(videoRect.x() + qRound(rel.x() * videoRect.width()),
                  videoRect.y() + qRound(rel.y() * videoRect.height()));
}

QRect VideoForm::editPaletteBarRect(const QRect &videoRect) const
{
    const int margin = 6;
    QRect bar(videoRect.x() + margin, videoRect.y() + margin,
              qMax(0, videoRect.width() - margin * 2), 34);
    if (bar.width() <= 0) {
        return bar;
    }
    // VenMirror: la paleta se puede arrastrar; el desplazamiento se guarda
    // como fracción del vídeo (m_editPaletteOffset, (-1,-1) = arriba).
    if (m_editPaletteOffset != QPointF(-1.0, -1.0)) {
        int maxX = qMax(videoRect.x(), videoRect.right() - bar.width() + 1);
        int maxY = qMax(videoRect.y(), videoRect.bottom() - bar.height() + 1);
        int x = bar.x() + qRound(m_editPaletteOffset.x() * videoRect.width());
        int y = bar.y() + qRound(m_editPaletteOffset.y() * videoRect.height());
        bar.moveTo(qBound(videoRect.x(), x, maxX), qBound(videoRect.y(), y, maxY));
    }
    return bar;
}

QRect VideoForm::editHintRect(const QRect &videoRect) const
{
    QRect bar = editPaletteBarRect(videoRect);
    const int hintH = 20;
    int hintY = bar.bottom() + 4;
    // Si la paleta está pegada al borde inferior, la pista va encima.
    if (hintY + hintH > videoRect.y() + videoRect.height() && bar.y() - 4 - hintH >= videoRect.y()) {
        hintY = bar.y() - 4 - hintH;
    }
    return QRect(videoRect.x() + 6, hintY, qMax(0, videoRect.width() - 12), hintH);
}

QVector<VideoForm::EditPaletteButton> VideoForm::editPaletteButtons(const QRect &videoRect) const
{
    // Esta función es la única fuente de la geometría de la paleta: la
    // usan tanto el pintado como el hit-test, así que nunca discrepan.
    QVector<EditPaletteButton> buttons;
    QRect bar = editPaletteBarRect(videoRect);
    if (bar.width() <= 0) {
        return buttons;
    }
    struct ToolDef { const char *id; const char *text; int width; };
    static const ToolDef tools[] = {
        { "click", "Toque", 62 },
        { "wheel", "Joystick", 76 },
        { "aim", "Mirilla", 62 },
        { "drag", "Arrastre", 76 },
        { "switch", "Cambio", 68 },
        { "camera", "Cámara", 68 },
    };
    static const ToolDef actions[] = {
        { "save", "Guardar", 68 },
        { "exit", "Salir", 54 },
    };
    const int margin = 6;
    const int gap = 6;
    int needed = 0;
    for (const ToolDef &t : tools) {
        needed += t.width + gap;
    }
    for (const ToolDef &a : actions) {
        needed += a.width + gap;
    }
    needed -= gap;
    int avail = bar.width() - margin * 2;
    qreal scale = 1.0;
    if (needed > avail && needed > 0) {
        scale = qMax(0.45, 1.0 * avail / needed);
    }
    int x = bar.x() + margin;
    for (const ToolDef &t : tools) {
        int w = qMax(40, int(t.width * scale));
        buttons.append({ QString::fromUtf8(t.id), QString::fromUtf8(t.text), QRect(x, bar.y(), w, bar.height()) });
        x += w + gap;
    }
    int actionW = 0;
    for (const ToolDef &a : actions) {
        actionW += qMax(40, int(a.width * scale));
    }
    actionW += gap * (2 - 1);
    int ax = bar.right() - margin - actionW + 1;
    for (const ToolDef &a : actions) {
        int w = qMax(40, int(a.width * scale));
        buttons.append({ QString::fromUtf8(a.id), QString::fromUtf8(a.text), QRect(ax, bar.y(), w, bar.height()) });
        ax += w + gap;
    }
    return buttons;
}

QString VideoForm::editPaletteHit(const QPoint &localPos) const
{
    QRect videoRect = editVideoRectLocal();
    if (videoRect.isEmpty()) {
        return QString();
    }
    for (const EditPaletteButton &button : editPaletteButtons(videoRect)) {
        if (button.rect.contains(localPos)) {
            return button.id;
        }
    }
    return QString();
}

QPointF VideoForm::editNodeAnchor(const KeyMap::KeyMapNode &node) const
{
    switch (node.type) {
    case KeyMap::KMT_CLICK:
    case KeyMap::KMT_CLICK_TWICE:
        return node.data.click.keyNode.pos;
    case KeyMap::KMT_CLICK_MULTI:
        if (node.data.clickMulti.keyNode.delayClickNodesCount > 0) {
            return node.data.clickMulti.keyNode.delayClickNodes[0].pos;
        }
        return QPointF(0, 0);
    case KeyMap::KMT_STEER_WHEEL:
        return node.data.steerWheel.centerPos;
    case KeyMap::KMT_DRAG:
        return node.data.drag.keyNode.pos;
    case KeyMap::KMT_MOUSE_MOVE:
        return node.data.mouseMove.startPos;
    case KeyMap::KMT_ANDROID_KEY:
        return node.data.androidKey.keyNode.pos;
    default:
        return QPointF(0, 0);
    }
}

QPointF VideoForm::editDragEndPos(const KeyMap::KeyMapNode &node, int index) const
{
    if (node.type != KeyMap::KMT_DRAG) {
        return QPointF(0, 0);
    }
    if (m_editDragEndPendingValid && index == m_editSelected) {
        return m_editDragEndPending;
    }
    return node.data.drag.keyNode.extendPos;
}

QPoint VideoForm::editClampDisplayPoint(const QPointF &rel, const QRect &videoRect, int radius) const
{
    // El centro dibujado nunca tapa la paleta ni se sale del vídeo. El
    // hit-test usa este mismo centro, así que clic y dibujo coinciden.
    QPoint center = editRelToLocal(rel, videoRect);
    QRect panel = editPaletteBarRect(videoRect).united(editHintRect(videoRect));
    int top = videoRect.top() + radius + 2;
    int left = videoRect.left() + radius + 2;
    int right = videoRect.right() - radius - 2;
    int bottom = videoRect.bottom() - radius - 2;
    // La paleta y la pista ocupan una banda: si está en la mitad superior
    // los controles no se colocan debajo de ella; si está abajo, encima.
    if (panel.center().y() < videoRect.center().y()) {
        top = panel.bottom() + radius + 4;
    } else {
        bottom = panel.top() - radius - 4;
    }
    if (right < left) {
        left = videoRect.center().x();
        right = left;
    }
    if (bottom < top) {
        top = videoRect.center().y();
        bottom = top;
    }
    return QPoint(qBound(left, center.x(), right), qBound(top, center.y(), bottom));
}

QPoint VideoForm::editNodeDisplayCenter(const KeyMap::KeyMapNode &node, const QRect &videoRect, int radius) const
{
    return editClampDisplayPoint(editNodeAnchor(node), videoRect, radius);
}

int VideoForm::editHitTestNode(const QPoint &localPos, bool *hitEndHandle) const
{
    if (hitEndHandle) {
        *hitEndHandle = false;
    }
    if (m_editKeyMap.isNull()) {
        return -1;
    }
    const QVector<KeyMap::KeyMapNode> &nodes = m_editKeyMap->keyMapNodes();
    QRect videoRect = editVideoRectLocal();
    if (videoRect.isEmpty()) {
        return -1;
    }
    // El extremo final de un arrastre se comprueba primero: está cerca
    // del inicio y si no se mirara antes, el inicio se lo comería.
    int bestEnd = -1;
    int bestEndDist = 20 * 20;
    for (int i = 0; i < nodes.size(); ++i) {
        if (nodes.at(i).type != KeyMap::KMT_DRAG) {
            continue;
        }
        QPoint endPt = editClampDisplayPoint(editDragEndPos(nodes.at(i), i), videoRect, 8);
        int dx = localPos.x() - endPt.x();
        int dy = localPos.y() - endPt.y();
        int d2 = dx * dx + dy * dy;
        if (d2 <= bestEndDist) {
            bestEndDist = d2;
            bestEnd = i;
        }
    }
    if (bestEnd >= 0) {
        if (hitEndHandle) {
            *hitEndHandle = true;
        }
        return bestEnd;
    }
    int best = -1;
    int bestDist = 46 * 46;
    for (int i = 0; i < nodes.size(); ++i) {
        const KeyMap::KeyMapNode &node = nodes.at(i);
        int radius = (node.type == KeyMap::KMT_STEER_WHEEL) ? 46 : 28;
        QPoint center = editNodeDisplayCenter(node, videoRect, radius == 46 ? 46 : 16);
        int dx = localPos.x() - center.x();
        int dy = localPos.y() - center.y();
        int d2 = dx * dx + dy * dy;
        // <= para que en empate gane el último (el dibujado encima).
        if (d2 <= radius * radius && d2 <= bestDist) {
            bestDist = d2;
            best = i;
        }
    }
    return best;
}

QString VideoForm::editKeyLabel(KeyMap::ActionType type, int key) const
{
    if (key == Qt::Key_unknown) {
        return QString("?");
    }
    if (type == KeyMap::AT_MOUSE) {
        QString name = m_editKeyMap.isNull() ? QString() : m_editKeyMap->keyName(type, key);
        if (name == "LeftButton") {
            return QString("Clic izq.");
        }
        if (name == "RightButton") {
            return QString("Clic der.");
        }
        if (name == "MiddleButton") {
            return QString("Clic medio");
        }
        return name.isEmpty() ? QString("Clic") : name;
    }
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QString text = QKeySequence(QKeyCombination(Qt::NoModifier, Qt::Key(key))).toString();
#else
    QString text = QKeySequence(key).toString();
#endif
    return text.isEmpty() ? QString("?") : text;
}

QString VideoForm::editNodeKeyLabel(const KeyMap::KeyMapNode &node) const
{
    switch (node.type) {
    case KeyMap::KMT_CLICK:
    case KeyMap::KMT_CLICK_TWICE:
        return editKeyLabel(node.data.click.keyNode.type, node.data.click.keyNode.key);
    case KeyMap::KMT_CLICK_MULTI:
        return editKeyLabel(node.data.clickMulti.keyNode.type, node.data.clickMulti.keyNode.key);
    case KeyMap::KMT_DRAG:
        return editKeyLabel(node.data.drag.keyNode.type, node.data.drag.keyNode.key);
    case KeyMap::KMT_ANDROID_KEY:
        if (node.data.androidKey.keyNode.key == Qt::Key_unknown) {
            return QString("Android");
        }
        return editKeyLabel(node.data.androidKey.keyNode.type, node.data.androidKey.keyNode.key);
    case KeyMap::KMT_MOUSE_MOVE:
        return QString("Cámara");
    case KeyMap::KMT_STEER_WHEEL:
        return QString("Joystick");
    default:
        return QString("?");
    }
}

bool VideoForm::editNodeHasKey(const KeyMap::KeyMapNode &node) const
{
    switch (node.type) {
    case KeyMap::KMT_CLICK:
    case KeyMap::KMT_CLICK_TWICE:
        return node.data.click.keyNode.key != Qt::Key_unknown;
    case KeyMap::KMT_CLICK_MULTI:
        return node.data.clickMulti.keyNode.key != Qt::Key_unknown;
    case KeyMap::KMT_STEER_WHEEL:
        return node.data.steerWheel.left.key != Qt::Key_unknown
               && node.data.steerWheel.right.key != Qt::Key_unknown
               && node.data.steerWheel.up.key != Qt::Key_unknown
               && node.data.steerWheel.down.key != Qt::Key_unknown;
    case KeyMap::KMT_DRAG:
        return node.data.drag.keyNode.key != Qt::Key_unknown;
    case KeyMap::KMT_ANDROID_KEY:
        return node.data.androidKey.keyNode.key != Qt::Key_unknown;
    case KeyMap::KMT_MOUSE_MOVE:
        return true;
    default:
        return false;
    }
}

void VideoForm::editDrawMarkerLabel(QPainter *p, const QPoint &center, const QString &label) const
{
    QFont savedFont = p->font();
    if (QFontMetrics(savedFont).horizontalAdvance(label) <= 30) {
        p->drawText(QRect(center.x() - 18, center.y() - 9, 36, 18), Qt::AlignCenter, label);
        return;
    }
    QFont smallFont = savedFont;
    smallFont.setPointSize(9);
    p->setFont(smallFont);
    int w = QFontMetrics(smallFont).horizontalAdvance(label) + 8;
    p->drawText(QRect(center.x() - w / 2, center.y() + 17, w, 16), Qt::AlignCenter, label);
    p->setFont(savedFont);
}

void VideoForm::editDrawNode(QPainter *p, const KeyMap::KeyMapNode &node, int index, const QRect &videoRect) const
{
    bool selected = (index == m_editSelected);
    bool awaiting = (index == m_editAwaitingKey);
    bool hasKey = editNodeHasKey(node);
    QColor borderColor = selected ? QColor(255, 193, 7) : QColor(0, 229, 255);
    QPen pen(borderColor, selected ? 3 : 2);
    if (!hasKey) {
        pen.setStyle(Qt::DashLine);
    }
    QFont labelFont = p->font();
    labelFont.setPointSize(10);
    labelFont.setBold(true);
    p->setFont(labelFont);

    switch (node.type) {
    case KeyMap::KMT_STEER_WHEEL: {
        QPoint center = editNodeDisplayCenter(node, videoRect, 46);
        p->setPen(pen);
        p->setBrush(QColor(0, 0, 0, 140));
        p->drawEllipse(center, 46, 46);
        p->setPen(Qt::white);
        QFont dirFont = labelFont;
        dirFont.setPointSize(9);
        p->setFont(dirFont);
        p->drawText(QRect(center.x() - 30, center.y() - 46 - 17, 60, 15), Qt::AlignCenter,
                    editKeyLabel(node.data.steerWheel.up.type, node.data.steerWheel.up.key));
        p->drawText(QRect(center.x() - 30, center.y() + 46 + 2, 60, 15), Qt::AlignCenter,
                    editKeyLabel(node.data.steerWheel.down.type, node.data.steerWheel.down.key));
        p->drawText(QRect(center.x() - 46 - 42, center.y() - 8, 40, 16), Qt::AlignCenter,
                    editKeyLabel(node.data.steerWheel.left.type, node.data.steerWheel.left.key));
        p->drawText(QRect(center.x() + 46 + 2, center.y() - 8, 40, 16), Qt::AlignCenter,
                    editKeyLabel(node.data.steerWheel.right.type, node.data.steerWheel.right.key));
        p->setFont(labelFont);
        break;
    }
    case KeyMap::KMT_DRAG: {
        QPoint start = editNodeDisplayCenter(node, videoRect, 16);
        QPoint end = editClampDisplayPoint(editDragEndPos(node, index), videoRect, 8);
        QPen linePen(QColor(255, 213, 74), selected ? 3 : 2);
        p->setPen(linePen);
        p->setBrush(linePen.color());
        QLineF line(start, end);
        p->drawLine(line);
        if (line.length() > 1.0) {
            QPointF dir = line.unitVector().p2() - line.unitVector().p1();
            QPointF perp(-dir.y(), dir.x());
            QPointF tip(end);
            QPolygonF arrow;
            arrow << tip << (tip - dir * 12 + perp * 6) << (tip - dir * 12 - perp * 6);
            p->drawPolygon(arrow);
        }
        p->setPen(pen);
        p->setBrush(QColor(0, 0, 0, 140));
        p->drawEllipse(start, 16, 16);
        p->setPen(Qt::white);
        editDrawMarkerLabel(p, start, editNodeKeyLabel(node));
        p->setPen(pen);
        p->setBrush(QColor(0, 0, 0, 140));
        p->drawRect(end.x() - 7, end.y() - 7, 14, 14);
        break;
    }
    case KeyMap::KMT_MOUSE_MOVE: {
        QPoint center = editNodeDisplayCenter(node, videoRect, 16);
        p->setPen(pen);
        p->setBrush(QColor(0, 0, 0, 140));
        p->drawRoundedRect(center.x() - 14, center.y() - 10, 28, 20, 4, 4);
        p->drawEllipse(QPoint(center.x(), center.y()), 5, 5);
        p->setPen(Qt::white);
        QFont smallFont = labelFont;
        smallFont.setPointSize(9);
        p->setFont(smallFont);
        p->drawText(QRect(center.x() - 30, center.y() + 12, 60, 15), Qt::AlignCenter, QString("Cámara"));
        p->setFont(labelFont);
        break;
    }
    case KeyMap::KMT_CLICK:
    case KeyMap::KMT_CLICK_TWICE:
    case KeyMap::KMT_CLICK_MULTI:
    case KeyMap::KMT_ANDROID_KEY: {
        QPoint center = editNodeDisplayCenter(node, videoRect, 16);
        p->setPen(pen);
        p->setBrush(QColor(0, 0, 0, 140));
        p->drawEllipse(center, 16, 16);
        p->setPen(Qt::white);
        editDrawMarkerLabel(p, center, editNodeKeyLabel(node));
        if (node.type == KeyMap::KMT_CLICK_MULTI) {
            int count = node.data.clickMulti.keyNode.delayClickNodesCount;
            p->setPen(Qt::NoPen);
            p->setBrush(QColor(255, 193, 7));
            p->drawEllipse(QPoint(center.x() + 13, center.y() - 13), 8, 8);
            p->setPen(Qt::black);
            QFont countFont = labelFont;
            countFont.setPointSize(8);
            p->setFont(countFont);
            p->drawText(QRect(center.x() + 5, center.y() - 21, 16, 16), Qt::AlignCenter, QString::number(count));
            p->setFont(labelFont);
        }
        break;
    }
    default:
        break;
    }

    if (awaiting) {
        // Anillo discontinuo: este nodo está esperando una tecla.
        int r = (node.type == KeyMap::KMT_STEER_WHEEL) ? 46 : 16;
        QPoint center = editNodeDisplayCenter(node, videoRect, r);
        QPen awaitPen(QColor(255, 193, 7), 2, Qt::DashLine);
        p->setPen(awaitPen);
        p->setBrush(Qt::NoBrush);
        p->drawEllipse(center, r + 8, r + 8);
    }
}

void VideoForm::paintEditOverlay(QPainter *painter)
{
    if (!m_editing || m_editKeyMap.isNull()) {
        return;
    }
    QRect videoRect = editVideoRectLocal();
    if (videoRect.isEmpty()) {
        return;
    }
    QPainter &p = *painter;
    p.setRenderHint(QPainter::Antialiasing, true);
    // Oscurecer un poco el vídeo para que se vean los marcadores.
    p.fillRect(videoRect, QColor(0, 0, 0, 70));

    // Paleta
    QRect bar = editPaletteBarRect(videoRect);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(20, 20, 30, 210));
    p.drawRoundedRect(bar, 8, 8);
    QFont buttonFont = p.font();
    buttonFont.setPointSize(10);
    buttonFont.setBold(true);
    p.setFont(buttonFont);
    for (const EditPaletteButton &button : editPaletteButtons(videoRect)) {
        bool armed = (button.id == "click" && m_editTool == EditTool::Click)
                     || (button.id == "wheel" && m_editTool == EditTool::SteerWheel)
                     || (button.id == "aim" && m_editTool == EditTool::Aim)
                     || (button.id == "drag" && m_editTool == EditTool::Drag)
                     || (button.id == "switch" && m_editAwaitingSwitchKey)
                     || (button.id == "camera" && !m_editKeyMap.isNull() && m_editKeyMap->isValidMouseMoveMap());
        QColor bg;
        if (button.id == "exit") {
            bg = QColor(180, 60, 60, 230);
        } else if (button.id == "save") {
            bg = QColor(0, 150, 80, 230);
        } else if (armed) {
            bg = QColor(255, 170, 0, 230);
        } else {
            bg = QColor(70, 70, 90, 230);
        }
        p.setPen(Qt::NoPen);
        p.setBrush(bg);
        p.drawRoundedRect(button.rect, 6, 6);
        p.setPen(Qt::white);
        p.drawText(button.rect, Qt::AlignCenter, button.text);
    }

    // Pista de ayuda
    QRect hintRect = editHintRect(videoRect);
    QFont hintFont = p.font();
    hintFont.setPointSize(9);
    hintFont.setBold(false);
    p.setFont(hintFont);
    p.setPen(QColor(255, 255, 255, 230));
    QString hint = QFontMetrics(hintFont).elidedText(m_editHint, Qt::ElideRight, hintRect.width());
    p.drawText(hintRect, Qt::AlignLeft | Qt::AlignVCenter, hint);

    // Nodos
    const QVector<KeyMap::KeyMapNode> &nodes = m_editKeyMap->keyMapNodes();
    for (int i = 0; i < nodes.size(); ++i) {
        editDrawNode(&p, nodes.at(i), i, videoRect);
    }
}

QPointF VideoForm::editOffsetPos(const QPointF &pos, const QPointF &delta) const
{
    return QPointF(qBound(0.0, pos.x() + delta.x(), 1.0), qBound(0.0, pos.y() + delta.y(), 1.0));
}

void VideoForm::editClearNodeKeys(KeyMap::KeyMapNode &node) const
{
    // Dejar la tecla sin asignar para que la copia nunca repita la
    // tecla del original (dos controles con la misma tecla serían
    // ambiguos). La copia queda en espera de tecla.
    switch (node.type) {
    case KeyMap::KMT_CLICK:
    case KeyMap::KMT_CLICK_TWICE:
        node.data.click.keyNode.type = KeyMap::AT_KEY;
        node.data.click.keyNode.key = Qt::Key_unknown;
        break;
    case KeyMap::KMT_CLICK_MULTI:
        node.data.clickMulti.keyNode.type = KeyMap::AT_KEY;
        node.data.clickMulti.keyNode.key = Qt::Key_unknown;
        break;
    case KeyMap::KMT_DRAG:
        node.data.drag.keyNode.type = KeyMap::AT_KEY;
        node.data.drag.keyNode.key = Qt::Key_unknown;
        break;
    case KeyMap::KMT_ANDROID_KEY:
        node.data.androidKey.keyNode.type = KeyMap::AT_KEY;
        node.data.androidKey.keyNode.key = Qt::Key_unknown;
        break;
    default:
        break;
    }
}

void VideoForm::editPlaceNode(const QPointF &rel)
{
    if (m_editKeyMap.isNull()) {
        return;
    }
    QPointF pos(qBound(0.0, rel.x(), 1.0), qBound(0.0, rel.y(), 1.0));
    KeyMap::KeyMapNode node;
    EditTool tool = m_editTool;
    m_editTool = EditTool::None;
    switch (tool) {
    case EditTool::Click:
    case EditTool::Aim:
        // Mirilla es un KMT_CLICK normal: el mantener pulsado mientras
        // la tecla está abajo ya es el comportamiento de KMT_CLICK.
        node.type = KeyMap::KMT_CLICK;
        node.data.click.keyNode = KeyMap::KeyNode(KeyMap::AT_KEY, Qt::Key_unknown, pos);
        node.data.click.switchMap = false;
        break;
    case EditTool::SteerWheel:
        node.type = KeyMap::KMT_STEER_WHEEL;
        node.data.steerWheel.centerPos = pos;
        node.data.steerWheel.left = KeyMap::KeyNode(KeyMap::AT_KEY, Qt::Key_A, QPointF(), QPointF(), 0.05);
        node.data.steerWheel.right = KeyMap::KeyNode(KeyMap::AT_KEY, Qt::Key_D, QPointF(), QPointF(), 0.05);
        node.data.steerWheel.up = KeyMap::KeyNode(KeyMap::AT_KEY, Qt::Key_W, QPointF(), QPointF(), 0.11);
        node.data.steerWheel.down = KeyMap::KeyNode(KeyMap::AT_KEY, Qt::Key_S, QPointF(), QPointF(), 0.11);
        break;
    case EditTool::Drag: {
        node.type = KeyMap::KMT_DRAG;
        QPointF endPos(qBound(0.0, pos.x() + 0.1, 1.0), pos.y());
        node.data.drag.keyNode = KeyMap::KeyNode(KeyMap::AT_KEY, Qt::Key_unknown, pos, endPos);
        node.data.drag.startDelay = 0;
        node.data.drag.dragSpeed = 1.0f;
        break;
    }
    default:
        return;
    }
    if (!m_editKeyMap->addNode(node)) {
        setEditHint(QString("No se pudo añadir el control."));
        update();
        return;
    }
    int index = m_editKeyMap->keyMapNodes().size() - 1;
    m_editSelected = index;
    if (tool == EditTool::SteerWheel) {
        m_editAwaitingKey = -1;
        setEditHint(QString("Joystick colocado (WASD). Arrástralo para moverlo."));
    } else {
        m_editAwaitingKey = index;
        setEditHint(QString("Pulsa una tecla para asignar el control… (Esc cancela)"));
    }
    update();
}

void VideoForm::editDuplicateNode(int index)
{
    if (m_editKeyMap.isNull()) {
        return;
    }
    const QVector<KeyMap::KeyMapNode> &nodes = m_editKeyMap->keyMapNodes();
    if (index < 0 || index >= nodes.size()) {
        return;
    }
    const KeyMap::KeyMapNode &src = nodes.at(index);
    // El joystick no se puede duplicar con teclas nuevas: la copia
    // repetiría sus 4 teclas de dirección y setSteerWheelKeys rechaza
    // duplicados. La cámara tampoco: solo puede haber una y addNode
    // reemplazaría la original. En ambos casos, colocar uno nuevo.
    if (src.type == KeyMap::KMT_STEER_WHEEL || src.type == KeyMap::KMT_MOUSE_MOVE) {
        setEditHint(QString("Este control no se puede duplicar; coloca uno nuevo."));
        update();
        return;
    }
    // Copia campo a campo (sin copiar el struct entero) con un
    // desplazamiento de (+0.03, +0.03) y las teclas limpias.
    KeyMap::KeyMapNode copy;
    copy.type = src.type;
    copy.comment = src.comment;
    QPointF delta(0.03, 0.03);
    switch (src.type) {
    case KeyMap::KMT_CLICK:
    case KeyMap::KMT_CLICK_TWICE:
        // KMT_CLICK_TWICE comparte el almacenamiento con KMT_CLICK.
        copy.data.click.keyNode = src.data.click.keyNode;
        copy.data.click.keyNode.pos = editOffsetPos(src.data.click.keyNode.pos, delta);
        copy.data.click.switchMap = src.data.click.switchMap;
        break;
    case KeyMap::KMT_CLICK_MULTI:
        copy.data.clickMulti.keyNode = src.data.clickMulti.keyNode;
        for (int i = 0; i < copy.data.clickMulti.keyNode.delayClickNodesCount; ++i) {
            copy.data.clickMulti.keyNode.delayClickNodes[i].pos =
                editOffsetPos(copy.data.clickMulti.keyNode.delayClickNodes[i].pos, delta);
        }
        break;
    case KeyMap::KMT_DRAG:
        copy.data.drag.keyNode = src.data.drag.keyNode;
        copy.data.drag.keyNode.pos = editOffsetPos(src.data.drag.keyNode.pos, delta);
        copy.data.drag.keyNode.extendPos = editOffsetPos(src.data.drag.keyNode.extendPos, delta);
        copy.data.drag.startDelay = src.data.drag.startDelay;
        copy.data.drag.dragSpeed = src.data.drag.dragSpeed;
        break;
    case KeyMap::KMT_ANDROID_KEY:
        copy.data.androidKey.keyNode = src.data.androidKey.keyNode;
        break;
    default:
        return;
    }
    editClearNodeKeys(copy);
    if (!m_editKeyMap->addNode(copy)) {
        setEditHint(QString("No se pudo duplicar el control."));
        update();
        return;
    }
    m_editSelected = m_editKeyMap->keyMapNodes().size() - 1;
    m_editAwaitingKey = m_editSelected;
    setEditHint(QString("Copia creada: pulsa una tecla para asignarla… (Esc cancela)"));
    update();
}

void VideoForm::editCommitDragEnd(int index, const QPointF &endPos)
{
    if (m_editKeyMap.isNull()) {
        return;
    }
    const QVector<KeyMap::KeyMapNode> &nodes = m_editKeyMap->keyMapNodes();
    if (index < 0 || index >= nodes.size()) {
        return;
    }
    const KeyMap::KeyMapNode &src = nodes.at(index);
    if (src.type != KeyMap::KMT_DRAG) {
        return;
    }
    // setNodePos solo mueve el arrastre entero (inicio y fin juntos), así
    // que mover solo el extremo se hace con una copia con el fin nuevo:
    // primero se añade la copia y luego se borra el original, para no
    // perder el nodo si algo falla.
    KeyMap::KeyMapNode copy;
    copy.type = KeyMap::KMT_DRAG;
    copy.comment = src.comment;
    copy.data.drag.keyNode = src.data.drag.keyNode;
    copy.data.drag.keyNode.extendPos = QPointF(qBound(0.0, endPos.x(), 1.0), qBound(0.0, endPos.y(), 1.0));
    copy.data.drag.startDelay = src.data.drag.startDelay;
    copy.data.drag.dragSpeed = src.data.drag.dragSpeed;
    if (!m_editKeyMap->addNode(copy)) {
        return;
    }
    if (!m_editKeyMap->removeNode(index)) {
        return;
    }
    m_editSelected = m_editKeyMap->keyMapNodes().size() - 1;
}

bool VideoForm::isEditModifierKey(int key) const
{
    switch (key) {
    case Qt::Key_Shift:
    case Qt::Key_Control:
    case Qt::Key_Alt:
    case Qt::Key_Meta:
    case Qt::Key_AltGr:
    case Qt::Key_CapsLock:
    case Qt::Key_NumLock:
    case Qt::Key_ScrollLock:
    case Qt::Key_Super_L:
    case Qt::Key_Super_R:
    case Qt::Key_Hyper_L:
    case Qt::Key_Hyper_R:
        return true;
    default:
        return false;
    }
}

bool VideoForm::editHandleMousePress(QMouseEvent *event)
{
    if (m_editKeyMap.isNull()) {
        return false;
    }
    // Fase 3: capturando la tecla de cambio: un clic (izq./der.) sobre el
    // vídeo la asigna como botón del ratón (AT_MOUSE). Un clic sobre el
    // botón "Cambio" de la paleta cancela la captura; un clic sobre otro
    // botón de la paleta cae al despacho normal de abajo; fuera del vídeo
    // no se asigna nada.
    if (m_editAwaitingSwitchKey
        && (event->button() == Qt::LeftButton || event->button() == Qt::RightButton)) {
        QWidget *vw = videoWidget();
        if (vw && editVideoRect().contains(event->pos())) {
            QPoint local = vw->mapFrom(this, event->pos());
            QString paletteHit = editPaletteHit(local);
            if (paletteHit == "switch") {
                m_editAwaitingSwitchKey = false;
                setEditHint(editDefaultHint());
                update();
                event->accept();
                return true;
            }
            if (paletteHit.isEmpty()
                && !editPaletteBarRect(editVideoRectLocal()).contains(local)) {
                int mouseKey = (event->button() == Qt::LeftButton) ? Qt::LeftButton : Qt::RightButton;
                if (editKeyUsedByNode(KeyMap::AT_MOUSE, mouseKey)) {
                    setEditHint(QString("Ese botón ya lo usa un control, elige otro."));
                } else {
                    m_editKeyMap->setSwitchKey(KeyMap::AT_MOUSE, mouseKey);
                    m_editAwaitingSwitchKey = false;
                    setEditHint(QString("Tecla de cambio: %1").arg(editSwitchKeyLabel()));
                }
                update();
                event->accept();
                return true;
            }
        }
    }
    if (event->button() != Qt::LeftButton) {
        // En edición ningún botón dispara acciones del juego.
        event->accept();
        return true;
    }
    QWidget *vw = videoWidget();
    if (!vw) {
        return false;
    }
    // Fuera del vídeo, comportamiento normal (arrastrar la ventana).
    if (!editVideoRect().contains(event->pos())) {
        return false;
    }
    QPoint local = vw->mapFrom(this, event->pos());
    QString hit = editPaletteHit(local);
    if (!hit.isEmpty()) {
        // Cualquier otro botón de la paleta cancela la captura de la tecla
        // de cambio (el botón "Cambio" la conmuta en su propia rama).
        if (hit != "switch") {
            m_editAwaitingSwitchKey = false;
        }
        if (hit == "click") {
            m_editTool = (m_editTool == EditTool::Click) ? EditTool::None : EditTool::Click;
            setEditHint(m_editTool == EditTool::Click ? QString("Toque: haz clic en el vídeo para colocarlo.")
                                                      : editDefaultHint());
        } else if (hit == "wheel") {
            m_editTool = (m_editTool == EditTool::SteerWheel) ? EditTool::None : EditTool::SteerWheel;
            setEditHint(m_editTool == EditTool::SteerWheel ? QString("Joystick: haz clic en el vídeo para colocarlo (WASD).")
                                                           : editDefaultHint());
        } else if (hit == "aim") {
            m_editTool = (m_editTool == EditTool::Aim) ? EditTool::None : EditTool::Aim;
            setEditHint(m_editTool == EditTool::Aim ? QString("Mirilla: haz clic en el vídeo para colocarla.")
                                                    : editDefaultHint());
        } else if (hit == "drag") {
            m_editTool = (m_editTool == EditTool::Drag) ? EditTool::None : EditTool::Drag;
            setEditHint(m_editTool == EditTool::Drag ? QString("Arrastre: haz clic en el vídeo para colocar el inicio.")
                                                     : editDefaultHint());
        } else if (hit == "switch") {
            m_editAwaitingSwitchKey = !m_editAwaitingSwitchKey;
            m_editTool = EditTool::None;
            m_editAwaitingKey = -1;
            setEditHint(m_editAwaitingSwitchKey ? QString("Pulsa una tecla o haz clic para la tecla de cambio… (Esc cancela)")
                                                : editDefaultHint());
        } else if (hit == "camera") {
            m_editTool = EditTool::None;
            editToggleMouseMoveMap();
        } else if (hit == "save") {
            saveKeymapEdit();
            event->accept();
            return true;
        } else if (hit == "exit") {
            exitKeymapEdit();
            event->accept();
            return true;
        }
        update();
        event->accept();
        return true;
    }

    // VenMirror: fondo de la paleta (sin botón) = agarrarla y arrastrarla.
    // Doble clic la devuelve arriba (ver mouseDoubleClickEvent).
    if (editPaletteBarRect(editVideoRectLocal()).contains(local)) {
        m_editPaletteDragging = true;
        m_editPaletteDragLast = event->pos();
        if (m_editPaletteOffset == QPointF(-1.0, -1.0)) {
            m_editPaletteOffset = QPointF(0.0, 0.0);
        }
        m_editSelected = -1;
        m_editAwaitingKey = -1;
        m_editAwaitingSwitchKey = false;
        setEditHint(QString("Paleta: arrástrala para moverla (doble clic la devuelve arriba)."));
        update();
        event->accept();
        return true;
    }

    QPointF rel = widgetToRel(event->pos());
    bool hitEnd = false;
    int hitNode = editHitTestNode(local, &hitEnd);
    if (hitNode >= 0) {
        m_editSelected = hitNode;
        m_editAwaitingKey = -1;
        m_editDragging = true;
        m_editDragLast = event->pos();
        m_editDragEndHandle = hitEnd;
        if (hitEnd) {
            m_editDragEndPending = editDragEndPos(m_editKeyMap->keyMapNodes().at(hitNode), hitNode);
            m_editDragEndPendingValid = true;
        }
        if (m_editKeyMap->keyMapNodes().at(hitNode).type == KeyMap::KMT_STEER_WHEEL) {
            setEditHint(QString("Joystick seleccionado. Doble clic para cambiar sus teclas."));
        } else {
            setEditHint(QString("Control seleccionado. Arrástralo para moverlo o pulsa una tecla para cambiarla."));
        }
        update();
        event->accept();
        return true;
    }
    if (m_editTool != EditTool::None) {
        editPlaceNode(rel);
        event->accept();
        return true;
    }
    m_editSelected = -1;
    m_editAwaitingKey = -1;
    setEditHint(editDefaultHint());
    update();
    event->accept();
    return true;
}

bool VideoForm::editHandleMouseMove(QMouseEvent *event)
{
    if (m_editKeyMap.isNull()) {
        return false;
    }
    if (m_editPaletteDragging) {
        QRect videoRect = editVideoRectLocal();
        if (videoRect.width() > 0 && videoRect.height() > 0) {
            QPoint delta = event->pos() - m_editPaletteDragLast;
            m_editPaletteDragLast = event->pos();
            const int margin = 6;
            const int barW = qMax(0, videoRect.width() - margin * 2);
            const int barH = 34;
            // La barra no puede salir del vídeo (ver editPaletteBarRect).
            qreal dx = m_editPaletteOffset.x() * videoRect.width() + delta.x();
            qreal dy = m_editPaletteOffset.y() * videoRect.height() + delta.y();
            const qreal minDx = -margin;
            const qreal maxDx = qMax(minDx, qreal(videoRect.width() - barW - margin));
            const qreal minDy = -margin;
            const qreal maxDy = qMax(minDy, qreal(videoRect.height() - barH - margin));
            dx = qBound(minDx, dx, maxDx);
            dy = qBound(minDy, dy, maxDy);
            m_editPaletteOffset = QPointF(dx / videoRect.width(), dy / videoRect.height());
            update();
        }
        event->accept();
        return true;
    }
    if (!m_editDragging) {
        // Dentro del vídeo no se reenvía nada al dispositivo en edición.
        return editVideoRect().contains(event->pos());
    }
    QPointF rel = widgetToRel(event->pos());
    QPointF lastRel = widgetToRel(m_editDragLast);
    QPointF delta = rel - lastRel;
    m_editDragLast = event->pos();
    if (m_editDragEndHandle && m_editDragEndPendingValid) {
        // Vista previa del extremo; se confirma al soltar el botón.
        m_editDragEndPending = QPointF(qBound(0.0, m_editDragEndPending.x() + delta.x(), 1.0),
                                       qBound(0.0, m_editDragEndPending.y() + delta.y(), 1.0));
        update();
        event->accept();
        return true;
    }
    if (m_editSelected < 0) {
        event->accept();
        return true;
    }
    const QVector<KeyMap::KeyMapNode> &nodes = m_editKeyMap->keyMapNodes();
    if (m_editSelected >= nodes.size()) {
        event->accept();
        return true;
    }
    QPointF anchor = editNodeAnchor(nodes.at(m_editSelected));
    m_editKeyMap->setNodePos(m_editSelected, anchor + delta);
    update();
    event->accept();
    return true;
}

bool VideoForm::editHandleMouseRelease(QMouseEvent *event)
{
    if (m_editKeyMap.isNull()) {
        return false;
    }
    if (m_editPaletteDragging) {
        m_editPaletteDragging = false;
        // Recordar la posición entre sesiones (userdata.ini).
        Config::getInstance().setEditPaletteOffset(m_editPaletteOffset.x(), m_editPaletteOffset.y());
        update();
        event->accept();
        return true;
    }
    if (m_editDragging) {
        bool wasEndHandle = m_editDragEndHandle;
        int index = m_editSelected;
        QPointF endPos = m_editDragEndPending;
        m_editDragging = false;
        m_editDragEndHandle = false;
        m_editDragEndPendingValid = false;
        if (wasEndHandle && index >= 0) {
            editCommitDragEnd(index, endPos);
        }
        update();
        event->accept();
        return true;
    }
    // Sin arrastre: dentro del vídeo no se reenvía la liberación.
    if (editVideoRect().contains(event->pos())) {
        event->accept();
        return true;
    }
    return false;
}

void VideoForm::editHandleKeyPress(QKeyEvent *event)
{
    event->accept();
    if (event->isAutoRepeat()) {
        return;
    }
    if (m_editKeyMap.isNull()) {
        return;
    }
    int key = event->key();

    if (key == Qt::Key_Escape) {
        if (m_editAwaitingSwitchKey) {
            m_editAwaitingSwitchKey = false;
            setEditHint(editDefaultHint());
            update();
        } else if (m_editAwaitingKey >= 0) {
            m_editAwaitingKey = -1;
            setEditHint(editDefaultHint());
            update();
        } else {
            exitKeymapEdit();
        }
        return;
    }
    if ((event->modifiers() & Qt::ControlModifier) && key == Qt::Key_S) {
        // Ctrl+S guardar y Ctrl+Mayús+S guardar como: el mismo diálogo
        // de nombre (v1.1.0); la Mayús no cambia nada aquí.
        saveKeymapEdit();
        return;
    }

    // Fase 3: capturando la tecla de cambio de modo.
    if (m_editAwaitingSwitchKey) {
        if (isEditModifierKey(key)) {
            return;
        }
        if (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) {
            return;
        }
        if (key == Qt::Key_F1) {
            setEditHint(QString("F1 está reservada para ver el mapa, elige otra."));
            update();
            return;
        }
        if (editKeyUsedByNode(KeyMap::AT_KEY, key)) {
            setEditHint(QString("Esa tecla ya la usa un control, elige otra."));
            update();
            return;
        }
        m_editKeyMap->setSwitchKey(KeyMap::AT_KEY, key);
        m_editAwaitingSwitchKey = false;
        setEditHint(QString("Tecla de cambio: %1").arg(editSwitchKeyLabel()));
        update();
        return;
    }

    if (m_editAwaitingKey >= 0) {
        if (isEditModifierKey(key)) {
            return;
        }
        // v1.1.0: Mayús SÍ vale (para símbolos como ! " # $ % & / ( ) =
        // ? ¡ ¿ y demás teclas con Mayús); Ctrl/Alt/Meta siguen siendo
        // atajos reservados y no se asignan.
        if (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) {
            return;
        }
        if (key == Qt::Key_F1) {
            setEditHint(QString("F1 está reservada para ver el mapa, elige otra."));
            update();
            return;
        }
        if (key == m_editKeyMap->getSwitchKey()) {
            setEditHint(QString("Esa tecla es la de cambio de mapa, elige otra."));
            update();
            return;
        }
        if (editKeyUsedByOtherNode(m_editAwaitingKey, KeyMap::AT_KEY, key)) {
            setEditHint(QString("Esa tecla ya la usa otro control, elige otra."));
            update();
            return;
        }
        if (m_editKeyMap->setNodeKey(m_editAwaitingKey, KeyMap::AT_KEY, key)) {
            setEditHint(QString("Tecla asignada: %1").arg(editKeyLabel(KeyMap::AT_KEY, key)));
        } else {
            setEditHint(QString("Esa tecla no se puede asignar a este control."));
        }
        m_editAwaitingKey = -1;
        update();
        return;
    }

    if ((event->modifiers() & Qt::ControlModifier) && key == Qt::Key_D) {
        if (m_editSelected >= 0) {
            editDuplicateNode(m_editSelected);
        }
        return;
    }

    if (m_editSelected < 0) {
        return;
    }
    if (key == Qt::Key_Delete || key == Qt::Key_Backspace) {
        if (m_editKeyMap->removeNode(m_editSelected)) {
            setEditHint(QString("Control borrado."));
        }
        m_editSelected = -1;
        m_editAwaitingKey = -1;
        update();
        return;
    }
    if (isEditModifierKey(key)) {
        return;
    }
    // v1.1.0: Mayús SÍ vale aquí también (reasignación directa al
    // control seleccionado); Ctrl/Alt/Meta no.
    if (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) {
        return;
    }
    if (key == Qt::Key_F1) {
        setEditHint(QString("F1 está reservada para ver el mapa, elige otra."));
        update();
        return;
    }
    if (key == m_editKeyMap->getSwitchKey()) {
        setEditHint(QString("Esa tecla es la de cambio de mapa, elige otra."));
        update();
        return;
    }
    if (editKeyUsedByOtherNode(m_editSelected, KeyMap::AT_KEY, key)) {
        setEditHint(QString("Esa tecla ya la usa otro control, elige otra."));
        update();
        return;
    }
    if (m_editKeyMap->setNodeKey(m_editSelected, KeyMap::AT_KEY, key)) {
        setEditHint(QString("Tecla asignada: %1").arg(editKeyLabel(KeyMap::AT_KEY, key)));
        update();
    }
}
