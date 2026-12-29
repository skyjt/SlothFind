#include "ui/windowbar.h"
#include <QApplication>
#include <QCursor>
#include <QHBoxLayout>
#include <QLabel>
#include <QMainWindow>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPainter>
#include <QToolButton>
#include <QWindow>
#include <xcb/xcb.h>
#include <algorithm>
#include <cstdlib>
#include <memory>

namespace sf {
namespace {
// _NET_WM_MOVERESIZE directions, clockwise from the top left.
enum Direction { TopLeft, Top, TopRight, Right, BottomRight, Bottom, BottomLeft, Left, Move };

template <class T> using Reply = std::unique_ptr<T, decltype(&std::free)>;

// Qt 5.11 has no public startSystemMove/Resize API. Use the WM's own drag
// loop for snapping, work areas and multi-monitor coordinates.
class WindowManager {
  public:
    WindowManager() {
        const auto platform = QGuiApplication::platformName();
        if ((platform != "xcb" && platform != "dxcb") ||
            qEnvironmentVariableIntValue("SLOTHFIND_NATIVE_TITLEBAR") ||
            qgetenv("XDG_SESSION_TYPE").toLower() == "wayland")
            return;
        int screen = 0;
        connection_.reset(xcb_connect(nullptr, &screen));
        if (xcb_connection_has_error(connection_.get()))
            return;
        auto roots = xcb_setup_roots_iterator(xcb_get_setup(connection_.get()));
        while (screen-- > 0 && roots.rem)
            xcb_screen_next(&roots);
        if (!roots.rem)
            return;
        const auto supported = atom("_NET_SUPPORTED");
        const auto request = atom("_NET_WM_MOVERESIZE");
        if (!supported || !request)
            return;
        const auto cookie = xcb_get_property(connection_.get(), false, roots.data->root, supported,
                                             XCB_ATOM_ATOM, 0, 4096);
        Reply<xcb_get_property_reply_t> reply(
            xcb_get_property_reply(connection_.get(), cookie, nullptr), &std::free);
        if (!reply || reply->type != XCB_ATOM_ATOM || reply->format != 32)
            return;
        const auto *begin = static_cast<xcb_atom_t *>(xcb_get_property_value(reply.get()));
        const auto *end = begin + reply->value_len;
        if (std::find(begin, end, request) != end)
            moveResize_ = request;
    }

    bool supported() const { return moveResize_ != XCB_ATOM_NONE; }

    void start(QWidget *window, Direction direction) const {
        auto *handle = window->windowHandle();
        if (!handle || !supported())
            return;
        // Release the implicit press grab on Qt's connection. QCursor::pos()
        // round-trips on that connection before we use our own XCB client.
        handle->setMouseGrabEnabled(false);
        (void)QCursor::pos();
        auto *c = connection_.get();
        const xcb_window_t id = window->winId();
        Reply<xcb_query_pointer_reply_t> pointer(
            xcb_query_pointer_reply(c, xcb_query_pointer(c, id), nullptr), &std::free);
        if (!pointer || !(pointer->mask & XCB_BUTTON_MASK_1))
            return;
        xcb_client_message_event_t message{};
        message.response_type = XCB_CLIENT_MESSAGE;
        message.format = 32;
        message.window = id;
        message.type = moveResize_;
        message.data.data32[0] = pointer->root_x;
        message.data.data32[1] = pointer->root_y;
        message.data.data32[2] = direction;
        message.data.data32[3] = XCB_BUTTON_INDEX_1;
        message.data.data32[4] = 1; // Application request
        xcb_send_event(c, false, pointer->root,
                       XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY | XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT,
                       reinterpret_cast<const char *>(&message));
        xcb_flush(c);
    }

