#include "TerminalWidget.h"
#include "core/Connection.h"
#include "platform/ConPty.h"

#include <QApplication>
#include <QClipboard>
#include <QFontDatabase>
#include <QKeyEvent>
#include <QPainter>
#include <QStringDecoder>
#include <QVBoxLayout>
#include <vterm.h>
#include <deque>
#include <mutex>
#include <vector>

namespace {
// The SSH worker and ConPTY reader may outlive the view. Schedule at most
// one GUI delivery at a time and apply backpressure to both producers.
struct Inbox {
    std::mutex mutex;
    WindowsTerminal *view = nullptr;
    QByteArray bytes;
};

class TerminalOutput final : public SessionOutput {
public:
    explicit TerminalOutput(std::shared_ptr<Inbox> inbox) : queue(std::move(inbox)) {}
    qsizetype writeSome(QByteArrayView bytes) override;
private:
    std::shared_ptr<Inbox> queue;
};

VTermKey specialKey(int key)
{
    switch (key) {
    case Qt::Key_Return: case Qt::Key_Enter: return VTERM_KEY_ENTER;
    case Qt::Key_Tab: case Qt::Key_Backtab: return VTERM_KEY_TAB;
    case Qt::Key_Backspace: return VTERM_KEY_BACKSPACE;
    case Qt::Key_Escape: return VTERM_KEY_ESCAPE;
    case Qt::Key_Up: return VTERM_KEY_UP;
    case Qt::Key_Down: return VTERM_KEY_DOWN;
    case Qt::Key_Left: return VTERM_KEY_LEFT;
    case Qt::Key_Right: return VTERM_KEY_RIGHT;
    case Qt::Key_Insert: return VTERM_KEY_INS;
    case Qt::Key_Delete: return VTERM_KEY_DEL;
    case Qt::Key_Home: return VTERM_KEY_HOME;
    case Qt::Key_End: return VTERM_KEY_END;
    case Qt::Key_PageUp: return VTERM_KEY_PAGEUP;
    case Qt::Key_PageDown: return VTERM_KEY_PAGEDOWN;
    default:
        if (key >= Qt::Key_F1 && key <= Qt::Key_F35)
            return VTermKey(VTERM_KEY_FUNCTION(key - Qt::Key_F1 + 1));
        return VTERM_KEY_NONE;
    }
}

QString glyph(const VTermScreenCell &cell)
{
    if (cell.chars[0] == UINT32_MAX) return {};
    QString result;
    for (auto c : cell.chars) {
        if (!c) break;
        result.append(QChar::fromUcs4(c));
    }
    return result.isEmpty() ? QStringLiteral(" ") : result;
}
}

class WindowsTerminal final : public QWidget {
public:
    explicit WindowsTerminal(TerminalWidget *parent, const Connection &profile)
        : QWidget(parent), owner(parent),
          limit(profile.unlimitedScrollback ? -1 : qMax(0, profile.scrollbackLines))
    {
        inbox->view = this;
        setFocusPolicy(Qt::StrongFocus);
        auto face = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        if (!profile.fontFamily.isEmpty()) face.setFamily(profile.fontFamily);
        face.setPointSize(qMax(1, profile.fontSize));
        setFont(face);
        cellWidth = qMax(1, fontMetrics().horizontalAdvance('M'));
        cellHeight = qMax(1, fontMetrics().height());

        vterm_set_utf8(vt, 1);
        vterm_screen_enable_altscreen(screen, 1);
        vterm_output_set_callback(vt, [](const char *bytes, size_t n, void *user) {
            static_cast<WindowsTerminal *>(user)->send(QByteArray(bytes, n));
        }, this);
        callbacks.settermprop = [](VTermProp prop, VTermValue *value, void *user) {
            auto &view = *static_cast<WindowsTerminal *>(user);
            if (prop == VTERM_PROP_TITLE) {
                const auto part = value->string;
                if (part.initial) view.titleBytes.clear();
                view.titleBytes.append(part.str, qMin<qsizetype>(part.len, 4096 - view.titleBytes.size()));
                if (part.final) {
                    view.caption = QString::fromUtf8(view.titleBytes);
                    emit view.owner->titleChanged();
                }
            } else if (prop == VTERM_PROP_CURSORVISIBLE) {
                view.cursorVisible = value->boolean;
            } else if (prop == VTERM_PROP_ALTSCREEN) {
                view.alternate = value->boolean;
                view.offset = 0;
            }
            return 1;
        };
        callbacks.sb_pushline = [](int cols, const VTermScreenCell *cells, void *user) {
            auto &view = *static_cast<WindowsTerminal *>(user);
            if (!view.limit || view.alternate) return 0;
            view.history.emplace_back(cells, cells + cols);
            if (view.limit > 0 && int(view.history.size()) > view.limit)
                view.history.pop_front();
            if (view.offset) view.offset = qMin(view.offset + 1, int(view.history.size()));
            return 1;
        };
        callbacks.sb_clear = [](void *user) {
            auto &view = *static_cast<WindowsTerminal *>(user);
            view.history.clear();
            view.offset = 0;
            return 1;
        };
        vterm_screen_set_callbacks(screen, &callbacks, this);
        vterm_screen_reset(screen, 1);
        const bool light = profile.colorScheme == "Light";
        background = light ? Qt::white : Qt::black;
        VTermColor fg, bg;
        const int ink = light ? 20 : 220;
        vterm_color_rgb(&fg, ink, ink, ink);
        vterm_color_rgb(&bg, background.red(), background.green(), background.blue());
        vterm_screen_set_default_colors(screen, &fg, &bg);
        connect(&pty, &ConPty::finished, this, [this] {
            drain();
            emit owner->finished();
        });
    }

