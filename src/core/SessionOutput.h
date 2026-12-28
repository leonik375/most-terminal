#pragma once

#include <QByteArrayView>

// Called synchronously on the transport thread. Implementations must not
// touch widgets or retain the borrowed bytes after writeSome returns.
class SessionOutput
{
public:
    virtual ~SessionOutput() = default;

    // Nonblocking. Return bytes consumed, zero for backpressure, or -1 on failure.
    virtual qsizetype writeSome(QByteArrayView bytes) = 0;
};
