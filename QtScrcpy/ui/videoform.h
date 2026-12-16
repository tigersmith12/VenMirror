#ifndef VIDEOFORM_H
#define VIDEOFORM_H

#include <QElapsedTimer>
#include <QPointer>
#include <QScopedPointer>
#include <QSet>
#include <QTimer>
#include <QWidget>

#include "../QtScrcpyCore/include/QtScrcpyCore.h"
#include "keymap.h"
#include "../gamepad/gamepadlayout.h"

namespace Ui
{
    class videoForm;
}

class ToolForm;
class FileHandler;
class QYUVOpenGLWidget;
class QLabel;
class QPushButton;
class MetalVideoWidget;
class EditOverlayWidget;
class QShortcut;
class QPainter;
class VideoForm : public QWidget, public qsc::DeviceObserver
{
    Q_OBJECT
public:
    explicit VideoForm(bool framelessWindow = false, bool skin = true, bool showToolBar = true, int decodeMode = 0, QWidget *parent = 0);
    ~VideoForm();

    void staysOnTop(bool top = true);
    void updateShowSize(const QSize &newSize);
    void updateRender(int width, int height, uint8_t* dataY, uint8_t* dataU, uint8_t* dataV, int linesizeY, int linesizeU, int linesizeV);
    void setSerial(const QString& serial);
    QRect getGrabCursorRect();
    const QSize &frameSize();
    void resizeSquare();
    void removeBlackRect();
    void showFPS(bool show);
    void switchFullScreen();
    bool isHost();

    // Editor visual de keymap (VenMirror Fase 2): entra en modo edición
    // sobre el vídeo. filePath es la ruta absoluta del archivo en el
    // directorio de keymaps del usuario; jsonText es su contenido (vacío
    // para empezar un mapa nuevo con la tecla de cambio F).
    void openKeymapEditor(const QString &filePath, const QString &jsonText);
    // Mapa activo en modo normal de juego (el que aplica Dialog con el
    // botón Aplicar o el que acaba de guardar el editor). Lo usa el
    // overlay de F1 (v1.1.0) para mostrar qué hace cada tecla.
    void setActiveKeymapJson(const QString &json, const QString &filePath = QString());
    // VenMirror: suelta de forma sintética las teclas/botones que siguen
    // pulsados (releases por el mismo camino que los eventos reales) para
    // no dejar toques colgados en el teléfono. Lo llama el propio
    // VideoForm (perder foco, abrir editor, cerrar, cambiar de mapa) y
    // Dialog antes de Aplicar / cerrar servidores.
    void releaseHeldInputs();
    void editGamepadLayout();
    void editPresetTips();
    // ¿Está visible el overlay del mapa (tecla F1 mantenida)?
    bool isKeymapOverlayVisible() const { return m_showKeymapOverlay; }
    // ¿Está abierto el editor visual de keymap?
    bool isEditingKeymap() const { return m_editing; }
    // Dibuja la paleta y los nodos del editor; lo usa el overlay
    // transparente que flota sobre el vídeo (ver EditOverlayWidget).
    void paintEditOverlay(QPainter *painter);
    // Dibuja el overlay del mapa activo (F1 mantenida, v1.1.0): panel
    // con la lista de teclas y las etiquetas sobre cada control.
    void paintKeymapOverlay(QPainter *painter);

signals:
    // VenMirror v1.1.0: el editor guardó el mapa con un nombre NUEVO.
    // Dialog refresca la lista de mapas y selecciona ese archivo.
    void keymapSaved(const QString &fileName);

private:
    void onFrame(int width, int height, uint8_t* dataY, uint8_t* dataU, uint8_t* dataV,
                 int linesizeY, int linesizeU, int linesizeV) override;
    // VideoToolbox Metal 路径帧回调（仅 macOS arm64）
    void onFrameMetal(void* cvPixelBuffer, int width, int height) override;
    void updateFPS(quint32 fps) override;
    void onVideoSessionChanged(const QSize &size, bool clientResized) override;
    void grabCursor(bool grab) override;

