#pragma once
#include <QKeySequence>
#include <QObject>
#include <QVector>
#include <xcb/xcb.h>
#include <xcb/xcb_keysyms.h>

namespace sf {
class GlobalShortcut : public QObject {
    Q_OBJECT
  public:
    explicit GlobalShortcut(QObject *parent = nullptr);
    ~GlobalShortcut() override;
    // On a conflict, any previous working shortcut stays registered.
    QString bind(const QKeySequence &sequence);
    static bool supported(const QKeySequence &sequence);
    void requestFocus(quint32 window, quint32 timestamp);
  signals:
    void activated(quint32 timestamp);
    void mappingChanged();

  private:
    struct Grab {
        xcb_window_t root;
        xcb_keycode_t code;
        quint16 mods;
        bool operator==(const Grab &g) const {
            return root == g.root && code == g.code && mods == g.mods;
        }
    };
    void release(const QVector<Grab> &grabs);
    void drain();
    xcb_connection_t *connection_ = nullptr;
    xcb_key_symbols_t *symbols_ = nullptr;
    QVector<Grab> active_;
};
} // namespace sf
