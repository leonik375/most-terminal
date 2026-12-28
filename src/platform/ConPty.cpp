// ConPTY requires Windows 10 version 1809.
#ifndef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000006
#endif
#include "ConPty.h"
#include "core/SessionOutput.h"
#include <qt_windows.h>
#include <QStandardPaths>
#include <QDir>
#include <QWinEventNotifier>
#include <condition_variable>
#include <thread>
#include <vector>

namespace {
struct Handle {
    HANDLE value = nullptr;
    ~Handle() { if (value) CloseHandle(value); }
};

// Quote one argv element using the Windows CRT backslash and quote rules.
QString quoteArgument(const QString &arg)
{
    if (!arg.isEmpty() && !arg.contains(' ') && !arg.contains('\t') && !arg.contains('"'))
        return arg;
    QString result = QStringLiteral("\"");
    int slashes = 0;
    for (QChar c : arg) {
        if (c == '\\') {
            ++slashes;
            continue;
        }
        result += QString(c == '"' ? 2 * slashes + 1 : slashes, '\\');
        result += c;
        slashes = 0;
    }
    return result + QString(2 * slashes, '\\') + '"';
}

COORD dimensions(QSize grid)
{
    return {SHORT(grid.width()), SHORT(grid.height())};
}
}

struct ConPty::State {
    HPCON console = nullptr;
    Handle process;
    std::unique_ptr<QWinEventNotifier> notifier;
    Handle input, output;
    std::mutex mutex;
    std::condition_variable ready;
    QByteArray pending;
    std::jthread reader, writer;

    ~State()
    {
        notifier.reset();
        if (process.value && WaitForSingleObject(process.value, 0) == WAIT_TIMEOUT)
            TerminateProcess(process.value, 1);
        close();
    }

    void close()
    {
        if (!console)
            return;
        {
            std::lock_guard lock(mutex);
            writer.request_stop();
        }
        ready.notify_one();
        // Windows 10 waits for the output pipe to drain during close.
        // Keep reading even if the GUI can no longer consume more data.
        reader.request_stop();
        ClosePseudoConsole(console);
        console = nullptr;
        if (reader.joinable()) reader.join();
        if (writer.joinable()) writer.join();
    }

    void readLoop(std::stop_token stop, std::unique_ptr<SessionOutput> sink)
    {
        char buffer[16384];
        DWORD count;
        while (ReadFile(output.value, buffer, sizeof(buffer), &count, nullptr) && count) {
            QByteArrayView bytes(buffer, count);
            while (!bytes.empty()) {
                auto n = sink->writeSome(bytes);
                if (n < 0 || (!n && stop.stop_requested()))
                    break;
                if (!n)
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                bytes = bytes.sliced(n);
            }
        }
    }

    void writeLoop(std::stop_token stop)
    {
        for (;;) {
            QByteArray bytes;
            {
                std::unique_lock lock(mutex);
                ready.wait(lock, [&]{ return stop.stop_requested() || !pending.isEmpty(); });
                if (stop.stop_requested()) return;
                pending.swap(bytes);
            }
            qsizetype offset = 0;
            while (offset < bytes.size() && !stop.stop_requested()) {
                DWORD written;
                if (!WriteFile(input.value, bytes.constData() + offset,
                               DWORD(bytes.size() - offset), &written, nullptr) || !written)
                    return;
                offset += written;
            }
        }
    }
};

ConPty::ConPty() = default;
ConPty::~ConPty() = default;

bool ConPty::start(const QString &program, const QStringList &args, const QStringList &env,
                   QSize grid, std::unique_ptr<SessionOutput> output)
{
    if (state || !output) return false;
    const auto path = QDir::toNativeSeparators(QStandardPaths::findExecutable(program));
    if (path.isEmpty()) return false;
    auto s = std::make_unique<State>();
    Handle childIn, childOut;
    if (!CreatePipe(&childIn.value, &s->input.value, nullptr, 0)
        || !CreatePipe(&s->output.value, &childOut.value, nullptr, 0)
        || FAILED(CreatePseudoConsole(dimensions(grid), childIn.value, childOut.value,
                                      0, &s->console)))
        return false;

    STARTUPINFOEXW startup{};
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<char> storage(size);
    startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size))
        return false;
    if (!UpdateProcThreadAttribute(startup.lpAttributeList, 0,
            PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, s->console, sizeof(HPCON), nullptr, nullptr)) {
        DeleteProcThreadAttributeList(startup.lpAttributeList);
        return false;
    }

    QString command = quoteArgument(path);
    for (const auto &arg : args)
        command += ' ' + quoteArgument(arg);
    QStringList sorted = env;
    sorted.sort(Qt::CaseInsensitive);
    QString block = sorted.join(QChar::Null) + QChar::Null;
    PROCESS_INFORMATION process{};
    startup.StartupInfo.cb = sizeof(startup);
    // Prevent redirected parent streams from overriding ConPTY on Windows 10.
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    const bool started = CreateProcessW(reinterpret_cast<LPCWSTR>(path.utf16()),
        reinterpret_cast<LPWSTR>(command.data()), nullptr, nullptr, FALSE,
        EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT,
        env.isEmpty() ? nullptr : block.data(), nullptr, &startup.StartupInfo, &process);
    DeleteProcThreadAttributeList(startup.lpAttributeList);
    if (!started) return false;
    CloseHandle(process.hThread);
    state = std::move(s);
    state->process.value = process.hProcess;
    state->notifier = std::make_unique<QWinEventNotifier>(process.hProcess);
    connect(state->notifier.get(), &QWinEventNotifier::activated, this, [this] {
        state->notifier->setEnabled(false);
        state->close();
        emit finished();
    });
    state->reader = std::jthread([this, sink = std::move(output)](std::stop_token stop) mutable {
        state->readLoop(stop, std::move(sink));
    });
    state->writer = std::jthread([this](std::stop_token stop) { state->writeLoop(stop); });
    return true;
}

void ConPty::resize(QSize grid)
{
    if (state && state->console)
        ResizePseudoConsole(state->console, dimensions(grid));
}

void ConPty::send(const QByteArray &bytes)
{
    if (!state || !state->console) return;
    std::lock_guard lock(state->mutex);
    state->pending.append(bytes);
    state->ready.notify_one();
}
