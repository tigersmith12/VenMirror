#ifndef VENMIRROR_GAMEPADLAYOUT_H
#define VENMIRROR_GAMEPADLAYOUT_H

#include "gamepadstate.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QMetaEnum>
#include <QString>
#include <vector>

namespace gamepad {

// Keyboard inputs are positive Qt::Key values; mouse buttons are negative.
// This keeps e.g. Qt::LeftButton distinct from a keyboard key of the same value.
inline int mouseInput(int button) { return -button; }

struct Binding {
    int input;
    Control control;
};

inline bool controlForName(const QString &name, Control *control)
{
    struct Entry { const char *name; Control control; };
    static const Entry entries[] = {
        {"A", Control::South}, {"B", Control::East}, {"X", Control::West}, {"Y", Control::North},
        {"LB", Control::LeftShoulder}, {"RB", Control::RightShoulder},
        {"Back", Control::Back}, {"Start", Control::Start}, {"Guide", Control::Guide},
        {"L3", Control::LeftStick}, {"R3", Control::RightStick},
        {"LT", Control::LeftTrigger}, {"RT", Control::RightTrigger},
        {"DpadUp", Control::DpadUp}, {"DpadDown", Control::DpadDown},
        {"DpadLeft", Control::DpadLeft}, {"DpadRight", Control::DpadRight},
        {"LX-", Control::LxNegative}, {"LX+", Control::LxPositive},
        {"LY-", Control::LyNegative}, {"LY+", Control::LyPositive},
        {"RX-", Control::RxNegative}, {"RX+", Control::RxPositive},
        {"RY-", Control::RyNegative}, {"RY+", Control::RyPositive}
    };
    for (const Entry &entry : entries) {
        if (name == QLatin1String(entry.name)) {
            *control = entry.control;
            return true;
        }
    }
    return false;
}

inline bool parseInput(const QString &name, int *input)
{
    struct MouseEntry { const char *name; Qt::MouseButton button; };
    static const MouseEntry buttons[] = {
        {"LeftButton", Qt::LeftButton}, {"RightButton", Qt::RightButton},
        {"MiddleButton", Qt::MiddleButton}, {"XButton1", Qt::XButton1}, {"XButton2", Qt::XButton2}
    };
    for (const MouseEntry &button : buttons) {
        if (name == QLatin1String(button.name)) {
            *input = mouseInput(static_cast<int>(button.button));
            return true;
        }
    }
    if (!name.startsWith(QLatin1String("Key_"))) return false;
    const QByteArray latin = name.toLatin1();
    bool ok = false;
    const int key = QMetaEnum::fromType<Qt::Key>().keyToValue(latin.constData(), &ok);
    // F1 is reserved for VenMirror's keymap overlay.
    if (!ok || key <= 0 || key == Qt::Key_unknown || key == Qt::Key_F1) return false;
    *input = key;
    return true;
}

// Validate completely before replacing the currently active layout. Format:
// {"version":1,"bindings":{"A":["Key_J"],"LX-":["Key_A"]}}
// An empty array leaves a control unbound; every other value must be an array.
inline bool parseLayout(const QByteArray &json, std::vector<Binding> *output, QString *error)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error) *error = QStringLiteral("Invalid JSON layout");
        return false;
    }
    const QJsonObject root = document.object();
    if (root.value(QStringLiteral("version")) != QJsonValue(1)
        || !root.value(QStringLiteral("bindings")).isObject()) {
        if (error) *error = QStringLiteral("Expected layout version 1 and a bindings object");
        return false;
    }
    const QJsonObject bindings = root.value(QStringLiteral("bindings")).toObject();
    std::vector<Binding> parsed;
    for (auto it = bindings.constBegin(); it != bindings.constEnd(); ++it) {
        Control control;
        if (!controlForName(it.key(), &control) || !it.value().isArray()) {
            if (error) *error = QStringLiteral("Invalid control or binding list: %1").arg(it.key());
            return false;
        }
        const QJsonArray values = it.value().toArray();
        for (const QJsonValue &value : values) {
            int inputId = 0;
            if (!value.isString() || !parseInput(value.toString(), &inputId)) {
                if (error) *error = QStringLiteral("Invalid input for %1").arg(it.key());
                return false;
            }
            parsed.push_back(Binding{inputId, control});
        }
    }
    *output = parsed;
    if (error) error->clear();
    return true;
}

inline void applyLayout(State *state, const std::vector<Binding> &bindings)
{
    state->clearBindings();
    for (const Binding &binding : bindings) state->bind(binding.input, binding.control);
}
} // namespace gamepad
#endif