    void updateStyleSheet(bool vertical);
    QMargins getMargins(bool vertical);
    void initUI();
    void startVirtualGamepad();
    void stopVirtualGamepad();
    void resetVirtualGamepad();
    void sendVirtualGamepadReport(bool force = false);
    bool routeGamepadInput(int input, bool pressed);
    Qt::MouseButtons gamepadForwardedButtons(Qt::MouseButtons buttons) const;
    void importGamepadLayout();
    bool saveGamepadLayout(const QByteArray &json, QString *error);


    void showToolForm(bool show = true);
    void moveCenter();
    void installShortcut();
    QRect getScreenRect();
    // 窗口越界回收：显示器插拔后，若窗口落在任何屏幕的可用区域之外，
    // 将其移回主屏居中，避免成为看不见的"幽灵窗口"。
    void ensureOnScreen();
    // 是否与任一屏幕的可用区域有交集（含边界相交判定）
    bool isRectOnAnyScreen(const QRect &rect) const;

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    // Captura de teclas del diálogo de teclas del joystick (v1.1.0).
    bool eventFilter(QObject *watched, QEvent *event) override;
    // VenMirror: al perder el foco (Alt-Tab, otra ventana) se sueltan las
    // teclas/botones que quedaron pulsados para no dejar toques colgados
    // en el teléfono (pointer DOWN sin UP).
    bool event(QEvent *event) override;

