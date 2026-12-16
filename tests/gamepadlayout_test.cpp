#include "../QtScrcpy/gamepad/gamepadpreset.h"
#include <cassert>
#include <QFile>

int main()
{
    QFile defaultLayout(QStringLiteral("keymap/gamepad/xbox-default.json"));
    assert(defaultLayout.open(QIODevice::ReadOnly));
    std::vector<gamepad::Binding> defaults;
    QString defaultError;
    assert(gamepad::parseLayout(defaultLayout.readAll(), &defaults, &defaultError));
    assert(!defaults.empty());
    std::vector<gamepad::Binding> bindings;
    QString error;
    assert(gamepad::parseLayout(R"({"version":1,"bindings":{"A":["Key_J","LeftButton"],"LX-":["Key_A"]}})", &bindings, &error));
    assert(bindings.size() == 3 && error.isEmpty());
    gamepad::State state;
    gamepad::applyLayout(&state, bindings);
    assert(state.input(Qt::Key_J, true));
    assert(state.report().buttons == 1);
    assert(state.input(gamepad::mouseInput(Qt::LeftButton), true));
    state.input(Qt::Key_J, false);
    assert(state.report().buttons == 1);
    assert(!gamepad::parseLayout(R"({"version":1,"bindings":{"A":["Key_F1"]}})", &bindings, &error));
    assert(bindings.size() == 3 && !error.isEmpty());
    assert(!gamepad::parseLayout(R"({"version":1,"bindings":{"Unknown":[]}})", &bindings, &error));
    assert(!gamepad::parseLayout(R"({"version":2,"bindings":{}})", &bindings, &error));
    assert(!gamepad::parseLayout("{", &bindings, &error));
    const QByteArray touch = R"({"switchKey":"Key_F","keyMapNodes":[],"other":"keep"})";
    const QByteArray layout = R"({"version":1,"bindings":{"A":["Key_J"]}})";
    QByteArray preset;
    assert(gamepad::withPresetLayout(touch, layout, &preset, &error));
    const QJsonObject object = QJsonDocument::fromJson(preset).object();
    assert(object.value("switchKey").toString() == "Key_F");
    assert(object.value("other").toString() == "keep");
    assert(gamepad::presetLayout(preset, &bindings, &error) && bindings.size() == 1);
    assert(gamepad::presetLayout(touch, &bindings, &error) && bindings.empty());
    assert(!gamepad::presetLayout(R"({"virtualGamepad":3})", &bindings, &error));
    const QByteArray layoutWithTips = R"({"version":1,"bindings":{"A":["Key_J"]},"tips":{"A":"Dodge"}})";
    assert(gamepad::withPresetLayout(touch, layoutWithTips, &preset, &error));
    const QJsonObject savedController = QJsonDocument::fromJson(preset).object().value("virtualGamepad").toObject();
    assert(savedController.value("tips").toObject().value("A").toString() == "Dodge");
    assert(gamepad::presetLayout(preset, &bindings, &error) && bindings.size() == 1);
    assert(!gamepad::withPresetLayout(touch, "{}", &preset, &error));
}
