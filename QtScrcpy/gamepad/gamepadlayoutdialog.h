#ifndef VENMIRROR_GAMEPADLAYOUTDIALOG_H
#define VENMIRROR_GAMEPADLAYOUTDIALOG_H

#include "gamepadlayout.h"
#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMap>
#include <QMouseEvent>
#include <QPushButton>
#include <QVBoxLayout>

// Controller-shaped binding panel. No touch-keymap data is modified.
class GamepadLayoutDialog : public QDialog {
public:
    explicit GamepadLayoutDialog(const QByteArray &json, int reservedInput, QWidget *parent = nullptr)
        : QDialog(parent), m_root(QJsonDocument::fromJson(json).object()),
          m_bindings(m_root.value(QStringLiteral("bindings")).toObject()), m_reservedInput(reservedInput)
    {
        setWindowTitle(tr("Controller mapping"));
        auto *outer = new QVBoxLayout(this);
        m_hint = new QLabel(tr("Select a control, then press a key or mouse button."), this);
        m_hint->setWordWrap(true);
        outer->addWidget(m_hint);
        auto *grid = new QGridLayout;
        outer->addLayout(grid);
        struct Item { const char *id; int row; int column; };
        const Item items[] = {
            {"LT", 0, 0}, {"LB", 0, 1}, {"Back", 0, 3}, {"Guide", 0, 4}, {"Start", 0, 5}, {"RB", 0, 7}, {"RT", 0, 8},
            {"LY-", 1, 1}, {"DpadUp", 1, 3}, {"Y", 1, 7},
            {"LX-", 2, 0}, {"L3", 2, 1}, {"LX+", 2, 2}, {"DpadLeft", 2, 3}, {"DpadRight", 2, 5}, {"X", 2, 6}, {"B", 2, 8},
            {"LY+", 3, 1}, {"DpadDown", 3, 3}, {"A", 3, 7},
            {"RY-", 4, 7}, {"RX-", 5, 6}, {"R3", 5, 7}, {"RX+", 5, 8}, {"RY+", 6, 7}
        };
        for (const Item &item : items) {
            const QString id = QString::fromLatin1(item.id);
            auto *button = new QPushButton(this);
            m_buttons.insert(id, button);
            grid->addWidget(button, item.row, item.column);
            updateButton(id);
            connect(button, &QPushButton::clicked, this, [this, id]() {
                m_capturing = id;
                m_hint->setText(tr("Press a key or mouse button for %1.").arg(id));
                m_clear->setEnabled(true);
                m_cancelCapture->setEnabled(true);
            });
        }
        m_clear = new QPushButton(tr("Clear selected binding"), this);
        m_cancelCapture = new QPushButton(tr("Cancel capture"), this);
        m_clear->setEnabled(false);
        m_cancelCapture->setEnabled(false);
        connect(m_clear, &QPushButton::clicked, this, [this]() {
            m_bindings.insert(m_capturing, QJsonArray());
            updateButton(m_capturing);
            finishCapture();
        });
        connect(m_cancelCapture, &QPushButton::clicked, this, [this]() { finishCapture(); });
        outer->addWidget(m_clear);
        outer->addWidget(m_cancelCapture);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        outer->addWidget(buttons);
        qApp->installEventFilter(this);
    }

    ~GamepadLayoutDialog() override { qApp->removeEventFilter(this); }

    QByteArray json() const
    {
        QJsonObject root = m_root;
        root.insert(QStringLiteral("bindings"), m_bindings);
        return QJsonDocument(root).toJson();
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        QWidget *widget = qobject_cast<QWidget *>(watched);
        if (!widget || (widget != this && !isAncestorOf(widget))) return QDialog::eventFilter(watched, event);
        if (event->type() == QEvent::KeyRelease && m_suppressKey == static_cast<QKeyEvent *>(event)->key()) {
            m_suppressKey = -1;
            return true;
        }
        if (event->type() == QEvent::MouseButtonRelease
            && m_suppressMouse == static_cast<QMouseEvent *>(event)->button()) {
            m_suppressMouse = Qt::NoButton;
            return true;
        }
        if (m_capturing.isEmpty()) return QDialog::eventFilter(watched, event);
        if (widget == m_clear || widget == m_cancelCapture) return QDialog::eventFilter(watched, event);
        if (event->type() == QEvent::ShortcutOverride) {
            event->accept();
            return true;
        }
        QString name;
        if (event->type() == QEvent::KeyPress) {
            auto *key = static_cast<QKeyEvent *>(event);
            if (key->isAutoRepeat()) return true;
            m_suppressKey = key->key();
            const char *keyName = QMetaEnum::fromType<Qt::Key>().valueToKey(key->key());
            if (keyName) name = QString::fromLatin1(keyName);
        } else if (event->type() == QEvent::MouseButtonPress) {
            m_suppressMouse = static_cast<QMouseEvent *>(event)->button();
            switch (m_suppressMouse) {
            case Qt::LeftButton: name = QStringLiteral("LeftButton"); break;
            case Qt::RightButton: name = QStringLiteral("RightButton"); break;
            case Qt::MiddleButton: name = QStringLiteral("MiddleButton"); break;
            case Qt::XButton1: name = QStringLiteral("XButton1"); break;
            case Qt::XButton2: name = QStringLiteral("XButton2"); break;
            default: return true;
            }
        } else {
            return QDialog::eventFilter(watched, event);
        }
        if (name.isEmpty()) {
            m_hint->setText(tr("This input is unsupported. Try another input."));
            return true;
        }
        int inputId = 0;
        if (!gamepad::parseInput(name, &inputId) || inputId == m_reservedInput) {
            m_hint->setText(tr("This input is reserved or unsupported. Try another input."));
            return true;
        }
        QJsonArray values;
        if (!name.isEmpty()) values.append(name);
        m_bindings.insert(m_capturing, values);
        updateButton(m_capturing);
        finishCapture();
        return true;
    }

private:
    void finishCapture()
    {
        m_capturing.clear();
        m_hint->setText(tr("Select a control, then press a key or mouse button."));
        m_clear->setEnabled(false);
        m_cancelCapture->setEnabled(false);
    }
    void updateButton(const QString &id)
    {
        QStringList names;
        for (const QJsonValue &value : m_bindings.value(id).toArray()) names.append(value.toString());
        m_buttons.value(id)->setText(id + QLatin1Char('\n') + (names.isEmpty() ? tr("Unbound") : names.join(QStringLiteral(", "))));
    }
    QJsonObject m_root;
    QJsonObject m_bindings;
    QMap<QString, QPushButton *> m_buttons;
    QLabel *m_hint = nullptr;
    QPushButton *m_clear = nullptr;
    QPushButton *m_cancelCapture = nullptr;
    int m_reservedInput = 0;
    int m_suppressKey = -1;
    Qt::MouseButton m_suppressMouse = Qt::NoButton;
    QString m_capturing;
};
#endif
