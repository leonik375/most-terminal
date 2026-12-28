#pragma once

#include <QObject>
#include <QSize>
#include <memory>

class SessionOutput;

class ConPty final : public QObject
{
    Q_OBJECT
public:
    ConPty();
    ~ConPty() override;
    bool start(const QString &program, const QStringList &args, const QStringList &env,
               QSize grid, std::unique_ptr<SessionOutput> output);
    void resize(QSize grid);
    void send(const QByteArray &bytes);

signals:
    void finished();

private:
    struct State;
    std::unique_ptr<State> state;
};