    ~WindowsTerminal() override
    {
        {
            std::lock_guard lock(inbox->mutex);
            inbox->view = nullptr;
        }
        vterm_free(vt);
    }

    void drain()
    {
        QByteArray bytes;
        {
            std::lock_guard lock(inbox->mutex);
            bytes.swap(inbox->bytes);
        }
        if (bytes.isEmpty()) return;
        vterm_input_write(vt, bytes.constData(), bytes.size());
        vterm_screen_flush_damage(screen);
        update();
        emit owner->receivedData(decoder(bytes));
    }

    void send(const QByteArray &bytes)
    {
        if (external) pty.send(bytes);
        else emit owner->input(bytes);
    }

    std::shared_ptr<Inbox> inbox = std::make_shared<Inbox>();
    QString caption;
    QSize grid{80, 24};
    ConPty pty;
    bool external = false;

private:
    TerminalWidget *owner;
    int limit, cellWidth, cellHeight;
    VTerm *vt = vterm_new(grid.height(), grid.width());
    VTermScreen *screen = vterm_obtain_screen(vt);
    VTermScreenCallbacks callbacks{};
    QStringDecoder decoder{QStringDecoder::Utf8};
    QByteArray titleBytes;
    QColor background;
    std::deque<std::vector<VTermScreenCell>> history;
    int offset = 0, anchor = -1, end = -1;
    bool cursorVisible = true, alternate = false;

    void resizeEvent(QResizeEvent *) override
    {
        const QSize next(qBound(2, width() / cellWidth, 1000),
                         qBound(1, height() / cellHeight, 500));
        if (next == grid) return;
        anchor = end = -1;
        grid = next;
        vterm_set_size(vt, grid.height(), grid.width());
        pty.resize(grid);
    }

    VTermScreenCell at(int row, int col) const
    {
        VTermScreenCell cell{};
        if (row < offset) {
            const auto &line = history[history.size() - offset + row];
            if (col < int(line.size())) cell = line[col];
        } else {
            vterm_screen_get_cell(screen, {row - offset, col}, &cell);
        }
        return cell;
    }

    QColor rgb(VTermColor color) const
    {
        vterm_screen_convert_color_to_rgb(screen, &color);
        return QColor(color.rgb.red, color.rgb.green, color.rgb.blue);
    }

    void paintEvent(QPaintEvent *event) override
    {
        QPainter painter(this);
        painter.fillRect(event->rect(), background);
        VTermPos cursor{};
        vterm_state_get_cursorpos(vterm_obtain_state(vt), &cursor);
        for (int row = 0; row < grid.height(); ++row) {
            for (int col = 0; col < grid.width(); ++col) {
                auto cell = at(row, col);
                if (!cell.width || cell.chars[0] == UINT32_MAX) continue;
                auto fg = rgb(cell.fg), bg = rgb(cell.bg);
                const int index = row * grid.width() + col;
                if (cell.attrs.reverse) std::swap(fg, bg);
                if (index >= qMin(anchor, end) && index <= qMax(anchor, end))
                    bg = palette().highlight().color();
                if (cursorVisible && row == cursor.row + offset && col == cursor.col)
                    std::swap(fg, bg);
                QRect rect(col * cellWidth, row * cellHeight, cell.width * cellWidth, cellHeight);
                if (bg != background) painter.fillRect(rect, bg);
                if (cell.attrs.conceal) continue;
                if (!cell.chars[0] && !cell.attrs.underline) continue;
                auto face = font();
                face.setBold(cell.attrs.bold);
                face.setItalic(cell.attrs.italic);
                face.setUnderline(cell.attrs.underline);
                face.setStrikeOut(cell.attrs.strike);
                painter.setFont(face);
                painter.setPen(fg);
                painter.drawText(rect, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, glyph(cell));
            }
        }
    }

