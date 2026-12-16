#ifndef VENMIRROR_PRESETTIPS_H
#define VENMIRROR_PRESETTIPS_H

#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QString>

namespace gamepad {
// Apply only the edited tip fields; preserve bindings and unknown metadata.
inline QJsonObject withPresetTips(QJsonObject root, const QMap<int, QString> &touchTips,
                                 const QMap<QString, QString> &controllerTips)
{
    QJsonArray nodes = root.value(QStringLiteral("keyMapNodes")).toArray();
    for (auto it = touchTips.constBegin(); it != touchTips.constEnd(); ++it) {
        if (it.key() < 0 || it.key() >= nodes.size() || !nodes.at(it.key()).isObject()) continue;
        QJsonObject node = nodes.at(it.key()).toObject();
        if (it.value().isEmpty()) node.remove(QStringLiteral("comment"));
        else node.insert(QStringLiteral("comment"), it.value());
        nodes.replace(it.key(), node);
    }
    if (root.value(QStringLiteral("keyMapNodes")).isArray()) root.insert(QStringLiteral("keyMapNodes"), nodes);
    if (root.value(QStringLiteral("virtualGamepad")).isObject()) {
        QJsonObject controller = root.value(QStringLiteral("virtualGamepad")).toObject();
        QJsonObject tips = controller.value(QStringLiteral("tips")).toObject();
        for (auto it = controllerTips.constBegin(); it != controllerTips.constEnd(); ++it) {
            if (it.value().isEmpty()) tips.remove(it.key());
            else tips.insert(it.key(), it.value());
        }
        if (tips.isEmpty()) controller.remove(QStringLiteral("tips"));
        else controller.insert(QStringLiteral("tips"), tips);
        root.insert(QStringLiteral("virtualGamepad"), controller);
    }
    return root;
}
} // namespace gamepad
#endif