  private:
    xcb_atom_t atom(const QByteArray &name) const {
        auto *c = connection_.get();
        const auto cookie = xcb_intern_atom(c, true, name.size(), name.constData());
        Reply<xcb_intern_atom_reply_t> reply(xcb_intern_atom_reply(c, cookie, nullptr), &std::free);
        return reply ? reply->atom : XCB_ATOM_NONE;
    }
    std::unique_ptr<xcb_connection_t, decltype(&xcb_disconnect)> connection_{nullptr, &xcb_disconnect};
    xcb_atom_t moveResize_ = XCB_ATOM_NONE;
};

const WindowManager &manager() {
    static const WindowManager wm;
    return wm;
}

void toggleMaximized(QWidget *window) {
    if (window->isMaximized())
        window->showNormal();
    else
        window->showMaximized();
}

class CaptionButton final : public QToolButton {
  public:
    enum Kind { Minimize, Maximize, Close };
    CaptionButton(Kind kind, const char *name) : kind_(kind) {
        setObjectName(name);
        // Extend the click target all the way to the edge when maximized.
        setFixedWidth(36);
        setMinimumHeight(35);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
        setAutoRaise(true);
        setFocusPolicy(Qt::NoFocus);
        refresh();
    }

    void refresh() {
        const QString label = kind_ == Close ? "关闭" : kind_ == Minimize ? "最小化" :
                              window()->isMaximized() ? "还原" : "最大化";
        setAccessibleName(label);
        setToolTip(label);
        update();
    }

  protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const bool hover = underMouse() || isDown();
        const bool close = kind_ == Close && hover;
        if (hover) {
            p.setPen(Qt::NoPen);
            p.setBrush(close ? QColor(isDown() ? "#ad2536" : "#d52e42") :
                               palette().color(isDown() ? QPalette::Mid : QPalette::Highlight));
            p.drawRoundedRect(rect().adjusted(1, 4, -1, -4), 5, 5);
        }
        p.setPen(QPen(close ? QColor(Qt::white) : palette().color(QPalette::WindowText), 1.25));
        p.setBrush(Qt::NoBrush);
        p.translate(width() / 2.0, height() / 2.0);
        if (kind_ == Minimize) {
            p.drawLine(-5, 0, 5, 0);
        } else if (kind_ == Close) {
            p.drawLine(-4, -4, 4, 4);
            p.drawLine(-4, 4, 4, -4);
        } else if (window()->isMaximized()) {
            p.drawRect(QRectF(-5, -3, 8, 8));
            p.drawPolyline(QPolygonF() << QPointF(-3, -3) << QPointF(-3, -5) << QPointF(5, -5)
                                      << QPointF(5, 3) << QPointF(3, 3));
        } else {
            p.drawRoundedRect(QRectF(-5, -5, 10, 10), 1, 1);
        }
    }
  private:
    Kind kind_;
};

// A hollow widget only receives events on the outer four logical pixels.
// In particular, it does not filter mouse events on the list or its headers.
class ResizeBorder final : public QWidget {
  public:
    explicit ResizeBorder(QWidget *window) : QWidget(window) {
        setObjectName("resizeBorder");
        setMouseTracking(true);
    }

    void sync() {
        auto *w = window();
        if (w->isMaximized() || w->isFullScreen()) {
            hide();
            return;
        }
        setGeometry(w->rect());
        setMask(QRegion(rect()).subtracted(rect().adjusted(4, 4, -4, -4)));
        show();
        raise();
    }

  protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setPen(palette().color(QPalette::Mid));
        p.drawRect(rect().adjusted(0, 0, -1, -1));
    }
    void mouseMoveEvent(QMouseEvent *event) override {
        static const Qt::CursorShape shapes[] = {
            Qt::SizeFDiagCursor, Qt::SizeVerCursor, Qt::SizeBDiagCursor, Qt::SizeHorCursor,
            Qt::SizeFDiagCursor, Qt::SizeVerCursor, Qt::SizeBDiagCursor, Qt::SizeHorCursor};
        setCursor(shapes[edge(event->pos())]);
    }
    void mousePressEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton)
            manager().start(window(), edge(event->pos()));
    }

  private:
    Direction edge(QPoint pos) const {
        const bool left = pos.x() < 10, right = pos.x() >= width() - 10;
        if (pos.y() < 10)
            return left ? TopLeft : right ? TopRight : Top;
        if (pos.y() >= height() - 10)
            return left ? BottomLeft : right ? BottomRight : Bottom;
        return left ? Left : Right;
    }
};