    int indexAt(QPoint p) const
    {
        return qBound(0, p.y() / cellHeight, grid.height() - 1) * grid.width()
             + qBound(0, p.x() / cellWidth, grid.width() - 1);
    }

    void mousePressEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton) {
            anchor = end = indexAt(e->pos());
            update();
        }
    }

    void mouseMoveEvent(QMouseEvent *e) override
    {
        if (e->buttons() & Qt::LeftButton) {
            end = indexAt(e->pos());
            update();
        }
    }

    void wheelEvent(QWheelEvent *e) override
    {
        if (alternate) return;
        offset = qBound(0, offset + e->angleDelta().y() / 40, int(history.size()));
        anchor = end = -1;
        update();
    }

    void copySelection()
    {
        if (anchor < 0) return;
        QString text;
        for (int i = qMin(anchor, end); i <= qMax(anchor, end); ++i) {
            const int col = i % grid.width();
            if (!col && i != qMin(anchor, end)) text += '\n';
            auto cell = at(i / grid.width(), col);
            if (!cell.attrs.conceal) text += glyph(cell);
        }
        QApplication::clipboard()->setText(text);
    }

    bool focusNextPrevChild(bool) override { return false; }

    void keyPressEvent(QKeyEvent *e) override
    {
        auto mods = e->modifiers();
        if (mods == (Qt::ControlModifier | Qt::ShiftModifier) && e->key() == Qt::Key_C) {
            copySelection();
            return;
        }
        anchor = end = -1;
        offset = 0;
        update();
        if (mods == (Qt::ControlModifier | Qt::ShiftModifier) && e->key() == Qt::Key_V) {
            vterm_keyboard_start_paste(vt);
            send(QApplication::clipboard()->text().replace("\r\n", "\n").replace('\n', '\r').toUtf8());
            vterm_keyboard_end_paste(vt);
            return;
        }
        int flags = (mods & Qt::ControlModifier ? VTERM_MOD_CTRL : 0)
                  | (mods & Qt::AltModifier ? VTERM_MOD_ALT : 0);
        const auto key = specialKey(e->key());
        if (key != VTERM_KEY_NONE) {
            if (mods & Qt::ShiftModifier) flags |= VTERM_MOD_SHIFT;
            vterm_keyboard_key(vt, key, VTermModifier(flags));
        } else if (flags == VTERM_MOD_CTRL && e->key() >= Qt::Key_A && e->key() <= Qt::Key_Z) {
            vterm_keyboard_unichar(vt, 'a' + e->key() - Qt::Key_A, VTERM_MOD_CTRL);
        } else {
            if (flags == (VTERM_MOD_CTRL | VTERM_MOD_ALT)) flags = 0; // AltGr
            for (auto c : e->text().toUcs4())
                vterm_keyboard_unichar(vt, c, VTermModifier(flags));
        }
    }
};

qsizetype TerminalOutput::writeSome(QByteArrayView bytes)
{
    std::lock_guard lock(queue->mutex);
    if (!queue->view) return -1;
    const auto count = qMin(bytes.size(), 256 * 1024 - queue->bytes.size());
    if (count && queue->bytes.isEmpty())
        QMetaObject::invokeMethod(queue->view, &WindowsTerminal::drain, Qt::QueuedConnection);
    queue->bytes.append(bytes.data(), count);
    return count;
}

TerminalWidget::TerminalWidget(const Connection &profile)
    : m_term(new WindowsTerminal(this, profile))
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_term);
    setFocusProxy(m_term);
}

QString TerminalWidget::title() const { return m_term->caption; }
QSize TerminalWidget::gridSize() const { return m_term->grid; }
void TerminalWidget::sendText(const QString &text) { m_term->send(text.toUtf8()); }
QStringList TerminalWidget::availableColorSchemes() { return {"Linux", "Light"}; }

bool TerminalWidget::startProcess(const QString &program, const QStringList &args,
                                  const QStringList &env)
{
    m_term->external = m_term->pty.start(program, args, env, gridSize(), openOutput());
    return m_term->external;
}

std::unique_ptr<SessionOutput> TerminalWidget::openOutput()
{
    return std::make_unique<TerminalOutput>(m_term->inbox);
}