    void paintEvent(QPaintEvent *) override;
    void showEvent(QShowEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    // 获取当前视频渲染 widget（OpenGL 或 Metal 容器）
    QWidget* videoWidget() const;
    // 是否使用 Metal 渲染路径
    bool isMetalMode() const;

    // Editor visual de keymap (VenMirror Fase 2)
    enum class EditTool { None, Click, SteerWheel, Aim, Drag };
    struct EditPaletteButton { QString id; QString text; QRect rect; };

    void exitKeymapEdit();
    bool saveKeymapEdit();
    // VenMirror v1.1.0: escribe el JSON validado en esa ruta y lo aplica
    // en vivo (el trabajo real de saveKeymapEdit, sin preguntar nombre).
    bool writeKeymapEditFile(const QString &path);
    // VenMirror v1.1.0: limpia un nombre de archivo (solo letras,
    // dígitos, guion, guion bajo y punto; sin rutas) y fuerza la
    // extensión .json. Devuelve vacío si no queda un nombre válido.
    QString sanitizeKeymapFileName(const QString &name) const;
    void setEditHint(const QString &hint);
    QString editDefaultHint() const;
    void updateEditOverlay();
    // Rectángulo del vídeo tal como se ve, en coordenadas de VideoForm
    // (con letterbox: el mayor rectángulo con el aspecto del frame que
    // cabe dentro del widget de vídeo, centrado).
    QRect editVideoRect() const;
    // Lo mismo en coordenadas locales del widget de vídeo (= del overlay).
    QRect editVideoRectLocal() const;
    QPointF widgetToRel(const QPoint &p) const;
    QPoint relToWidget(const QPointF &rel) const;
    QPointF editLocalToRel(const QPoint &p, const QRect &videoRect) const;
    QPoint editRelToLocal(const QPointF &rel, const QRect &videoRect) const;
    QRect editPaletteBarRect(const QRect &videoRect) const;
    QRect editHintRect(const QRect &videoRect) const;
    QVector<EditPaletteButton> editPaletteButtons(const QRect &videoRect) const;
    QString editPaletteHit(const QPoint &localPos) const;
    QPointF editNodeAnchor(const KeyMap::KeyMapNode &node) const;
    QPointF editDragEndPos(const KeyMap::KeyMapNode &node, int index) const;
    QPoint editClampDisplayPoint(const QPointF &rel, const QRect &videoRect, int radius) const;
    QPoint editNodeDisplayCenter(const KeyMap::KeyMapNode &node, const QRect &videoRect, int radius) const;
    int editHitTestNode(const QPoint &localPos, bool *hitEndHandle) const;
    QString editKeyLabel(KeyMap::ActionType type, int key) const;
    QString editNodeKeyLabel(const KeyMap::KeyMapNode &node) const;
    // Etiqueta de la tecla de cambio de modo (p. ej. "F" o "Clic izq.").
    QString editSwitchKeyLabel() const;
    // Nodo de cámara por defecto (valores del mapa de MHO de Winel).
    KeyMap::KeyMapNode editDefaultMouseMoveNode() const;
    // ¿Esa tecla/botón ya la usa algún control del mapa?
    bool editKeyUsedByNode(KeyMap::ActionType type, int key) const;
    // VenMirror v1.1.0: ¿la usa algún control DISTINTO del de ese índice?
    // (Reasignar a un control su misma tecla no es duplicado.)
    bool editKeyUsedByOtherNode(int skipIndex, KeyMap::ActionType type, int key) const;
    // VenMirror v1.1.0: ¿esa tecla del mapa coincide con la tecla de
    // algún nodo? (lo usa editKeyUsedByNode / editKeyUsedByOtherNode).
    bool editNodeUsesKey(const KeyMap::KeyMapNode &node, KeyMap::ActionType type, int key) const;
    // VenMirror v1.1.0: teclas que el editor nunca asigna: F1 (ver el
    // mapa, punto 3) y la tecla de cambio de modo del mapa actual.
    bool editIsReservedKey(int key) const;
    // VenMirror v1.1.0: abre el diálogo para cambiar las 4 teclas de un
    // joystick (doble clic sobre él).
    void editOpenSteerWheelKeysDialog(int index);
    // VenMirror v1.1.0: descripción de un nodo para la lista del overlay
    // de F1: su comment si lo tiene, si no tipo + posición.
    QString editNodeDescription(const KeyMap::KeyMapNode &node) const;
    // VenMirror v1.1.0: etiqueta con las teclas de un nodo para la lista
    // del overlay (el joystick muestra sus 4 teclas, no solo "Joystick").
    QString editNodeListLabel(const KeyMap::KeyMapNode &node) const;
    // VenMirror v1.1.0: coloca/muestra el overlay transparente para el
    // mapa activo (F1); esconderlo cuando se suelta F1.
    void updateKeymapOverlay();
    // Activa o desactiva la cámara por ratón (mouseMoveMap).
    void editToggleMouseMoveMap();
    bool editNodeHasKey(const KeyMap::KeyMapNode &node) const;
    void editDrawNode(QPainter *p, const KeyMap::KeyMapNode &node, int index, const QRect &videoRect) const;
    void editDrawMarkerLabel(QPainter *p, const QPoint &center, const QString &label) const;
    void editPlaceNode(const QPointF &rel);
    void editDuplicateNode(int index);
    void editCommitDragEnd(int index, const QPointF &endPos);
    void editClearNodeKeys(KeyMap::KeyMapNode &node) const;
    QPointF editOffsetPos(const QPointF &pos, const QPointF &delta) const;
    bool editHandleMousePress(QMouseEvent *event);
    bool editHandleMouseMove(QMouseEvent *event);
    bool editHandleMouseRelease(QMouseEvent *event);
    void editHandleKeyPress(QKeyEvent *event);
    bool isEditModifierKey(int key) const;

    // ui
    Ui::videoForm *ui;
    QPointer<ToolForm> m_toolForm;
    QPointer<QWidget> m_loadingWidget;
    QPointer<QYUVOpenGLWidget> m_videoWidget;

    // Metal 渲染路径（仅 macOS arm64）
    QPointer<MetalVideoWidget> m_metalWidget;

    QPointer<QLabel> m_fpsLabel;

    //inside member
    QSize m_frameSize;
    QSize m_normalSize;
    QPoint m_dragPosition;
    float m_widthHeightRatio = 0.5f;
    bool m_skin = true;
    QPoint m_fullScreenBeforePos;
    QString m_serial;
    int m_decodeMode = 0;
    bool m_metalFirstFrame = true;  // Metal 首次帧标记
    bool m_flexDisplay = false;
    bool m_preventAutoResize = false;
    QTimer m_flexResizeTimer;
    QSize m_pendingDisplaySize;

    gamepad::State m_gamepadState;
    QSet<int> m_gamepadCaptured;
    QTimer m_gamepadTimer;
    QElapsedTimer m_gamepadClock;
    QByteArray m_lastGamepadReport;
    bool m_gamepadOpen = false;
    bool m_gamepadClosing = false;
    unsigned int m_gamepadGeneration = 0;

    //Whether to display the toolbar when connecting a device.
    bool show_toolbar = true;

    // Editor visual de keymap (VenMirror Fase 2). m_editKeyMap es un
    // puntero y no un miembro por valor porque KeyMap::loadKeyMap
    // acumula nodos en vez de limpiarlos: cada apertura del editor
    // necesita un KeyMap nuevo. Sin padre: lo posee el QScopedPointer.
    QScopedPointer<KeyMap> m_editKeyMap;
    QString m_editFilePath;
    bool m_editing = false;
    int m_editSelected = -1;
    bool m_editWasCustom = false;
    bool m_editHadDevice = false;
    EditTool m_editTool = EditTool::None;
    int m_editAwaitingKey = -1;
    // Fase 3: esperando la próxima tecla/botón como tecla de cambio de modo.
    bool m_editAwaitingSwitchKey = false;
    bool m_editDragging = false;
    bool m_editDragEndHandle = false;
    QPoint m_editDragLast;
    QPointF m_editDragEndPending;
    bool m_editDragEndPendingValid = false;
    QString m_editHint;
    QPointer<EditOverlayWidget> m_editOverlay;
    // VenMirror: posición de la paleta (fracción del vídeo; (-1,-1) =
    // arriba como siempre) y estado del arrastre de la barra.
    QPointF m_editPaletteOffset = QPointF(-1.0, -1.0);
    bool m_editPaletteDragging = false;
    QPoint m_editPaletteDragLast;
    // VenMirror v1.1.0: overlay del mapa activo (F1 mantenida en modo
    // normal) y el mapa que muestra (copia del JSON activo, no el del
    // editor). m_overlayKeyMap se reconstruye en setActiveKeymapJson.
    bool m_showKeymapOverlay = false;
    QString m_activeKeymapJson;
    QString m_activeKeymapFilePath;
    QScopedPointer<KeyMap> m_overlayKeyMap;
    // VenMirror v1.1.0: estado del diálogo de teclas del joystick.
    int m_steerDlgIndex = -1;
    int m_steerCaptureField = -1;
    int m_steerKeys[4] = { Qt::Key_W, Qt::Key_S, Qt::Key_A, Qt::Key_D };
    QPointer<QPushButton> m_steerButtons[4];
    QPointer<QLabel> m_steerStatus;
    // Atajo Ctrl+S (cambiar app): se desactiva en edición para que no
    // dispare al mismo tiempo que Ctrl+S = guardar mapa.
    QPointer<QShortcut> m_shortcutAppSwitch;
    // VenMirror: entradas reenviadas al dispositivo que aún no se han
    // soltado (claves de teclado Qt y botones del ratón) y la última
    // posición del ratón en coordenadas locales del widget de vídeo
    // (se usa para construir el release sintético).
    QSet<int> m_heldKeys;
    Qt::MouseButtons m_heldButtons = Qt::NoButton;
    QPointF m_heldMousePos;
};

// Overlay transparente sobre el vídeo que dibuja el editor de keymap.
// No recibe eventos de ratón (WA_TransparentForMouseEvents): los clics
// siguen llegando a VideoForm. Es hijo del widget de vídeo, así que
// sigue su geometría; VideoForm lo recoloca en updateEditOverlay().
class EditOverlayWidget : public QWidget
{
    Q_OBJECT
public:
    explicit EditOverlayWidget(VideoForm *form, QWidget *parent = nullptr);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    VideoForm *m_form;
};

#endif // VIDEOFORM_H
