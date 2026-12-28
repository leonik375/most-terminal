#include "core/LibsshSession.h"

#include <QCoreApplication>
#include <QSemaphore>

namespace {
class TestOutput final : public SessionOutput
{
public:
    enum Mode { Partial, Blocked, Failed };
    explicit TestOutput(Mode mode) : mode(mode) {}

    qsizetype writeSome(QByteArrayView bytes) override
    {
        if (++calls == 1)
            started.release();
        if (mode == Failed)
            return -1;
        if (mode == Blocked || calls == 1)
            return 0;
        const auto count = qMin<qsizetype>(3, bytes.size());
        received.append(bytes.data(), count);
        return count;
    }

    const Mode mode;
    QSemaphore started;
    int calls = 0;
    QByteArray received;
};
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    auto profile = Connection::makeNew();
    profile.port = 0; // Deterministic diagnostic before any network or authentication.
    for (auto mode : {TestOutput::Partial, TestOutput::Blocked, TestOutput::Failed}) {
        auto output = std::make_unique<TestOutput>(mode);
        auto *probe = output.get();
        LibsshSession worker(profile, std::move(output), {}, {}, {});
        worker.start();
        if (!probe->started.tryAcquire(1, 5000))
            qFatal("Worker did not deliver the diagnostic");
        if (mode == TestOutput::Blocked)
            worker.cancel();
        if (!worker.wait(5000))
            qFatal("Worker hung during output or cancellation");
        if (mode == TestOutput::Partial && probe->received != "\r\nInvalid SSH settings.\r\n")
            qFatal("Partial writes lost or duplicated data");
        if (mode == TestOutput::Failed && probe->calls != 1)
            qFatal("Worker retried a permanent output error");
    }
}
