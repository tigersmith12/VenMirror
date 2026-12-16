#ifndef VENMIRROR_GAMEPADPRESET_H
#define VENMIRROR_GAMEPADPRESET_H

#include "gamepadlayout.h"

namespace gamepad {
// Keep the touch keymap as the root object, so older clients can ignore the
// controller extension. An absent extension means no controller bindings.
inline bool presetLayout(const QByteArray &preset, std::vector<Binding> *bindings, QString *error)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(preset, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error) *error = QStringLiteral("Invalid keymap JSON");
        return false;
    }
    const QJsonValue value = document.object().value(QStringLiteral("virtualGamepad"));
    if (value.isUndefined()) {
        bindings->clear();
        if (error) error->clear();
        return true;
    }
    if (!value.isObject()) {
        if (error) *error = QStringLiteral("Invalid controller layout in keymap");
        return false;
    }
    return parseLayout(QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact), bindings, error);
}

inline bool withPresetLayout(const QByteArray &preset, const QByteArray &layout,
                             QByteArray *output, QString *error)
{
    std::vector<Binding> bindings;
    if (!parseLayout(layout, &bindings, error)) return false;
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(preset, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error) *error = QStringLiteral("Invalid keymap JSON");
        return false;
    }
    QJsonObject object = document.object();
    object.insert(QStringLiteral("virtualGamepad"), QJsonDocument::fromJson(layout).object());
    *output = QJsonDocument(object).toJson(QJsonDocument::Indented);
    if (error) error->clear();
    return true;
}
} // namespace gamepad
#endif
