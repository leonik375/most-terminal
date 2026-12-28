#include "TerminalWidget.h"
#include "core/Connection.h"

#include <qtermwidget.h>
#include <QVBoxLayout>
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>

TerminalWidget::TerminalWidget(const Connection &profile)
    : m_term(new QTermWidget(0, this))
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_term);
    setFocusProxy(m_term);
    m_term->setAutoClose(true);
    m_term->setScrollBarPosition(QTermWidget::ScrollBarRight);
    if (!profile.fontFamily.isEmpty())
        m_term->setTerminalFont(QFont(profile.fontFamily, profile.fontSize));
    m_term->setHistorySize(profile.unlimitedScrollback ? -1 : profile.scrollbackLines);
    m_term->setColorScheme(profile.colorScheme.isEmpty() ? "Linux" : profile.colorScheme);
    connect(m_term, &QTermWidget::receivedData, this, &TerminalWidget::receivedData);
    connect(m_term, &QTermWidget::finished, this, &TerminalWidget::finished);
    connect(m_term, &QTermWidget::titleChanged, this, &TerminalWidget::titleChanged);
}

QString TerminalWidget::title() const { return m_term->title(); }
QSize TerminalWidget::gridSize() const { return {m_term->screenColumnsCount(), m_term->screenLinesCount()}; }
void TerminalWidget::sendText(const QString &text) { m_term->sendText(text); }
QStringList TerminalWidget::availableColorSchemes() { return QTermWidget::availableColorSchemes(); }

bool TerminalWidget::startProcess(const QString &program, const QStringList &args,
                                  const QStringList &env)
{
    m_term->setShellProgram(program);
    m_term->setArgs(args);
    m_term->setEnvironment(env);
    m_term->startShellProgram();
    return true;
}

namespace {
class PtyOutput final : public SessionOutput
{
public:
    explicit PtyOutput(int fd) : m_fd(fd) {}
    ~PtyOutput() override { ::close(m_fd); }

    qsizetype writeSome(QByteArrayView bytes) override
    {
        const auto count = ::write(m_fd, bytes.data(), bytes.size());
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
            return 0;
        return count;
    }

private:
    const int m_fd;
};
}

std::unique_ptr<SessionOutput> TerminalWidget::openOutput()
{
    m_term->startTerminalTeletype();
    const int fd = ::fcntl(m_term->getPtySlaveFd(), F_DUPFD_CLOEXEC, 0);
    if (fd < 0)
        return {};
    const int flags = ::fcntl(fd, F_GETFL);
    if (flags < 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        ::close(fd);
        return {};
    }
    connect(m_term, &QTermWidget::sendData, this, [this](const char *bytes, int length) {
        emit input(QByteArray(bytes, length));
    });
    return std::make_unique<PtyOutput>(fd);
}