class TitleBar final : public QFrame {
  public:
    TitleBar(QMainWindow *owner, QMenuBar *menus, QToolButton *settings)
        : QFrame(owner), border_(new ResizeBorder(owner)) {
        setObjectName("menuStrip");
        auto *row = new QHBoxLayout(this);
        row->setContentsMargins(12, 0, 0, 0);
        row->setSpacing(0);
        auto *mark = new QLabel;
        mark->setObjectName("brandIcon");
        mark->setPixmap(owner->windowIcon().pixmap(20, 20));
        row->addWidget(mark);
        name_ = new QLabel("SlothFind");
        name_->setObjectName("brandName");
        name_->setContentsMargins(6, 0, 5, 0);
        auto font = name_->font();
        font.setBold(true);
        name_->setFont(font);
        row->addWidget(name_);
        row->addSpacing(7);
        auto *divider = new QFrame;
        divider->setObjectName("menuDivider");
        divider->setFixedSize(1, 14);
        row->addWidget(divider, 0, Qt::AlignVCenter);
        mark->setAttribute(Qt::WA_TransparentForMouseEvents);
        name_->setAttribute(Qt::WA_TransparentForMouseEvents);
        divider->setAttribute(Qt::WA_TransparentForMouseEvents);
        row->addSpacing(6);
        row->addWidget(menus, 0, Qt::AlignVCenter);
        row->addStretch(1);
        row->addSpacing(28);
        row->addWidget(settings);
        row->addSpacing(6);
        auto *minimize = new CaptionButton(CaptionButton::Minimize, "minimizeWindow");
        maximize_ = new CaptionButton(CaptionButton::Maximize, "maximizeWindow");
        auto *close = new CaptionButton(CaptionButton::Close, "closeWindow");
        for (auto *button : {minimize, maximize_, close})
            row->addWidget(button);
        connect(minimize, &QToolButton::clicked, owner, &QWidget::showMinimized);
        connect(maximize_, &QToolButton::clicked, owner, [owner] { toggleMaximized(owner); });
        connect(close, &QToolButton::clicked, owner, &QWidget::close);
        owner->installEventFilter(this);
    }

  protected:
    bool eventFilter(QObject *object, QEvent *event) override {
        if (object == window()) {
            switch (event->type()) {
            case QEvent::WindowStateChange:
            case QEvent::Show:
                maximize_->refresh();
                border_->sync();
                break;
            case QEvent::Resize:
                border_->sync();
                break;
            default:
                break;
            }
        }
        return QFrame::eventFilter(object, event);
    }
    void resizeEvent(QResizeEvent *event) override {
        QFrame::resizeEvent(event);
        // Leave space for dragging even with large fonts or on a narrow display.
        name_->setVisible(width() >= 520 + name_->sizeHint().width());
    }
    void mousePressEvent(QMouseEvent *event) override {
        pressed_ = event->button() == Qt::LeftButton;
        origin_ = event->globalPos();
    }
    void mouseMoveEvent(QMouseEvent *event) override {
        if (pressed_ && (event->buttons() & Qt::LeftButton) &&
            (event->globalPos() - origin_).manhattanLength() >= QApplication::startDragDistance()) {
            pressed_ = false;
            manager().start(window(), Move);
        }
    }
    void mouseReleaseEvent(QMouseEvent *) override { pressed_ = false; }
    void mouseDoubleClickEvent(QMouseEvent *event) override {
        pressed_ = false;
        if (event->button() == Qt::LeftButton)
            toggleMaximized(window());
    }

  private:
    ResizeBorder *border_;
    CaptionButton *maximize_;
    QLabel *name_;
    QPoint origin_;
    bool pressed_ = false;
};
} // namespace

void installWindowBar(QMainWindow *window, QHBoxLayout *searchRow,
                      QMenuBar *menus, QToolButton *settings) {
    menus->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    if (manager().supported()) {
        window->setWindowFlag(Qt::FramelessWindowHint);
        window->setMenuWidget(new TitleBar(window, menus, settings));
    } else {
        // Keep the compositor's title and controls; do not repeat the brand.
        searchRow->setContentsMargins(8, 6, 8, 6);
        searchRow->insertWidget(0, menus, 0, Qt::AlignVCenter);
        searchRow->addWidget(settings, 0, Qt::AlignVCenter);
    }
}
} // namespace sf
