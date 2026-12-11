#include "desktop/globalshortcut.h"
#include <QGuiApplication>
#include <QSocketNotifier>
#include <QTimer>
#include <X11/keysym.h>
#include <cstdlib>
#include <memory>

namespace sf {
namespace {
template <class T> using Reply = std::unique_ptr<T, decltype(&std::free)>;
xcb_keysym_t keysym(int chord) {
    const int key = chord & ~int(Qt::KeyboardModifierMask);
    if (key >= Qt::Key_A && key <= Qt::Key_Z)
        return XK_a + key - Qt::Key_A;
    if (key >= Qt::Key_0 && key <= Qt::Key_9)
        return XK_0 + key - Qt::Key_0;
    if (key >= Qt::Key_F1 && key <= Qt::Key_F12)
        return XK_F1 + key - Qt::Key_F1;
    return key == Qt::Key_Space ? XK_space : XCB_NO_SYMBOL;
}
} // namespace
GlobalShortcut::GlobalShortcut(QObject *parent) : QObject(parent) {
    const auto session = qgetenv("XDG_SESSION_TYPE").toLower();
    if (QGuiApplication::platformName() != "xcb" || session == "wayland" ||
        (session.isEmpty() && !qgetenv("WAYLAND_DISPLAY").isEmpty()))
        return;
    connection_ = xcb_connect(nullptr, nullptr);
    if (xcb_connection_has_error(connection_))
        return;
    symbols_ = xcb_key_symbols_alloc(connection_);
    if (!symbols_)
        return;
    auto *events =
        new QSocketNotifier(xcb_get_file_descriptor(connection_), QSocketNotifier::Read, this);
    connect(events, &QSocketNotifier::activated, this, [this, events] {
        drain();
        if (xcb_connection_has_error(connection_)) {
            events->setEnabled(false);
            emit mappingChanged();
        }
    });
}
GlobalShortcut::~GlobalShortcut() {
    if (symbols_)
        xcb_key_symbols_free(symbols_);
    if (connection_)
        xcb_disconnect(connection_);
}
bool GlobalShortcut::supported(const QKeySequence &sequence) {
    if (sequence.isEmpty())
        return true;
    const auto mods = sequence[0] & int(Qt::KeyboardModifierMask);
    return sequence.count() == 1 && keysym(sequence[0]) && (mods & (Qt::CTRL | Qt::ALT | Qt::META)) &&
           !(mods & ~int(Qt::CTRL | Qt::ALT | Qt::META | Qt::SHIFT));
}
void GlobalShortcut::release(const QVector<Grab> &grabs) {
    for (const auto &g : grabs)
        xcb_ungrab_key(connection_, g.code, g.root, g.mods);
    if (!grabs.isEmpty())
        xcb_flush(connection_);
}
QString GlobalShortcut::bind(const QKeySequence &seq) {
    if (!supported(seq))
        return "请选择 Win、Ctrl 或 Alt 搭配空格、字母、数字或 F1–F12，可附加 Shift。";
    if (seq.isEmpty()) {
        release(active_);
        active_.clear();
        return {};
    }
    if (!symbols_ || xcb_connection_has_error(connection_))
        return "当前会话无法直接注册全局快捷键。可在桌面自定义快捷键中绑定 slothfind --show。";
    Reply<xcb_get_modifier_mapping_reply_t> map(
        xcb_get_modifier_mapping_reply(connection_, xcb_get_modifier_mapping(connection_), nullptr),
        &std::free);
    if (!map)
        return "无法读取桌面的修饰键映射。";
    const auto *codes = xcb_get_modifier_mapping_keycodes(map.get());
    quint16 super = 0, alt = 0, locks = XCB_MOD_MASK_LOCK;
    for (int group = 0; group < 8; ++group) {
        for (int i = 0; i < map->keycodes_per_modifier; ++i) {
            const auto key = codes[group * map->keycodes_per_modifier + i];
            if (!key)
                continue;
            const auto sym = xcb_key_symbols_get_keysym(symbols_, key, 0);
            const quint16 bit = 1u << group;
            if (!super && (sym == XK_Super_L || sym == XK_Super_R))
                super = bit;
            if (!alt && (sym == XK_Alt_L || sym == XK_Alt_R))
                alt = bit;
            if (sym == XK_Num_Lock || sym == XK_Scroll_Lock || sym == XK_Caps_Lock)
                locks |= bit;
        }
    }
    const int chord = seq[0];
    if (((chord & Qt::META) && !super) || ((chord & Qt::ALT) && !alt))
        return "当前键盘布局缺少该修饰键。";
    quint16 mods = 0;
    if (chord & Qt::META)
        mods |= super;
    if (chord & Qt::ALT)
        mods |= alt;
    if (chord & Qt::CTRL)
        mods |= XCB_MOD_MASK_CONTROL;
    if (chord & Qt::SHIFT)
        mods |= XCB_MOD_MASK_SHIFT;
    locks &= ~mods;
    Reply<xcb_keycode_t> keys(xcb_key_symbols_get_keycode(symbols_, keysym(chord)), &std::free);
    if (!keys || !*keys)
        return "当前键盘布局找不到所选按键。";
    QVector<Grab> wanted, added;
    for (auto root = xcb_setup_roots_iterator(xcb_get_setup(connection_)); root.rem;
         xcb_screen_next(&root)) {
        for (auto k = keys.get(); *k; ++k) {
            for (int mask = 0; mask < 256; ++mask) {
                if (mask & ~locks)
                    continue;
                const Grab g{root.data->root, *k, quint16(mods | mask)};
                wanted.append(g);
                if (active_.contains(g))
                    continue;
                auto cookie = xcb_grab_key_checked(connection_, 0, g.root, g.mods, g.code,
                                                   XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
                Reply<xcb_generic_error_t> error(xcb_request_check(connection_, cookie), &std::free);
                if (error) {
                    release(added);
                    return error->error_code == XCB_ACCESS
                               ? "此组合已被桌面、输入法或其他程序占用。可换一个组合，或在桌面快捷键中"
                                 "绑定 slothfind --show。"
                               : "桌面拒绝注册此快捷键。";
                }
                added.append(g);
            }
        }
    }
    QVector<Grab> removed;
    for (const auto &g : active_)
        if (!wanted.contains(g))
            removed.append(g);
    release(removed);
    active_ = std::move(wanted);
    QTimer::singleShot(0, this, &GlobalShortcut::drain);
    return {};
}
void GlobalShortcut::drain() {
    while (auto *raw = xcb_poll_for_event(connection_)) {
        Reply<xcb_generic_event_t> event(raw, &std::free);
        const auto type = raw->response_type & 0x7f;
        if (type == XCB_MAPPING_NOTIFY) {
            auto *m = reinterpret_cast<xcb_mapping_notify_event_t *>(raw);
            if (m->request != XCB_MAPPING_POINTER) {
                release(active_);
                active_.clear();
                xcb_refresh_keyboard_mapping(symbols_, m);
                emit mappingChanged();
            }
        } else if (type == XCB_KEY_PRESS) {
            auto *key = reinterpret_cast<xcb_key_press_event_t *>(raw);
            if (active_.contains({key->root, key->detail, quint16(key->state & 0xff)}))
                emit activated(key->time);
        }
    }
}
void GlobalShortcut::requestFocus(quint32 window, quint32 timestamp) {
    if (!connection_ || !timestamp)
        return;
    const char name[] = "_NET_ACTIVE_WINDOW";
    Reply<xcb_intern_atom_reply_t> atom(
        xcb_intern_atom_reply(connection_, xcb_intern_atom(connection_, 0, sizeof(name) - 1, name),
                              nullptr),
        &std::free);
    Reply<xcb_get_geometry_reply_t> geo(
        xcb_get_geometry_reply(connection_, xcb_get_geometry(connection_, window), nullptr),
        &std::free);
    if (!atom || !geo)
        return;
    xcb_client_message_event_t e{};
    e.response_type = XCB_CLIENT_MESSAGE;
    e.window = window;
    e.type = atom->atom;
    e.format = 32;
    e.data.data32[0] = 2; // Explicit user action, with the timestamp from the global key press.
    e.data.data32[1] = timestamp;
    xcb_send_event(connection_, 0, geo->root,
                   XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY,
                   reinterpret_cast<const char *>(&e));
    xcb_flush(connection_);
}
} // namespace sf
